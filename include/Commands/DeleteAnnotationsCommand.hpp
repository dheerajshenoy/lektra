#pragma once

// This class represents a command to delete multiple annotations from a PDF
// document using the MuPDF library. It supports undo and redo functionality by
// inheriting from QUndoCommand. The command stores the necessary information to
// recreate all deleted annotations on undo.

#include "Model.hpp"

#include <QSet>
#include <QUndoCommand>
extern "C"
{
#include <mupdf/pdf.h>
}

class DeleteAnnotationsCommand : public QUndoCommand
{
public:
    DeleteAnnotationsCommand(Model *model, int pageno, const QSet<int> &objNums,
                             QUndoCommand *parent = nullptr)
        : QUndoCommand(objNums.size() == 1 ? "Delete Annotation"
                                           : "Delete Annotations",
                       parent),
          m_model(model), m_pageno(pageno)
    {
        captureAnnotationsData(objNums);
    }

    void undo() override
    {
        for (AnnotData &d : m_annotations)
        {
            const int removed = d.objNum;
            const QColor color = QColor::fromRgbF(d.color[0], d.color[1],
                                                  d.color[2], d.color[3]);
            switch (d.type)
            {
                case PDF_ANNOT_HIGHLIGHT:
                    d.objNum = m_model->addHighlightAnnotation(
                        m_pageno, d.quads, color, d.contents);
                    break;
                case PDF_ANNOT_UNDERLINE:
                    d.objNum = m_model->addUnderlineAnnotation(
                        m_pageno, d.quads, color, d.contents);
                    break;
                case PDF_ANNOT_SQUIGGLY:
                case PDF_ANNOT_STRIKE_OUT:
                    d.objNum = m_model->addMarkupAnnotation(
                        m_pageno, d.type, d.quads, color, d.contents);
                    break;
                case PDF_ANNOT_SQUARE:
                    d.objNum = m_model->addRectAnnotation(m_pageno, d.rect,
                                                          d.contents);
                    break;
                case PDF_ANNOT_CIRCLE:
                case PDF_ANNOT_POLYGON:
                case PDF_ANNOT_FREE_TEXT:
                    d.objNum = m_model->addShapeAnnotation(
                        m_pageno, d.type, d.rect, d.vertices, d.contents);
                    break;
                case PDF_ANNOT_TEXT:
                    d.objNum = m_model->addTextAnnotation(m_pageno, d.rect,
                                                          d.contents);
                    break;
                case PDF_ANNOT_STAMP:
                    if (!d.image.isEmpty())
                        d.objNum = m_model->addImageAnnotation(
                            m_pageno, d.image, d.frame, d.contents);
                    break;
                default:
                    break;
            }

            // Made again, it has another number than commands before this
            // one know it by.
            if (removed >= 0 && d.objNum >= 0)
                m_model->aliasAnnot(removed, d.objNum);

            // These are made in the configured colour, and nothing is made
            // without one
            const bool configured
                = d.type == PDF_ANNOT_SQUARE || d.type == PDF_ANNOT_CIRCLE
                  || d.type == PDF_ANNOT_POLYGON || d.type == PDF_ANNOT_TEXT
                  || d.type == PDF_ANNOT_FREE_TEXT;
            if (d.objNum >= 0 && d.type != PDF_ANNOT_STAMP
                && (configured || !d.hasColor))
                m_model->annotChangeColor(m_pageno, d.objNum, color,
                                          !d.hasColor);

            if (!d.contents.isEmpty())
                m_model->addAnnotComment(m_pageno, d.objNum, d.contents);
        }
    }

    void redo() override
    {
        std::vector<int> objNums;
        objNums.reserve(m_annotations.size());
        for (const AnnotData &d : m_annotations)
            if (d.objNum >= 0)
                objNums.push_back(d.objNum);

        m_model->removeAnnotations(m_pageno, objNums);
    }

private:
    struct AnnotData
    {
        int objNum = -1;
        enum pdf_annot_type type
        {
            PDF_ANNOT_UNKNOWN
        };
        float color[4] = {0, 0, 0, 1};
        bool hasColor  = true;
        float opacity  = 1.0f;
        fz_rect rect;
        std::vector<fz_quad> quads;
        std::vector<fz_point> vertices;
        QString contents;
        // An image: where it is and what it shows (PNG).
        Model::AnnotGeometry frame;
        QByteArray image;
    };

    void captureAnnotationsData(const QSet<int> &objNums)
    {
        if (!m_model || objNums.isEmpty())
            return;

        fz_context *ctx   = m_model->m_ctx;
        pdf_document *pdf = pdf_specifics(ctx, m_model->m_doc);
        if (!pdf)
            return;

        pdf_page *page = nullptr;
        AnnotData d; // out here, as an error in fz_try skips destructors

        std::unique_lock<std::mutex> lock(m_model->m_doc_mutex);
        fz_var(page);
        fz_try(ctx)
        {
            page = pdf_load_page(ctx, pdf, m_pageno);
            if (!page)
                fz_throw(ctx, FZ_ERROR_GENERIC, "Failed to load page");

            for (pdf_annot *a = pdf_first_annot(ctx, page); a;
                 a            = pdf_next_annot(ctx, a))
            {
                const int num = pdf_to_num(ctx, pdf_annot_obj(ctx, a));
                if (!objNums.contains(num))
                    continue;

                d         = AnnotData{};
                d.objNum  = num;
                d.type    = pdf_annot_type(ctx, a);
                d.opacity = pdf_annot_opacity(ctx, a);

                switch (d.type)
                {
                    case PDF_ANNOT_HIGHLIGHT:
                    case PDF_ANNOT_UNDERLINE:
                    case PDF_ANNOT_SQUIGGLY:
                    case PDF_ANNOT_STRIKE_OUT:
                        d.hasColor = Model::annotColorRgb(ctx, a, d.color);
                        d.color[3] = d.opacity;
                        for (int i = 0, c = pdf_annot_quad_point_count(ctx, a);
                             i < c; ++i)
                            d.quads.push_back(pdf_annot_quad_point(ctx, a, i));
                        break;

                    case PDF_ANNOT_SQUARE:
                        d.hasColor = Model::annotColorRgb(ctx, a, d.color);
                        d.color[3] = d.opacity;
                        d.rect     = pdf_annot_rect(ctx, a);
                        break;

                    case PDF_ANNOT_CIRCLE:
                        d.hasColor = Model::annotColorRgb(ctx, a, d.color);
                        d.color[3] = d.opacity;
                        d.rect     = pdf_annot_rect(ctx, a);
                        break;

                    case PDF_ANNOT_POLYGON:
                        d.hasColor = Model::annotColorRgb(ctx, a, d.color);
                        d.color[3] = d.opacity;
                        for (int i = 0, c = pdf_annot_vertex_count(ctx, a);
                             i < c; ++i)
                            d.vertices.push_back(pdf_annot_vertex(ctx, a, i));
                        break;

                    case PDF_ANNOT_FREE_TEXT: // the colour is the background
                    case PDF_ANNOT_TEXT:
                        d.hasColor = Model::annotColorRgb(ctx, a, d.color);
                        d.color[3] = d.opacity;
                        d.rect     = pdf_annot_rect(ctx, a);
                        break;

                    default:
                        d.rect = pdf_annot_rect(ctx, a);
                        break;
                }

                if (const char *c = pdf_annot_contents(ctx, a); c && *c)
                    d.contents = QString::fromUtf8(c);

                m_annotations.push_back(std::move(d));
            }
        }
        fz_always(ctx)
        {
            pdf_drop_page(ctx, page);
        }
        fz_catch(ctx)
        {
            qWarning() << "DeleteAnnotationsCommand: failed to capture:"
                       << fz_caught_message(ctx);
            fz_ignore_error(ctx);
        }
        lock.unlock(); // annotGeometry() takes it

        for (AnnotData &d : m_annotations)
        {
            if (d.type != PDF_ANNOT_STAMP)
                continue;
            if (m_model->annotGeometry(m_pageno, d.objNum, d.frame))
                d.image = m_model->annotImageData(m_pageno, d.objNum);
        }
    }

    Model *m_model = nullptr;
    int m_pageno   = -1;
    std::vector<AnnotData> m_annotations;
};
