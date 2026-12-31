#pragma once

#include "SearchState.hpp"
#include "WaitingSpinnerWidget.hpp"

#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QWidget>

class SearchBar : public QWidget
{
    Q_OBJECT

public:
    explicit SearchBar(QWidget *parent = nullptr);
    void setSearchCount(int count) noexcept;
    void setSearchIndex(int index) noexcept;
    void clearSearch() noexcept;
    void search(const QString &term) noexcept;

    // Shows a search, without starting one
    void showSearch(const SearchState &state) noexcept;
    void setTerm(const QString &term, bool regex) noexcept;

    // Does not search again with the text that is there, unlike a click
    void setRegexMode(bool state) noexcept
    {
        const QSignalBlocker blocker(m_regexButton);
        m_regexButton->setChecked(state);
    }

    bool regexMode() const noexcept
    {
        return m_regexButton->isChecked();
    }

    void focusSearchInput() noexcept
    {
        m_searchInput->setFocus();
        m_searchInput->selectAll();
    }

    void showSpinner(bool state) noexcept
    {
        if (state)
        {
            m_spinner->show();
            m_spinner->start();
        }
        else
        {
            m_spinner->hide();
            m_spinner->stop();
        }
    }

    void setHistory(const std::vector<QString> &history) noexcept
    {
        m_history = history;
    }

    const std::vector<QString> &history() const noexcept
    {
        return m_history;
    }

    void navigateHistoryUp() noexcept;
    void navigateHistoryDown() noexcept;

protected:
    void showEvent(QShowEvent *event) override;

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape)
        {
            m_searchInput->clearFocus();
            this->hide();
            event->accept(); // or it would also dismiss a message
            return;
        }
        QWidget::keyPressEvent(event);
    }

signals:
    void searchRequested(const QString &term, bool use_regex);
    void searchIndexChangeRequested(int index);
    void nextHitRequested();
    void prevHitRequested();

private:
    QLabel *m_label;
    QLabel *m_searchSeparator{new QLabel("of")};
    QLineEdit *m_searchInput;
    QLineEdit *m_searchIndexLabel;
    QLabel *m_searchCountLabel;
    QPushButton *m_prevButton;
    QPushButton *m_nextButton;
    QPushButton *m_closeButton;
    WaitingSpinnerWidget *m_spinner;
    QPushButton *m_regexButton{new QPushButton(".*", this)};
    std::vector<QString> m_history;
    int m_history_index{-1};
    void initConnections() noexcept;
};
