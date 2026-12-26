#include "Picker.hpp"

#include "utils.hpp"

#include <QApplication>
#include <QGraphicsDropShadowEffect>
#include <QHeaderView>
#include <QKeyEvent>
#include <QShortcutEvent>
#include <QStandardItem>
#include <QTimer>
#include <QVBoxLayout>

namespace
{
// The key of an event without the modifiers that only say how it was typed
// (a keypad key, or an arrow key some platforms flag as one), so that "Up"
// matches whichever way it arrives.
QKeyCombination
normalizedKey(const QKeyEvent *e) noexcept
{
    return QKeyCombination(e->modifiers() & ~Qt::KeypadModifier
                               & ~Qt::GroupSwitchModifier,
                           static_cast<Qt::Key>(e->key()));
}

// Rows that have no children: what the user sees as one entry
int
leafCount(const QAbstractItemModel *model, const QModelIndex &parent = {})
{
    int n = 0;
    for (int r = 0; r < model->rowCount(parent); ++r)
    {
        const QModelIndex idx = model->index(r, 0, parent);
        n += model->rowCount(idx) > 0 ? leafCount(model, idx) : 1;
    }
    return n;
}
} // namespace

Picker::Picker(const Config::Picker &config, QWidget *parent) noexcept
    : QWidget(parent), m_config(config)
{
    float w = m_config.width, h = m_config.height;

    if (w > 0.0f && w <= 1.0f)
        w *= parent->width();
    if (h > 0.0f && h <= 1.0f)
        h *= parent->height();

    resize(static_cast<int>(w), static_cast<int>(h));
    setWindowFlags(Qt::Widget);
    setAttribute(Qt::WA_StyledBackground, true);
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    setFocusPolicy(Qt::StrongFocus);

    auto *outerLayout = new QVBoxLayout(this);
    // Room for the shadow to bleed, which a strip along the bottom has none of
    const int margin = emacs() ? 0 : 12;
    outerLayout->setContentsMargins(margin, margin, margin, margin);
    outerLayout->setSpacing(0);

    // Frame is the visible card — shadow is applied to this
    m_frame = new QFrame(this);
    m_frame->setFrameShape(QFrame::NoFrame);
    m_frame->setAttribute(Qt::WA_StyledBackground, true);
    m_frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    m_shadow_effect = new QGraphicsDropShadowEffect(m_frame);
    m_frame->setGraphicsEffect(m_shadow_effect);

    outerLayout->addWidget(m_frame);

    // Inner layout lives on the frame, widgets parented to frame
    auto *innerLayout = new QVBoxLayout(m_frame);
    // The emacs strip is part of the window, so it has no card padding: the
    // search box and the list run edge to edge
    innerLayout->setContentsMargins(emacs() ? QMargins() : QMargins(8, 8, 8, 8));
    innerLayout->setSpacing(emacs() ? 0 : 4);

    auto *hboxLayout = new QHBoxLayout();
    hboxLayout->setContentsMargins(0, 0, 0, 0);
    hboxLayout->setSpacing(4);

    m_searchBox = new QLineEdit(m_frame);
    m_searchBox->setClearButtonEnabled(true);

    m_promptLabel = new QLabel(m_frame);
    m_promptLabel->setText("Prompt:");
    m_promptLabel->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);

    hboxLayout->addWidget(m_promptLabel);
    hboxLayout->addWidget(m_searchBox);

    m_filter_count_label = new QLabel(m_frame);
    m_filter_count_label->setForegroundRole(QPalette::PlaceholderText);
    m_filter_count_label->setSizePolicy(QSizePolicy::Minimum,
                                        QSizePolicy::Preferred);
    m_filter_count_label->setVisible(false);
    hboxLayout->addWidget(m_filter_count_label);

    innerLayout->addLayout(hboxLayout);
    m_searchBox->installEventFilter(this);

    m_listView = new QTreeView(m_frame);
    m_listView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_listView->setFrameShape(QFrame::NoFrame);
    m_listView->header()->setStretchLastSection(true);
    m_listView->setHeaderHidden(!m_config.show_header);
    m_listView->setAlternatingRowColors(m_config.alternating_row_color);
    m_listView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_listView->setSelectionBehavior(QAbstractItemView::SelectRows);

    innerLayout->addWidget(m_listView);

    // Models parented to this — they outlive any layout changes
    m_model = new QStandardItemModel(this);
    m_proxy = new PickerFilterProxy(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_proxy->setFilterRole(Qt::UserRole + 1);
    m_listView->setModel(m_proxy);

    // The emacs strip has no padding of its own, so its rows keep the text
    // off the edges themselves
    if (m_config.highlight_matches.enabled || emacs())
    {
        m_highlight_delegate = new HighlightDelegate(this);
        if (emacs())
            m_highlight_delegate->setHorizontalPadding(6);
        m_listView->setItemDelegate(m_highlight_delegate);
    }
    if (m_config.highlight_matches.enabled)
    {
        m_highlight_delegate->setHighlighter(m_proxy);
        m_highlight_delegate->setHighlightColor(
            rgbaToQColor(m_config.highlight_matches.color));
    }

    connect(m_listView->selectionModel(), &QItemSelectionModel::currentChanged,
            this, [this](const QModelIndex &current) { keepScrolloff(current); });
    connect(m_searchBox, &QLineEdit::textChanged, this,
            &Picker::onSearchChanged);
    connect(m_listView, &QTreeView::clicked, this, &Picker::onItemClicked);
    connect(m_listView, &QTreeView::activated, this, &Picker::onItemActivated);

    // Any change to what is listed (typing, populate, streamed rows) updates
    // the count; the update is deferred so a burst of row changes counts once
    for (auto signal : {&QAbstractItemModel::rowsInserted,
                        &QAbstractItemModel::rowsRemoved})
    {
        connect(m_proxy, signal, this,
                [this] { scheduleFilterCountUpdate(); });
        connect(m_model, signal, this, [this] { m_total_rows = -1; });
    }
    connect(m_proxy, &QAbstractItemModel::modelReset, this,
            [this] { scheduleFilterCountUpdate(); });
    connect(m_proxy, &QAbstractItemModel::layoutChanged, this,
            [this] { scheduleFilterCountUpdate(); });
    connect(m_model, &QAbstractItemModel::modelReset, this,
            [this] { m_total_rows = -1; });

    applyFrameStyle();

    parent->installEventFilter(this);
    hide();
}

void
Picker::launch() noexcept
{
    m_searchBox->clear();
    m_history_pos = m_history.size();
    // Re-launching while open must not remember the picker's own search box
    if (QWidget *fw = QApplication::focusWidget();
        fw && fw != this && !isAncestorOf(fw))
        m_prev_focus = fw;
    populate(collectItems());
    // Show first: a hidden widget defers its children's resize events, so the
    // list's viewport height reposition() measures would be stale and the
    // emacs strip came out too short on the first call. Nothing paints before
    // control returns to the event loop, so there is no flicker.
    show();
    reposition();
    raise();
    m_listView->setCurrentIndex(m_proxy->index(0, 0));
    m_searchBox->setFocus();
    updateFilterCount();
    QApplication::instance()->installEventFilter(this);
}

void
Picker::releaseInputGrab() noexcept
{
    QApplication::instance()->removeEventFilter(this);
}

void
Picker::reposition()
{
    QWidget *p = parentWidget();

    if (emacs())
    {
        // Full width along the bottom, `max_lines` rows high whatever it
        // lists, so it does not change size while the list is filtered. The
        // window leaves this space free, so the statusbar stays above the
        // picker.
        resize(p->width(), 200);
        layout()->activate();
        const int chrome = 200 - m_listView->viewport()->height();
        const int rowH   = std::max(
            m_proxy->rowCount() > 0 ? m_listView->sizeHintForRow(0) : 0,
            fontMetrics().height() + 6);
        const int ph
            = std::min(chrome + m_config.max_lines * rowH, p->height());
        resize(p->width(), ph);
        move(0, p->height() - ph);
        if (isVisible())
            reserveBottom(ph);
        return;
    }

    float w = m_config.width, h = m_config.height;

    if (w > 0.0f && w <= 1.0f)
        w *= p->width();
    if (h > 0.0f && h <= 1.0f)
        h *= p->height();

    resize(static_cast<int>(w), static_cast<int>(h));
    move((p->width() - width()) / 2, (p->height() - height()) / 2);
}

// Scrolls the list so `scrolloff` rows show on each side of the selection.
void
Picker::keepScrolloff(const QModelIndex &current) noexcept
{
    if (!current.isValid() || m_config.scrolloff <= 0)
        return;

    QModelIndex above = current, below = current;
    for (int i = 0; i < m_config.scrolloff; ++i)
    {
        if (const QModelIndex a = m_listView->indexAbove(above); a.isValid())
            above = a;
        if (const QModelIndex b = m_listView->indexBelow(below); b.isValid())
            below = b;
    }
    m_listView->scrollTo(above, QAbstractItemView::EnsureVisible);
    m_listView->scrollTo(below, QAbstractItemView::EnsureVisible);
    m_listView->scrollTo(current, QAbstractItemView::EnsureVisible);
}

// Asks the window to keep `px` free at its bottom (0: gives it back).
void
Picker::reserveBottom(int px) noexcept
{
    if (QWidget *p = parentWidget())
        QMetaObject::invokeMethod(p, "setBottomInset", Q_ARG(int, px));
}

void
Picker::scheduleFilterCountUpdate() noexcept
{
    if (m_count_pending
        || m_config.count_format.isEmpty())
        return;
    m_count_pending = true;
    QTimer::singleShot(0, this, [this] { updateFilterCount(); });
}

void
Picker::updateFilterCount() noexcept
{
    m_count_pending = false;
    const QString &format = m_config.count_format;
    m_filter_count_label->setVisible(!format.isEmpty());
    if (format.isEmpty())
        return;

    // Each `%s` takes the next value: the matching rows, then all rows
    const int firstSpec = format.indexOf(QStringLiteral("%s"));
    const bool needTotal
        = firstSpec >= 0
          && format.indexOf(QStringLiteral("%s"), firstSpec + 2) >= 0;
    if (needTotal && m_total_rows < 0)
        m_total_rows = leafCount(m_model);

    QString text = format;
    for (const int value : {leafCount(m_proxy), m_total_rows})
    {
        const int at = text.indexOf(QStringLiteral("%s"));
        if (at < 0)
            break;
        text.replace(at, 2, QString::number(value));
    }
    m_filter_count_label->setText(text);
}

void
Picker::closeAndRestoreFocus() noexcept
{
    // An accepted item may have moved the focus on purpose (a new tab, another
    // picker); only take it back when it is still in this picker
    QWidget *fw             = QApplication::focusWidget();
    const bool holdsFocus = !fw || fw == this || isAncestorOf(fw);

    hide();

    if (holdsFocus)
    {
        if (m_prev_focus && m_prev_focus->isVisible())
            m_prev_focus->setFocus();
        else if (QWidget *p = parentWidget())
            QMetaObject::invokeMethod(p, "focusDocument");
    }
    m_prev_focus.clear();
}

void
Picker::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (emacs())
        reserveBottom(height());
}

void
Picker::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    if (emacs())
        reserveBottom(0);
}

bool
Picker::isPickerKey(const QKeyCombination &key) const noexcept
{
    return m_keys.moveDown.contains(key) || m_keys.moveUp.contains(key)
           || m_keys.pageDown.contains(key) || m_keys.pageUp.contains(key)
           || m_keys.sectionNext.contains(key)
           || m_keys.sectionPrev.contains(key) || m_keys.accept.contains(key)
           || m_keys.expand.contains(key) || m_keys.collapse.contains(key)
           || m_keys.toggleStructureMode.contains(key)
           || m_keys.historyNext.contains(key)
           || m_keys.historyPrev.contains(key);
}

bool
Picker::eventFilter(QObject *watched, QEvent *event)
{
    // Only reposition on parent resize — no move tracking needed
    if (watched == parentWidget() && event->type() == QEvent::Resize)
    {
        reposition();
        return false;
    }

    // Block all shortcuts from reaching the rest of the app while visible.
    if (isVisible() && event->type() == QEvent::Shortcut)
        return true;

    // A key the picker uses (the arrows, say) may also be a shortcut of the
    // application. Claiming the ShortcutOverride makes Qt deliver it as a
    // plain key press to the picker instead of running the shortcut.
    if (isVisible() && event->type() == QEvent::ShortcutOverride)
    {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (isPickerKey(normalizedKey(keyEvent)))
        {
            keyEvent->accept();
            return true;
        }
    }

    if (watched == m_searchBox)
    {
        if (event->type() == QEvent::KeyRelease)
        {
            auto *keyEvent = static_cast<QKeyEvent *>(event);
            if (m_keys.dismiss.contains(normalizedKey(keyEvent)))
            {
                releaseInputGrab();
                closeAndRestoreFocus();
                return true;
            }
        }
        else if (event->type() == QEvent::KeyPress)
        {
            auto *keyEvent = static_cast<QKeyEvent *>(event);
            if (isPickerKey(normalizedKey(keyEvent)))
            {
                keyPressEvent(keyEvent);
                return true;
            }
        }
    }

    return QWidget::eventFilter(watched, event);
}

void
Picker::keyPressEvent(QKeyEvent *event)
{
    const QKeyCombination key = normalizedKey(event);
    const QModelIndex current = m_listView->currentIndex();

    // These work without a matching row too
    if (m_keys.historyPrev.contains(key))
    {
        historyPrev();
        event->accept();
        return;
    }
    if (m_keys.historyNext.contains(key))
    {
        historyNext();
        event->accept();
        return;
    }

    if (!current.isValid())
    {
        QWidget::keyPressEvent(event);
        return;
    }

    if (m_keys.moveDown.contains(key))
    {
        QModelIndex next = m_listView->indexBelow(current);
        if (next.isValid())
            m_listView->setCurrentIndex(next);
        event->accept();
    }

    else if (m_keys.pageDown.contains(key))
    {
        QModelIndex idx = current;
        const int steps = qMax(1, m_listView->viewport()->height()
                                      / qMax(1, m_listView->sizeHintForRow(0)));
        for (int i = 0; i < steps; ++i)
        {
            QModelIndex next = m_listView->indexBelow(idx);
            if (!next.isValid())
                break;
            idx = next;
        }
        if (idx.isValid())
            m_listView->setCurrentIndex(idx);
        event->accept();
    }

    else if (m_keys.moveUp.contains(key))
    {
        QModelIndex prev = m_listView->indexAbove(current);
        if (prev.isValid())
            m_listView->setCurrentIndex(prev);
        event->accept();
    }

    else if (m_keys.pageUp.contains(key))
    {
        QModelIndex idx = current;
        const int steps = qMax(1, m_listView->viewport()->height()
                                      / qMax(1, m_listView->sizeHintForRow(0)));
        for (int i = 0; i < steps; ++i)
        {
            QModelIndex prev = m_listView->indexAbove(idx);
            if (!prev.isValid())
                break;
            idx = prev;
        }
        if (idx.isValid())
            m_listView->setCurrentIndex(idx);
        event->accept();
    }

    else if (m_keys.sectionNext.contains(key))
    {
        QModelIndex idx = m_listView->indexBelow(current);
        while (idx.isValid() && m_proxy->rowCount(idx) <= 0)
            idx = m_listView->indexBelow(idx);
        if (idx.isValid())
            m_listView->setCurrentIndex(idx);
        event->accept();
    }

    else if (m_keys.sectionPrev.contains(key))
    {
        QModelIndex idx = m_listView->indexAbove(current);
        while (idx.isValid() && m_proxy->rowCount(idx) <= 0)
            idx = m_listView->indexAbove(idx);
        if (idx.isValid())
            m_listView->setCurrentIndex(idx);
        event->accept();
    }

    else if (m_keys.accept.contains(key))
    {
        if (m_listView->currentIndex().isValid())
            onItemActivated(m_listView->currentIndex());
        event->accept();
    }

    else if (m_keys.expand.contains(key) || m_keys.collapse.contains(key))
    {
        const QModelIndex index = m_listView->currentIndex();
        if (!index.isValid() || m_structureMode != StructureMode::Hierarchical
            || m_proxy->rowCount(index) <= 0)
        {
            event->accept();
            return;
        }

        if (m_keys.expand.contains(key) && !m_keys.collapse.contains(key))
            m_listView->setExpanded(index, true);
        else if (m_keys.collapse.contains(key) && !m_keys.expand.contains(key))
            m_listView->setExpanded(index, false);
        else
            m_listView->setExpanded(index, !m_listView->isExpanded(index));

        event->accept();
    }

    else if (m_keys.toggleStructureMode.contains(key))
    {
        setStructureMode(m_structureMode == StructureMode::Flat
                             ? StructureMode::Hierarchical
                             : StructureMode::Flat);
        event->accept();
    }

    else
    {
        QWidget::keyPressEvent(event);
    }
}

void
Picker::onSearchChanged(const QString &text)
{
    m_proxy->setFilterText(text, caseSensitivity(text));
    m_listView->setCurrentIndex(m_proxy->index(0, 0));
    onFilterChanged(m_proxy->rowCount());

    // Force re-highlight of every visible cell, not just re-filtered ones.
    m_listView->viewport()->update();
}

void
Picker::onItemClicked(const QModelIndex &index)
{
    if (!index.isValid())
        return;

    if (m_structureMode == StructureMode::Hierarchical
        && m_proxy->rowCount(index) > 0)
        m_listView->setExpanded(index, !m_listView->isExpanded(index));
}

void
Picker::onItemActivated(const QModelIndex &index)
{
    auto item = itemAtProxyIndex(index);
    addToHistory(m_searchBox->text());

    const bool keepOpen = keepOpenOnAccept(item);
    if (!keepOpen)
        releaseInputGrab();
    emit itemSelected(item);
    onItemAccepted(item);
    if (!keepOpen)
        closeAndRestoreFocus();
}

void
Picker::populate(const QList<Picker::Item> &items)
{
    m_model->clear();
    m_model->setColumnCount(m_columns.size());

    for (int col = 0; col < m_columns.size(); ++col)
        m_model->setHorizontalHeaderItem(
            col, new QStandardItem(m_columns[col].header));

    std::function<void(const QList<Item> &, QStandardItem *)> addItems
        = [&](const QList<Item> &items, QStandardItem *parent)
    {
        for (const auto &it : items)
        {
            QList<QStandardItem *> row;
            row.reserve(m_columns.size());

            for (int col = 0; col < m_columns.size(); ++col)
            {
                const QString text
                    = (col < it.columns.size()) ? it.columns[col] : QString{};
                auto *cell = new QStandardItem(text);
                cell->setTextAlignment(m_columns[col].alignment);
                row.append(cell);
            }

            QString searchText;
            for (const auto &c : it.columns)
                if (!c.isEmpty())
                    searchText += c + ' ';

            row[0]->setData(searchText.trimmed(), Qt::UserRole + 1);
            row[0]->setData(QVariant::fromValue(it), Qt::UserRole + 2);

            if (parent)
                parent->appendRow(row);
            else
                m_model->appendRow(row);

            if (!it.children.isEmpty())
                addItems(it.children, row[0]);
        }
    };

    addItems(items, nullptr);

    // header setup (unchanged)
    if (auto *header = m_listView->header())
    {
        header->setStretchLastSection(false);
        for (int i = 0; i < m_columns.size(); ++i)
        {
            if (m_columns[i].stretch > 0)
                header->setSectionResizeMode(i, QHeaderView::Stretch);
            else
                header->setSectionResizeMode(i, QHeaderView::ResizeToContents);
        }
    }
}

Picker::Item
Picker::itemAtProxyIndex(const QModelIndex &proxyIndex) const
{
    return m_model->itemFromIndex(m_proxy->mapToSource(proxyIndex))
        ->data(Qt::UserRole + 2)
        .value<Item>();
}

void
Picker::repopulate() noexcept
{
    populate(collectItems());
    m_listView->setCurrentIndex(m_proxy->index(0, 0));
    onFilterChanged(m_proxy->rowCount());
}

void
Picker::applyFrameStyle() noexcept
{
    if (!m_frame)
        return;

    if (emacs())
    {
        // Part of the window, so no card: a line along the top edge only
        m_frame->setObjectName("overlayFrameBorder");
        m_frame->setStyleSheet(
            m_config.border
                ? "QFrame#overlayFrameBorder {"
                  " background-color: palette(base);"
                  " border-top: 1px solid palette(highlight); }"
                : "QFrame#overlayFrameBorder {"
                  " background-color: palette(base); }");
        if (m_shadow_effect)
            m_shadow_effect->setEnabled(false);
        return;
    }

    if (m_config.border)
    {
        m_frame->setObjectName("overlayFrameBorder");
        m_frame->setStyleSheet("QFrame#overlayFrameBorder {"
                               " background-color: palette(base);"
                               " border: 1px solid palette(highlight);"
                               " border-radius: 8px;"
                               " }");
    }
    else
    {
        m_frame->setObjectName(QString());
        m_frame->setStyleSheet("background-color: palette(base);");
    }

    if (!m_shadow_effect)
        return;

    if (auto &enabled = m_config.shadow.enabled)
    {
        m_shadow_effect->setEnabled(enabled);
        const int blur  = std::max(0, m_config.shadow.blur_radius);
        const int alpha = std::clamp(m_config.shadow.opacity, 0, 255);
        m_shadow_effect->setBlurRadius(blur);
        m_shadow_effect->setOffset(m_config.shadow.offset_x,
                                   m_config.shadow.offset_y);
        m_shadow_effect->setColor(QColor(0, 0, 0, alpha));
    }
}

void
Picker::setStructureMode(StructureMode mode) noexcept
{
    m_structureMode = mode;

    m_listView->setRootIsDecorated(mode == StructureMode::Hierarchical);
    m_listView->setItemsExpandable(mode == StructureMode::Hierarchical);
}

void
Picker::setPrompt(const QString &prompt) noexcept
{
    if (prompt.isEmpty())
    {
        m_promptLabel->hide();
        return;
    }
    else
    {
        m_promptLabel->setText(prompt);
        m_promptLabel->show();
    }
}

// Remember an accepted search for historyPrev() and historyNext()
void
Picker::addToHistory(const QString &text) noexcept
{
    constexpr int MAX_HISTORY = 100;

    if (!text.trimmed().isEmpty()
        && (m_history.isEmpty() || m_history.last() != text))
    {
        m_history.append(text);
        if (m_history.size() > MAX_HISTORY)
            m_history.removeFirst();
    }
    m_history_pos = m_history.size();
}

void
Picker::historyPrev() noexcept
{
    if (m_history_pos <= 0)
        return;

    // Leaving what is being typed: historyNext() comes back to it
    if (m_history_pos == m_history.size())
        m_history_draft = m_searchBox->text();

    m_searchBox->setText(m_history.at(--m_history_pos));
}

void
Picker::historyNext() noexcept
{
    if (m_history_pos >= m_history.size())
        return;

    ++m_history_pos;
    m_searchBox->setText(m_history_pos == m_history.size()
                             ? m_history_draft
                             : m_history.at(m_history_pos));
}
