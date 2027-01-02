#pragma once

#include <optional>
#include <string>
#include <vector>

extern "C"
{
#include <mupdf/fitz.h>
}

// Defined in src/model/Text.cpp. Both take the text between points a and b (in
// page space), in either order, so what is shown as selected is what is copied.
// Without a, from the start of the page; without b, to its end.

// The quads covering the text, in reading order. Neighbouring characters share
// a quad.
std::vector<fz_quad> highlight_selection(fz_stext_page *stext_page,
                                         std::optional<fz_point> a,
                                         std::optional<fz_point> b);

// The text as UTF-8, with a line break after each line that it goes beyond.
std::string copy_selection(fz_stext_page *stext_page, std::optional<fz_point> a,
                           std::optional<fz_point> b);
