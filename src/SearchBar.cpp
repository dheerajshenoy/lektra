#include "SearchBar.hpp"

#include "Lektra.hpp"

#include <QHBoxLayout>
#include <QRegularExpression>
#include <QShortcut>
#include <QStyle>

SearchBar::SearchBar(QWidget *parent) : QWidget(parent)
{
    m_spinner = new WaitingSpinnerWidget(this, false, true);
    m_spinner->setInnerRadius(5);

    m_spinner->setColor(palette().color(QPalette::Text));
    m_label            = new QLabel(tr("Search:"), this);
    m_searchInput      = new QLineEdit(this);
    m_prevButton       = new QPushButton(this);
    m_nextButton       = new QPushButton(this);
    m_closeButton      = new QPushButton(this);
    m_searchCountLabel = new QLabel(this);
    m_searchIndexLabel = new QLineEdit(this);

    m_searchInput->setFocusPolicy(Qt::ClickFocus);

    m_regexButton->setToolTip(tr("Regular Expression"));
    m_regexButton->setCheckable(true);
    m_regexButton->setFixedWidth(28);
    m_regexButton->setFocusPolicy(Qt::NoFocus);

    m_nextButton->setToolTip(tr("Goto Next Hit"));
    m_prevButton->setToolTip(tr("Goto Previous Hit"));
    m_closeButton->setToolTip(tr("Close Search Bar"));

    // Read out by screen readers, as the buttons have no text
    m_regexButton->setAccessibleName(tr("Regular Expression"));
    m_nextButton->setAccessibleName(tr("Goto Next Hit"));
    m_prevButton->setAccessibleName(tr("Goto Previous Hit"));
    m_closeButton->setAccessibleName(tr("Close Search Bar"));

    m_nextButton->setIcon(style()->standardIcon(QStyle::SP_ArrowForward));
    m_prevButton->setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
    m_closeButton->setIcon(style()->standardIcon(QStyle::SP_DialogCloseButton));

    QHBoxLayout *layout = new QHBoxLayout(this);
    layout->addWidget(m_spinner);
    layout->addWidget(m_label);
    layout->addWidget(m_searchInput, 1);
    layout->addWidget(m_searchIndexLabel);
    layout->addWidget(m_searchSeparator);
    layout->addWidget(m_searchCountLabel);
    layout->addWidget(m_regexButton);
    layout->addWidget(m_prevButton);
    layout->addWidget(m_nextButton);
    layout->addWidget(m_closeButton);

    m_searchIndexLabel->setSizePolicy(QSizePolicy::Maximum,
                                      QSizePolicy::Preferred);
    m_searchInput->setSizePolicy(QSizePolicy::Expanding,
                                 QSizePolicy::Preferred);
    m_searchInput->setPlaceholderText(tr("Search"));
    m_searchIndexLabel->hide();
    m_searchSeparator->hide();
    m_searchCountLabel->hide();

    initConnections();
}

void
SearchBar::initConnections() noexcept
{
    connect(m_searchInput, &QLineEdit::returnPressed, this, [this]()
    {
        m_searchInput->clearFocus();
        const QString searchText = m_searchInput->text();
        search(searchText);
    });

    connect(m_searchIndexLabel, &QLineEdit::returnPressed, this, [this]()
    {
        m_searchInput->clearFocus();
        bool ok;
        int index = m_searchIndexLabel->text().toInt(&ok);
        if (ok)
            emit searchIndexChangeRequested(index - 1);
        else
        {
            if (auto *lektra = qobject_cast<Lektra *>(window()))
                lektra->showMessage(tr("Please enter a valid search index."),
                                    4.0f, MessageLog::Level::Warning);
        }
    });

    connect(m_nextButton, &QPushButton::clicked, this,
            [this]() { emit nextHitRequested(); });

    connect(m_prevButton, &QPushButton::clicked, this,
            [this]() { emit prevHitRequested(); });

    connect(m_closeButton, &QPushButton::clicked, this, [this]()
    {
        m_searchInput->clearFocus();
        clearSearch();
        emit searchRequested("", false);
        this->hide();
    });

    connect(m_regexButton, &QPushButton::toggled, this, [this]()
    {
        if (!m_searchInput->text().isEmpty())
            search(m_searchInput->text());
    });

    QShortcut *history_up
        = new QShortcut(QKeySequence(Qt::Key_Up), m_searchInput);
    QShortcut *history_down
        = new QShortcut(QKeySequence(Qt::Key_Down), m_searchInput);

    history_up->setContext(Qt::WidgetShortcut);
    history_down->setContext(Qt::WidgetShortcut);

    connect(history_up, &QShortcut::activated, this,
            &SearchBar::navigateHistoryUp);
    connect(history_down, &QShortcut::activated, this,
            &SearchBar::navigateHistoryDown);
}

void
SearchBar::navigateHistoryDown() noexcept
{
    if (m_history.empty())
        return;

    if (m_history_index == -1)
        m_history_index = 0;
    else
        m_history_index = std::min(static_cast<int>(m_history.size()) - 1,
                                   m_history_index + 1);

    m_searchInput->setText(m_history[m_history_index]);
}

void
SearchBar::navigateHistoryUp() noexcept
{
    if (m_history.empty())
        return;

    if (m_history_index == -1)
        m_history_index = static_cast<int>(m_history.size()) - 1;
    else
        m_history_index = std::max(0, m_history_index - 1);

    m_searchInput->setText(m_history[m_history_index]);
}

void
SearchBar::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    m_searchInput->setFocus();
}

void
SearchBar::setSearchCount(int count) noexcept
{
    if (count < 0)
    {
        m_searchCountLabel->clear();
        m_searchCountLabel->hide();
        setSearchIndex(-1);
        return;
    }

    m_searchCountLabel->setText(QString::number(count));
    m_searchCountLabel->show();
}

void
SearchBar::setSearchIndex(int index) noexcept
{
    if (index < 0)
    {
        m_searchIndexLabel->clear();
        m_searchIndexLabel->hide();
        m_searchSeparator->hide();
        return;
    }

    m_searchIndexLabel->setText(QString::number(index + 1));
    m_searchIndexLabel->show();
    m_searchSeparator->show();
}

void
SearchBar::search(const QString &term) noexcept
{
    if (term.isEmpty())
    {
        this->hide();
        emit searchRequested("", false);
        return;
    }

    if (m_regexButton->isChecked())
    {
        QRegularExpression re(term);
        if (!re.isValid())
        {
            m_searchInput->setStyleSheet("border: 1px solid red;");
            m_searchInput->setToolTip(re.errorString());
            return;
        }
    }

    m_searchInput->setStyleSheet("");
    m_searchInput->setToolTip("");
    emit searchRequested(term, m_regexButton->isChecked());
    m_history.push_back(term);
}

void
SearchBar::clearSearch() noexcept
{
    m_searchInput->clear();
    m_searchIndexLabel->clear();
    m_searchCountLabel->clear();
    m_searchIndexLabel->hide();
    m_searchSeparator->hide();
    m_searchCountLabel->hide();
}

void
SearchBar::setTerm(const QString &term, bool regex) noexcept
{
    if (m_searchInput->text() != term)
        m_searchInput->setText(term);
    m_searchInput->setStyleSheet("");
    m_searchInput->setToolTip("");
    setRegexMode(regex);
}

void
SearchBar::showSearch(const SearchState &state) noexcept
{
    clearSearch();
    setTerm(state.term, state.regex);
    if (state.count >= 0)
        setSearchCount(state.count);
    if (state.index >= 0)
        setSearchIndex(state.index);
    showSpinner(state.busy);
}
