#include "print.h"

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <stdlib.h>
#include <string.h>

#define PRINT_MAX_DPI 300

bool print_document(Pdf *p, int cur_page) {
    (void)cur_page;
    int npages = pdf_page_count(p);
    if (npages <= 0) return false;

    PRINTDLGW pd;
    memset(&pd, 0, sizeof pd);
    pd.lStructSize = sizeof pd;
    pd.Flags = PD_RETURNDC | PD_USEDEVMODECOPIESANDCOLLATE | PD_NOSELECTION;
    pd.nMinPage = 1; pd.nMaxPage = (WORD)npages;
    pd.nFromPage = 1; pd.nToPage = (WORD)npages;
    pd.nCopies = 1;
    if (!PrintDlgW(&pd)) return false;        // cancelled
    HDC hdc = pd.hDC;
    if (!hdc) return false;

    int first = 0, last = npages - 1;
    if (pd.Flags & PD_PAGENUMS) { first = pd.nFromPage - 1; last = pd.nToPage - 1; }
    if (first < 0) first = 0; if (last >= npages) last = npages - 1;

    int dpiX = GetDeviceCaps(hdc, LOGPIXELSX), dpiY = GetDeviceCaps(hdc, LOGPIXELSY);
    int availW = GetDeviceCaps(hdc, HORZRES), availH = GetDeviceCaps(hdc, VERTRES);

    DOCINFOW di; memset(&di, 0, sizeof di); di.cbSize = sizeof di; di.lpszDocName = L"pidi";
    if (StartDocW(hdc, &di) <= 0) { DeleteDC(hdc); return false; }

    bool ok = true;
    for (int pg = first; pg <= last && ok; pg++) {
        float pw, ph; pdf_page_size(p, pg, &pw, &ph);
        if (pw <= 0 || ph <= 0) continue;

        // render resolution (cap DPI to bound memory), preserving aspect
        int rdpi = dpiY < PRINT_MAX_DPI ? dpiY : PRINT_MAX_DPI;
        int rw = (int)(pw / 72.0f * rdpi), rh = (int)(ph / 72.0f * rdpi);
        if (rw < 1) rw = 1; if (rh < 1) rh = 1;

        uint8_t *buf = (uint8_t *)malloc((size_t)rw * rh * 4);
        if (!buf) { ok = false; break; }
        if (!pdf_render_ex(p, pg, rw, rh, 0, buf, false)) { free(buf); continue; }

        // fit the full physical page into the printable area, centered
        float pagePxW = pw / 72.0f * dpiX, pagePxH = ph / 72.0f * dpiY;
        float s = availW / pagePxW; if (availH / pagePxH < s) s = availH / pagePxH;
        int destW = (int)(pagePxW * s), destH = (int)(pagePxH * s);
        int destX = (availW - destW) / 2, destY = (availH - destH) / 2;

        BITMAPINFO bmi; memset(&bmi, 0, sizeof bmi);
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = rw;
        bmi.bmiHeader.biHeight = -rh;          // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        if (StartPage(hdc) > 0) {
            SetStretchBltMode(hdc, HALFTONE);
            SetBrushOrgEx(hdc, 0, 0, NULL);
            StretchDIBits(hdc, destX, destY, destW, destH, 0, 0, rw, rh, buf, &bmi, DIB_RGB_COLORS, SRCCOPY);
            if (EndPage(hdc) <= 0) ok = false;
        }
        free(buf);
    }

    EndDoc(hdc);
    DeleteDC(hdc);
    return ok;
}

#else
bool print_document(Pdf *p, int cur_page) { (void)p; (void)cur_page; return false; }
#endif
