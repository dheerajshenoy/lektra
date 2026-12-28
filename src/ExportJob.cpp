#include "ExportJob.hpp"

#include "DocumentView.hpp"
#include "Model.hpp"

#include <QProgressDialog>

ExportJob::ExportJob(DocumentView *view, PageExport plan, bool showProgress,
                     QObject *parent)
    : QObject(parent), m_view(view), m_state(std::make_shared<State>()),
      m_cancel(std::make_shared<RenderCancel>()), m_show_progress(showProgress)
{
    m_state->plan             = std::move(plan);
    m_state->result.cancelled = true; // until the worker says how it went
    connect(&m_watcher, &QFutureWatcher<void>::finished, this,
            &ExportJob::finish);
}

ExportJob::~ExportJob()
{
    m_watcher.disconnect(this);
    m_cancel->cancel();
    m_watcher.waitForFinished();
    delete m_progress;
}

void
ExportJob::start()
{
    Model *model = m_view ? m_view->model() : nullptr;
    if (!model)
    {
        QTimer::singleShot(0, this, &ExportJob::finish);
        return;
    }

    if (m_show_progress)
    {
        m_progress = new QProgressDialog(tr("Exporting pages…"), tr("Cancel"),
                                         0, m_state->plan.pageCount(),
                                         m_view->window());
        m_progress->setWindowModality(Qt::WindowModal);
        m_progress->setMinimumDuration(PROGRESS_DELAY);
        m_progress->setAutoClose(false);
        m_progress->setAutoReset(false);
        connect(m_progress, &QProgressDialog::canceled, this,
                &ExportJob::cancel);
        connect(&m_progress_timer, &QTimer::timeout, this, [this]
        {
            if (m_progress && !m_cancel->cancelled())
                m_progress->setValue(m_state->pagesDone.load());
        });
        m_progress_timer.start(100);
    }

    m_watcher.setFuture(model->startExport(
        [model, state = m_state, cancel = m_cancel]
    {
        state->result = runPageExport(model, state->plan, cancel,
                                      [&state] { ++state->pagesDone; });
    }, m_cancel));
}

void
ExportJob::cancel()
{
    m_cancel->cancel(); // the worker stops soon, which ends the job
}

void
ExportJob::finish()
{
    m_progress_timer.stop();
    if (m_progress)
    {
        // Not deleted right away: this may be called from its setValue(),
        // which handles events
        m_progress->disconnect(this);
        m_progress->hide();
        m_progress->deleteLater();
    }
    emit finished(m_state->result);
    deleteLater();
}
