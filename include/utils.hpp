#pragma once

#include "DispatchType.hpp"

#include <QColor>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QPointF>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cstdint>
#include <locale>
#include <string_view>
#include <vector>

extern "C"
{
#include <mupdf/fitz.h>
}

static inline float
min4(float a, float b, float c, float d) noexcept
{
    return std::min({a, b, c, d});
}

static inline float
max4(float a, float b, float c, float d) noexcept
{
    return std::max({a, b, c, d});
}

static inline float
quad_top(const fz_quad &q) noexcept
{
    return min4(q.ul.y, q.ur.y, q.ll.y, q.lr.y);
}

static inline float
quad_bottom(const fz_quad &q) noexcept
{
    return max4(q.ul.y, q.ur.y, q.ll.y, q.lr.y);
}

static inline float
quad_left(const fz_quad &q) noexcept
{
    return min4(q.ul.x, q.ur.x, q.ll.x, q.lr.x);
}

static inline float
quad_right(const fz_quad &q) noexcept
{
    return max4(q.ul.x, q.ur.x, q.ll.x, q.lr.x);
}

std::vector<fz_rect>
merge_selected_character_rects(
    const std::vector<fz_rect> &selected_character_rects) noexcept;

bool
is_consequtive(const fz_rect &rect1, const fz_rect &rect2) noexcept;

fz_rect
bound_rects(const std::vector<fz_rect> &rects) noexcept;

std::vector<fz_quad>
quads_from_rects(const std::vector<fz_rect> &rects) noexcept;

fz_quad
quad_from_rect(const fz_rect &r) noexcept;

std::vector<fz_quad>
merged_quads_from_quads(const std::vector<fz_quad> &quads) noexcept;

bool
same_line(const fz_quad &a, const fz_quad &b) noexcept;

std::vector<fz_quad>
merge_quads_by_line(const std::vector<fz_quad> &input) noexcept;

static inline float
quad_y_center(const fz_quad &q) noexcept
{
    return (q.ul.y + q.ll.y + q.ur.y + q.lr.y) * 0.25f;
}

fz_quad
getQuadForSubstring(fz_stext_line *line, int start, int len);

static inline bool
charEqual(uint32_t a, uint32_t b, bool caseSensitive) noexcept
{
    if (caseSensitive)
        return a == b;

    return fz_tolower(a) == fz_tolower(b);
}

static inline double
deg2rad(double deg) noexcept
{
    return deg * (3.14159265358979323846 / 180.0);
}

static inline void
trim_ws(std::wstring &s)
{
    auto is_space = [](wchar_t c)
    {
        return std::isspace(c, std::locale(""));
    };

    auto it = std::find_if_not(s.begin(), s.end(), is_space);
    s.erase(s.begin(), it);

    while (!s.empty() && is_space(s.back()))
        s.pop_back();
}

bool
parseHexColor(std::string_view s, uint32_t &out);

static inline QColor
rgbaToQColor(uint32_t rgba) noexcept
{
    return QColor((rgba >> 24) & 0xFF, (rgba >> 16) & 0xFF, (rgba >> 8) & 0xFF,
                  rgba & 0xFF);
}

void
normalize_whitespace(std::string &s);

void
collapse_spaces(std::string &s);

void
remove_utf8_junk(std::string &s);

std::string
clean_join_pdf_text(const std::string &input);

void
clean_pdf_text(std::string &s);

QCursor
createLaserPointerCursor(int size = 24, const QColor &color = Qt::red);

/* NOTE: Do not call this function, call PPRINT macro instead */
template <typename... Ts>
inline void
__pprint(Ts &&...args)
{
    QDebug dbg = qDebug();
    dbg.nospace();
    dbg.noquote();

    dbg << "--------------------------------";
    ((dbg << std::forward<Ts>(args) << ' '), ...);
    dbg << "--------------------------------";
}

#ifndef NDEBUG
    #define PPRINT(...) __pprint(__VA_ARGS__)
#else
    #define PPRINT(...)                                                        \
        do                                                                     \
        {                                                                      \
        } while (0)
#endif

template <typename... Args>
static QString
joinPaths(Args &&...args)
{
    QString result;
    const QChar sep = QDir::separator();
    ([&](const QString &part)
    {
        if (part.isEmpty())
            return;
        if (result.isEmpty())
        {
            result = part;
        }
        else
        {
            if (!result.endsWith(sep) && !part.startsWith(sep))
                result += sep;
            else if (result.endsWith(sep) && part.startsWith(sep))
                result.chop(1);
            result += part;
        }
    }(std::forward<Args>(args)), ...);
    return QDir::cleanPath(result);
}

static inline QString
supportedFormats()
{
    return "Documents ("
           "*.pdf "
           "*.ai " // Adobe Illustrator — PDF-compatible, opens via the PDF path
           "*.djvu *.djv "
           "*.oxps *.xps "
           "*.cbz *.cbr *.cb7 *.cbt "
           "*.epub "
           "*.fb2 *.fbz "
           "*.mobi "
           "*.html *.htm *.xhtml "
           "*.md "
           "*.txt *.text *.log "
           "*.docx *.xlsx *.pptx);;"
           "Images ("
           "*.jpg *.jpeg "
           "*.png *.apng "
           "*.tiff *.tif "
           "*.svg "
           "*.bmp "
           "*.gif "
           "*.webp "
           "*.jxl "
           "*.tga "
           "*.ico "
           "*.ppm *.pgm *.pbm *.pam "
           "*.psd "
           "*.jp2 *.j2k *.jpx *.jpf *.j2c);;"
           "All Files (*.*)";
}

// The extensions in supportedFormats(), in lower case and without the dot
static inline const QSet<QString> &
supportedExtensions()
{
    static const QSet<QString> extensions = []
    {
        QSet<QString> set;
        static const QRegularExpression pattern(QStringLiteral("\\*\\.(\\w+)"));
        for (const auto &match : pattern.globalMatch(supportedFormats()))
            set.insert(match.captured(1));
        return set;
    }();
    return extensions;
}
