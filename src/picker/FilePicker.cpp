#include "FilePicker.hpp"

#include "WaitingSpinnerWidget.hpp"
#include "utils.hpp"

#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QtConcurrent/QtConcurrent>
#include <utility>

FilePicker::FilePicker(const Config::Picker &config,
                       const Config::FilePicker &options,
                       QWidget *parent) noexcept
    : Picker(config, parent), m_options(options), m_currentDir(QDir::homePath())
{
    setColumns(
        {{.header = "Name", .stretch = 2}, {.header = "Path", .stretch = 3}});
    setStructureMode(StructureMode::Flat);
    setSearchModes(PickerFilterProxy::SearchMode::Fixed);

    // In the card with the list; around it, the page shows through
    QWidget *card = m_listView->parentWidget();

    m_spinner = new WaitingSpinnerWidget(card, false, false);
    m_spinner->setInnerRadius(5);
    m_spinner->setColor(palette().color(QPalette::Text));
    m_spinner->hide();

    m_hidden_label = new QLabel(card);
    m_hidden_label->setForegroundRole(QPalette::PlaceholderText);

    auto *footer = new QHBoxLayout();
    if (emacs()) // which has no padding of its own
        footer->setContentsMargins(6, 2, 6, 2);
    footer->addWidget(m_hidden_label);
    footer->addStretch();
    footer->addWidget(m_spinner);
    static_cast<QVBoxLayout *>(card->layout())->addLayout(footer);

    m_spinner_delay.setSingleShot(true);
    m_spinner_delay.setInterval(150);
    connect(&m_spinner_delay, &QTimer::timeout, this, [this]()
    {
        m_spinner->show();
        m_spinner->start();
    });

    connect(&m_watcher, &QFutureWatcher<Listing>::finished, this,
            &FilePicker::onFolderRead);
}

static QString
shortenPath(const QString &path)
{
    const QString home = QDir::homePath();
    if (path == home)
        return QStringLiteral("~");
    if (path.startsWith(home + QLatin1Char('/')))
        return QLatin1Char('~') + path.mid(home.length());
    return path;
}

// By the name alone: looking into every file would take too long
static bool
isSupported(const QString &fileName)
{
    return supportedExtensions().contains(
        QFileInfo(fileName).suffix().toLower());
}

void
FilePicker::launch() noexcept
{
    cancelRequest();
    m_starting         = true;
    m_show_unsupported = m_options.show_unsupported;
    m_currentDir       = m_startDir.isEmpty() ? QDir::homePath() : m_startDir;
    m_items.clear();
    setPrompt(shortenPath(m_currentDir));
    Picker::launch();
    openFolder(m_currentDir);
}

void
FilePicker::hideEvent(QHideEvent *event)
{
    Picker::hideEvent(event);
    if (!event->spontaneous())
        cancelRequest();
}

FilePicker::Listing
FilePicker::readFolder(const QString &path)
{
    Listing listing;
    listing.isDir = QFileInfo(path).isDir();
    if (!listing.isDir)
        return listing;

    QList<Item> &items = listing.items;
    const QDir dir(path);

    QDir parent(path);
    if (parent.cdUp())
    {
        items.push_back(
            {.columns  = {QStringLiteral(".."), parent.absolutePath()},
             .data     = parent.absolutePath(),
             .children = {}});
    }

    const auto entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
        QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);

    items.reserve(items.size() + entries.size());
    for (const QFileInfo &fi : entries)
    {
        const QString name
            = fi.isDir() ? fi.fileName() + QLatin1Char('/') : fi.fileName();
        items.push_back({.columns  = {name, fi.absolutePath()},
                         .data     = fi.absoluteFilePath(),
                         .children = {}});
    }
    return listing;
}

QList<Picker::Item>
FilePicker::collectItems()
{
    if (m_show_unsupported)
    {
        updateHiddenLabel(0);
        return m_items;
    }

    QList<Item> listed;
    listed.reserve(m_items.size());
    for (const Item &item : std::as_const(m_items))
        if (isFolder(item) || isSupported(item.columns.value(0)))
            listed.push_back(item);
    updateHiddenLabel(static_cast<int>(m_items.size() - listed.size()));
    return listed;
}

void
FilePicker::updateHiddenLabel(int hidden) noexcept
{
    m_hidden_label->setText(
        hidden > 0
            ? tr("%n unsupported file(s) hidden (Ctrl+H)", nullptr, hidden)
            : QString());
}

void
FilePicker::toggleUnsupported() noexcept
{
    m_show_unsupported = !m_show_unsupported;
    // Otherwise the folder being opened is listed that way once it is there
    if (m_request != Request::Open)
        repopulate();
}

// As readFolder() named it, so that this does not have to ask the disk
bool
FilePicker::isFolder(const Item &item) noexcept
{
    const QString name = item.columns.value(0);
    return name == QLatin1String("..") || name.endsWith(QLatin1Char('/'));
}

void
FilePicker::onItemAccepted(const Item &item)
{
    // The list is still that of the folder before
    if (m_request != Request::None)
        return;

    const QString path = item.data.toString();
    if (isFolder(item))
        openFolder(path);
    else
        emit fileRequested(path);
}

bool
FilePicker::keepOpenOnAccept(const Item &item) const
{
    return m_request != Request::None || isFolder(item);
}

void
FilePicker::onFilterChanged(int)
{
    // What is typed meanwhile is for the folder being opened, and is looked at
    // once that is there
    if (m_request == Request::Open)
        return;

    const QString text = m_searchBox->text();
    if (text.isEmpty())
    {
        cancelRequest();
        return;
    }

    QString expanded = text;
    if (expanded.startsWith(QLatin1Char('~')))
        expanded = QDir::homePath() + expanded.mid(1);

    if (!QDir::isAbsolutePath(expanded))
        expanded = QDir(m_currentDir).filePath(expanded);

    expanded = QDir::cleanPath(expanded);

    QString dir, filter;
    if (text.endsWith(QLatin1Char('/')) || text.endsWith(QLatin1Char('\\')))
    {
        dir = expanded;
    }
    else
    {
        const QFileInfo fi(expanded);
        dir    = fi.absolutePath();
        filter = fi.fileName();
        if (dir == m_currentDir)
        {
            cancelRequest();
            return;
        }
    }

    m_requestedFilter = filter;
    if (m_request != Request::Typed || dir != m_requestedDir)
        request(dir, Request::Typed);
}

bool
FilePicker::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_searchBox && event->type() == QEvent::KeyPress)
    {
        auto *key = static_cast<QKeyEvent *>(event);
        if ((key->key() == Qt::Key_Backspace || key->key() == Qt::Key_Delete)
            && m_searchBox->text().isEmpty())
        {
            openParentFolder();
            return true;
        }
    }
    // Also a shortcut of the application, unless it is claimed here
    if (isVisible()
        && (event->type() == QEvent::ShortcutOverride
            || (event->type() == QEvent::KeyPress && watched == m_searchBox)))
    {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->keyCombination() == (Qt::ControlModifier | Qt::Key_H))
        {
            key->accept();
            if (event->type() == QEvent::KeyPress)
                toggleUnsupported();
            return true;
        }
    }
    return Picker::eventFilter(watched, event);
}

void
FilePicker::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Tab)
    {
        completeFromBestMatch();
        event->accept();
        return;
    }

    Picker::keyPressEvent(event);
}

void
FilePicker::completeFromBestMatch() noexcept
{
    if (m_request != Request::None)
        return;

    int startRow = 0;
    if (m_proxy->rowCount() > 0
        && m_proxy->index(0, 0).data().toString() == QStringLiteral(".."))
        startRow = 1;

    if (startRow >= m_proxy->rowCount())
        return;

    const QString name = m_proxy->index(startRow, 0).data().toString();
    if (name.isEmpty())
        return;

    if (name.endsWith(QLatin1Char('/')))
    {
        openFolder(QDir(m_currentDir).filePath(name));
    }
    else
    {
        m_searchBox->blockSignals(true);
        m_searchBox->setText(name);
        m_searchBox->blockSignals(false);
        m_proxy->setFilterText(name, caseSensitivity(name));
    }
}

void
FilePicker::openFolder(const QString &dir) noexcept
{
    m_searchBox->blockSignals(true);
    m_searchBox->clear();
    m_searchBox->blockSignals(false);
    m_proxy->setFilterText({}, Qt::CaseInsensitive);
    request(QDir::cleanPath(dir), Request::Open);
}

void
FilePicker::openParentFolder() noexcept
{
    // While a folder is being opened, go up from that one: it may never answer
    const QString from
        = m_request == Request::Open ? m_requestedDir : m_currentDir;
    const QString parent = QFileInfo(from).absolutePath();
    if (parent != from)
        openFolder(parent);
}

void
FilePicker::request(const QString &dir, Request kind) noexcept
{
    m_request      = kind;
    m_requestedDir = dir;
    if (!m_spinner->isVisible())
        m_spinner_delay.start();
    // The result of the request before, if it was still going on, is dropped
    m_watcher.setFuture(QtConcurrent::run(&FilePicker::readFolder, dir));
}

void
FilePicker::cancelRequest() noexcept
{
    m_request = Request::None;
    m_spinner_delay.stop();
    m_spinner->stop();
    m_spinner->hide();
}

void
FilePicker::onFolderRead() noexcept
{
    if (m_request == Request::None || !m_watcher.future().isFinished())
        return;

    const Request kind    = m_request;
    const Listing listing = m_watcher.result();
    cancelRequest();

    if (!listing.isDir && kind == Request::Typed)
        return; // no such folder (yet), so it only filters the list

    if (std::exchange(m_starting, false) && !listing.isDir
        && m_requestedDir != QDir::homePath())
    {
        openFolder(QDir::homePath());
        return;
    }

    m_currentDir = m_requestedDir;
    m_items      = listing.items;
    setPrompt(shortenPath(m_currentDir));

    if (kind == Request::Typed)
    {
        m_searchBox->blockSignals(true);
        m_searchBox->setText(m_requestedFilter);
        m_searchBox->blockSignals(false);
    }
    const QString filter = m_searchBox->text();
    m_proxy->setFilterText(filter, caseSensitivity(filter));
    repopulate();
}
