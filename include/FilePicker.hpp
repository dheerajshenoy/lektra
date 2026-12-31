#pragma once

#include "Picker.hpp"

#include <QFutureWatcher>
#include <QLabel>
#include <QTimer>

class WaitingSpinnerWidget;

class FilePicker : public Picker
{
    Q_OBJECT
public:
    explicit FilePicker(const Config::Picker &config,
                        const Config::FilePicker &options,
                        QWidget *parent = nullptr) noexcept;

    // The folder launch() starts in. Empty, or not there any more: the home
    // folder.
    void setStartFolder(const QString &dir) noexcept
    {
        m_startDir = dir;
    }

    QList<Item> collectItems() override;
    void onItemAccepted(const Item &item) override;
    bool keepOpenOnAccept(const Item &item) const override;
    void launch() noexcept override;

signals:
    void fileRequested(const QString &path);

protected:
    void onFilterChanged(int visibleCount) override;
    void keyPressEvent(QKeyEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Listing
    {
        bool isDir = false;
        QList<Item> items;
    };
    // Why a folder is being read
    enum class Request
    {
        None,
        Open, // it was chosen
        Typed // its path was typed; it may not exist
    };

    // Runs on a worker thread: a network folder can take long to answer.
    static Listing readFolder(const QString &dir);
    static bool isFolder(const Item &item) noexcept;
    void openFolder(const QString &dir) noexcept;
    void openParentFolder() noexcept;
    void request(const QString &dir, Request kind) noexcept;
    void cancelRequest() noexcept;
    void onFolderRead() noexcept;
    void completeFromBestMatch() noexcept;
    void toggleUnsupported() noexcept;
    void updateHiddenLabel(int hidden) noexcept;

    const Config::FilePicker &m_options;
    QString m_startDir;
    bool m_starting         = false; // the start folder is being read
    bool m_show_unsupported = false;
    QLabel *m_hidden_label  = nullptr;

    QString m_currentDir;
    QList<Item> m_items; // of m_currentDir, also those that are not listed

    Request m_request = Request::None; // the one going on
    QString m_requestedDir;
    QString m_requestedFilter; // what was typed after the folder
    QFutureWatcher<Listing> m_watcher;

    WaitingSpinnerWidget *m_spinner = nullptr;
    QTimer m_spinner_delay; // most folders are read before it would show
};
