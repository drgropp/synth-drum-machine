#ifndef RK_BROWSER_H
#define RK_BROWSER_H
// Module browser search. The query is split into words; a type matches if
// every word is found (case-insensitive) in its name, default label,
// category or description. Each word scores the fields it is found in
// (name exact 100, name prefix 60, elsewhere in the name 40, label 30,
// category 20, description 10); results are ranked by total, then by
// category and registry order. An empty query lists every type by category. Plain C.

#include "engine/registry.h"

const char* rk_category_name(FwCategory c); // "MIDI", "SOURCES", ...

// Fills out[] (up to max) and returns the count.
int rk_browser_search(const char* query, const FwModuleType** out, int max);

#endif
