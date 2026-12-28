// Printer device contexts. Shared by dc.cpp (device capabilities), text.mm (vector text) and the common
// dialogs (print setup).
#pragma once
#include "gdi/gdi_internal.h"

namespace gdi {

int printerDeviceCaps(const Dc& dc, int index);

// What the user chose in a print dialog. The next printer DC without a DEVMODE uses it, and a job whose
// settings were confirmed this way is printed without showing the macOS print panel again.
struct PrintSetup {
    double paperWpt = 612, paperHpt = 792;   // paper as fed, portrait
    bool landscape = false;
    int copies = 1;
    bool confirmed = false;                  // a print dialog was shown and accepted
    std::string printer;                     // UTF-8 host printer name, informational
};
PrintSetup& printSetup();


// DEVMODE (68 bytes) <-> setup. encode fills a complete structure for the built-in driver.
void encodeDevMode(const PrintSetup& s, u8 out[68]);
bool decodeDevMode(const u8* p, size_t n, PrintSetup& s);
void installPrinter();                       // WIN.INI entries; no effect until the file system is up
constexpr const char* kPrinterName = "Mac Printer";
constexpr const char* kPrinterDriver = "MACPRN";
constexpr const char* kPrinterPort = "PDF:";

// Text goes to the page raster like everything else, so that raster operations keep working on it. The
// run is also remembered; if nothing touched its pixels until the page ends, the raster gets its old
// background back and the PDF receives real text instead.
struct TextRun {
    std::shared_ptr<RealFont> font;
    std::string chars;
    std::vector<double> x;                   // pen positions along the baseline, device units
    double originX = 0, originY = 0;         // baseline start, device units
    double angle = 0;
    u32 pixel = 0;
    Region clip;
    struct Bar { double x, y, w, h; };       // underline and strikeout, relative to the origin
    std::vector<Bar> bars;
};
void printTextBegin(Dc& dc, const Rect& bounds);
void printTextEnd(Dc& dc, TextRun run);

}  // namespace gdi
