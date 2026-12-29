#include "DjVuLib.hpp"

#include "DynLib.hpp"

#include <QDebug>

DjVuLib &
DjVuLib::get() noexcept
{
    static DjVuLib s;
    return s;
}

DjVuLib::DjVuLib() noexcept
{
    if (!DynLib::load(lib, "LEKTRA_LIB_DJVU", "djvulibre", {"21"}))
    {
        qCritical() << "Unable to load djvulibre";
        return;
    }

#define DJLOADSYM(field, sym)                                                  \
    field = reinterpret_cast<decltype(field)>(lib.resolve(sym));               \
    if (!field)                                                                \
    {                                                                          \
        qWarning() << "Missing symbol" << sym;                                 \
        return;                                                                \
    }

    DJLOADSYM(ctx_create, "ddjvu_context_create")
    DJLOADSYM(ctx_release, "ddjvu_context_release")
    // Prefer the UTF-8 variant so non-ASCII paths work on Windows too.
    // Fall back to the plain (locale-encoded) entry point for very old
    // libdjvulibre (< 3.5.24, ~2011); if only the plain one is
    // available the call site must encode the path in the OS locale.
    doc_create = reinterpret_cast<PFN_djvu_doc_create>(
        lib.resolve("ddjvu_document_create_by_filename_utf8"));
    if (doc_create)
    {
        doc_create_is_utf8 = true;
    }
    else
    {
        DJLOADSYM(doc_create, "ddjvu_document_create_by_filename")
    }
    DJLOADSYM(job_release, "ddjvu_job_release")
    DJLOADSYM(doc_job, "ddjvu_document_job")
    DJLOADSYM(doc_pagenum, "ddjvu_document_get_pagenum")
    DJLOADSYM(doc_pageinfo, "ddjvu_document_get_pageinfo")
    DJLOADSYM(doc_anno, "ddjvu_document_get_anno")
    DJLOADSYM(anno_keys, "ddjvu_anno_get_metadata_keys")
    DJLOADSYM(anno_meta, "ddjvu_anno_get_metadata")
    DJLOADSYM(anno_xmp, "ddjvu_anno_get_xmp")
    DJLOADSYM(mexp_release, "ddjvu_miniexp_release")
    DJLOADSYM(msg_wait, "ddjvu_message_wait")
    DJLOADSYM(msg_peek, "ddjvu_message_peek")
    DJLOADSYM(msg_pop, "ddjvu_message_pop")
    DJLOADSYM(page_create, "ddjvu_page_create_by_pageno")
    DJLOADSYM(job_status, "ddjvu_job_status")
    DJLOADSYM(page_job, "ddjvu_page_job")
    DJLOADSYM(page_setrot, "ddjvu_page_set_rotation")
    DJLOADSYM(page_dpi, "ddjvu_page_get_resolution")
    DJLOADSYM(page_width, "ddjvu_page_get_width")
    DJLOADSYM(page_height, "ddjvu_page_get_height")
    DJLOADSYM(page_render, "ddjvu_page_render")
    DJLOADSYM(fmt_create, "ddjvu_format_create")
    DJLOADSYM(fmt_roworder, "ddjvu_format_set_row_order")
    DJLOADSYM(fmt_release, "ddjvu_format_release")
    DJLOADSYM(mexp_symbol, "miniexp_symbol")
    DJLOADSYM(mexp_to_name, "miniexp_to_name")
#undef DJLOADSYM

    // version_str is informational; failure doesn't disable DjVu support
    version_str = reinterpret_cast<PFN_djvu_version>(
        lib.resolve("ddjvu_get_version_string"));

    // Neither does missing text support
    doc_pageinfo_full = reinterpret_cast<PFN_djvu_doc_pageinfo_full>(
        lib.resolve("ddjvu_document_get_pageinfo_imp"));
    doc_text = reinterpret_cast<PFN_djvu_doc_text>(
        lib.resolve("ddjvu_document_get_pagetext"));
    mexp_stringp
        = reinterpret_cast<PFN_mexp_stringp>(lib.resolve("miniexp_stringp"));
    mexp_to_str
        = reinterpret_cast<PFN_mexp_to_str>(lib.resolve("miniexp_to_str"));

    ok = true;
}
