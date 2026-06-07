#ifndef PIDI_PRINT_H
#define PIDI_PRINT_H

#include "pdf.h"
#include <stdbool.h>

// Show the system print dialog and print the document via Win32 GDI. Pages are
// rendered (PDFium, BGRA) at up to ~300 DPI and fit-to-page on the chosen printer.
// Returns true if a job was spooled, false if cancelled or on error.
bool print_document(Pdf *p, int cur_page);

#endif
