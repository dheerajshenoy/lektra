#pragma once

#include <QString>

// What the search bar shows of the search in a view.
struct SearchState
{
    QString term;
    bool regex = false;
    int count  = -1; // negative: not known (yet)
    int index  = -1; // of the current hit, or negative
    bool busy  = false;
};
