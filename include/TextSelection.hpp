#pragma once

#include <vector>

extern "C"
{
#include <mupdf/fitz.h>
}

// The quads covering the text between points a and b (in page space), in
// reading order. Neighbouring characters share a quad. Defined in
// src/model/Text.cpp.
std::vector<fz_quad> highlight_selection(fz_stext_page *stext_page, fz_point a,
                                         fz_point b);
