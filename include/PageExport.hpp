#pragma once

#include <QHash>
#include <QImage>
#include <QString>
#include <QStringList>
#include <functional>
#include <memory>
#include <vector>

class Model;
struct RenderCancel;

// An export of pages that has been checked and is ready to be written: see
// DocumentView::planExport(). It holds all that is needed from the view, so
// runPageExport() can work on another thread.
struct PageExport
{
    enum class Kind
    {
        Picture,    // one picture for each page
        Writer,     // MuPDF's document writers, see Model::exportWithWriter()
        PicturePdf, // a pdf with the pages as pictures
    };

    struct File
    {
        QString path;
        std::vector<int> pages; // 0-based
    };

    Kind kind = Kind::Picture;
    QString format; // the lower case extension
    int dpi = 150;
    std::vector<File> files;
    QString imageFile;         // an image document that Qt can read again
    QHash<int, QImage> screen; // what the view shows, for pages that cannot
                               // be drawn otherwise

    [[nodiscard]] int pageCount() const noexcept
    {
        int count = 0;
        for (const File &file : files)
            count += static_cast<int>(file.pages.size());
        return count;
    }
};

struct PageExportResult
{
    bool ok        = false;
    bool cancelled = false;
    QString error;       // why it failed; empty if it was cancelled
    QStringList written; // the finished files, also if it did not end well
};

// Writes the files, one after another. A file that exists is only replaced
// once the new one is complete. May run on any thread; `model` has to wait for
// it before the document goes away (Model::startExport() does). `pageDone` is
// called after each page. `cancel` is optional.
PageExportResult
runPageExport(Model *model, const PageExport &plan,
              const std::shared_ptr<RenderCancel> &cancel = nullptr,
              const std::function<void()> &pageDone       = {}) noexcept;
