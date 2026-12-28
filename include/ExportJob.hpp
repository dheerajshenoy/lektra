#pragma once

#include "PageExport.hpp"

#include <QFutureWatcher>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <atomic>
#include <memory>

class DocumentView;
class QProgressDialog;

// Writes pages to files in the background (see runPageExport()), with a
// progress dialog if it takes a while. It is cancelled when the document is
// closed or loaded again. Deletes itself when it is done.
class ExportJob : public QObject
{
    Q_OBJECT
public:
    // How long an export may take before its progress is shown, in ms.
    static constexpr int PROGRESS_DELAY = 500;

    ExportJob(DocumentView *view, PageExport plan, bool showProgress,
              QObject *parent = nullptr);
    ~ExportJob() override;

    void start();
    void cancel();

signals:
    // Once, when the job is over; never from inside start().
    void finished(const PageExportResult &result);

private:
    void finish();

    // Shared with the worker
    struct State
    {
        PageExport plan;
        PageExportResult result;
        std::atomic<int> pagesDone{0};
    };

    QPointer<DocumentView> m_view;
    std::shared_ptr<State> m_state;
    std::shared_ptr<RenderCancel> m_cancel;
    QFutureWatcher<void> m_watcher;
    QPointer<QProgressDialog> m_progress;
    QTimer m_progress_timer;
    bool m_show_progress = false;
};
