// Printing: a 300 dpi page raster that ends up in a PDF, the Escape interface, the 3.1 document functions
// and the built-in printer driver MACPRN.
#include "gdi/realfont.h"

#include <CoreGraphics/CoreGraphics.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include "common/win16_consts.h"
#include "gdi/print.h"
#define ResType Win16ResType             // MacTypes.h already has a typedef of this name
#include "kernel/module.h"
#undef ResType

namespace gdi {
using namespace win16;

struct PrintJob {
    static constexpr int kDpi = 300, kMargin = 75;      // a quarter inch, like the lasers of the time

    // geometry in device pixels, orientation applied
    int paperW = 0, paperH = 0;
    int w = 0, h = 0;                                   // printable area
    PrintSetup setup;
    bool infoOnly = false;

    // document
    enum class State : u8 { Idle, Doc, Aborted } state = State::Idle;
    bool inPage = false, bandGiven = false, bandDone = false;
    std::string title, pdfPath, outputPath;             // host paths
    CGContextRef pdf = nullptr;
    int pages = 0;
    FarPtr abortProc;
    bool inAbortProc = false;

    // current page
    std::vector<u32> px;
    struct SavedRun { TextRun run; Rect bounds; bool uniform = false; std::vector<u32> back; u64 after = 0; };
    std::vector<SavedRun> runs;
    SavedRun open;                                      // between printTextBegin and printTextEnd

    ~PrintJob() { discard(); }
    void setGeometry() {
        auto toPx = [](double pt) { return std::max(4 * kMargin, int(std::lround(pt * kDpi / 72))); };
        paperW = toPx(setup.landscape ? setup.paperHpt : setup.paperWpt);
        paperH = toPx(setup.landscape ? setup.paperWpt : setup.paperHpt);
        w = paperW - 2 * kMargin;
        h = paperH - 2 * kMargin;
    }
    void applyTo(Dc& dc) const {
        dc.devW = w;
        dc.devH = h;
        dc.dpiX = dc.dpiY = kDpi;
        dc.vis = Region(Rect{0, 0, w, h});
    }
    bool start(const std::string& name);
    void beginPage();
    void finishPage();
    bool finish();
    void discard();
};

namespace {

constexpr s16 kSpError = -1, kSpAppAbort = -2;

struct Paper { u16 id; double w, h; const char* name; };   // points, portrait
constexpr double mm(double v) { return v * 72 / 25.4; }
constexpr Paper kPapers[] = {
    {DMPAPER_LETTER, 612, 792, "Letter 8 1/2 x 11 in"}, {DMPAPER_TABLOID, 792, 1224, "Tabloid 11 x 17 in"},
    {DMPAPER_LEGAL, 612, 1008, "Legal 8 1/2 x 14 in"}, {DMPAPER_STATEMENT, 396, 612, "Statement 5 1/2 x 8 1/2 in"},
    {DMPAPER_EXECUTIVE, 522, 756, "Executive 7 1/4 x 10 1/2 in"}, {DMPAPER_A3, mm(297), mm(420), "A3 297 x 420 mm"},
    {DMPAPER_A4, mm(210), mm(297), "A4 210 x 297 mm"}, {DMPAPER_A5, mm(148), mm(210), "A5 148 x 210 mm"},
    {DMPAPER_B4, mm(257), mm(364), "B4 257 x 364 mm"}, {DMPAPER_B5, mm(182), mm(257), "B5 182 x 257 mm"},
    {DMPAPER_FOLIO, 612, 936, "Folio 8 1/2 x 13 in"}, {DMPAPER_ENV_10, 297, 684, "Envelope #10 4 1/8 x 9 1/2 in"},
    {DMPAPER_ENV_DL, mm(110), mm(220), "Envelope DL 110 x 220 mm"}, {DMPAPER_ENV_C5, mm(162), mm(229), "Envelope C5 162 x 229 mm"},
};
const Paper* paperById(int id) { for (const Paper& p : kPapers) if (p.id == id) return &p; return nullptr; }
const Paper* paperBySize(double w, double h) {
    for (const Paper& p : kPapers) if (std::abs(p.w - w) < 3 && std::abs(p.h - h) < 3) return &p;
    return nullptr;
}

PrintSetup defaultSetup() {
    PrintSetup s;
    static NSSet<NSString*>* letter = [NSSet setWithArray:@[@"US", @"CA", @"MX", @"PR", @"PH", @"CL", @"CO", @"VE", @"CR", @"GT", @"PA", @"NI", @"SV", @"DO"]];
    NSString* country = NSLocale.currentLocale.countryCode;
    const Paper* p = paperById(!country || [letter containsObject:country] ? DMPAPER_LETTER : DMPAPER_A4);
    s.paperWpt = p->w;
    s.paperHpt = p->h;
    return s;
}

NSString* nsPath(const std::string& p) { return [NSString stringWithUTF8String:p.c_str()] ?: @""; }

u64 mix(u64 h, u64 v) { h ^= v; h *= 0x9E3779B97F4A7C15ull; return h ^ (h >> 29); }
u64 hashRect(const PrintJob& j, const Rect& r) {
    u64 h = 1469598103934665603ull;
    for (int y = r.top; y < r.bottom; y++) {
        const u32* p = &j.px[size_t(y) * size_t(j.w)];
        int x = r.left;
        for (; x + 1 < r.right; x += 2) h = mix(h, u64(p[x]) | u64(p[x + 1]) << 32);
        if (x < r.right) h = mix(h, p[x]);
    }
    return h;
}

void drawRun(CGContextRef c, const PrintJob::SavedRun& s) {
    const TextRun& t = s.run;
    RealFont& f = *t.font;
    CGContextSaveGState(c);
    std::vector<CGRect> clip;
    for (const Rect& r : t.clip.rects()) clip.push_back(CGRectMake(r.left, r.top, r.w(), r.h()));
    CGContextClipToRects(c, clip.data(), clip.size());
    double rgb[3] = {double(t.pixel >> 16 & 255) / 255, double(t.pixel >> 8 & 255) / 255, double(t.pixel & 255) / 255};
    CGContextSetRGBFillColor(c, rgb[0], rgb[1], rgb[2], 1);
    CGContextSetRGBStrokeColor(c, rgb[0], rgb[1], rgb[2], 1);
    CGContextTranslateCTM(c, t.originX, t.originY);
    CGContextScaleCTM(c, 1, -1);                            // device space has y down
    CGContextRotateCTM(c, t.angle);
    CGContextSetTextMatrix(c, CGAffineTransformIdentity);
    if (f.synthBold) { CGContextSetTextDrawingMode(c, kCGTextFillStroke); CGContextSetLineWidth(c, std::max(1.0, f.em / 24.0)); }
    for (size_t i = 0; i < t.chars.size();) {               // one call per stretch of characters from the same font
        u8 ch = u8(t.chars[i]);
        if (f.gkind[ch] != RealFont::Glyph::Normal) { i++; continue; }
        std::vector<CGGlyph> g;
        std::vector<CGPoint> at;
        u8 which = f.fontOf[ch];
        for (; i < t.chars.size(); i++) {
            u8 k = u8(t.chars[i]);
            if (f.gkind[k] == RealFont::Glyph::Blank) continue;
            if (f.fontOf[k] != which) break;
            g.push_back(f.gid[k]);
            at.push_back(CGPointMake(t.x[i] / f.hscale, 0));
        }
        CGContextSaveGState(c);
        CGContextScaleCTM(c, f.hscale, 1);
        CTFontDrawGlyphs(f.fonts[which].get(), g.data(), at.data(), g.size(), c);
        CGContextRestoreGState(c);
    }
    for (const TextRun::Bar& b : t.bars) CGContextFillRect(c, CGRectMake(b.x, -b.y - b.h, b.w, b.h));
    CGContextRestoreGState(c);
}

}  // namespace

PrintSetup& printSetup() {
    static PrintSetup s = defaultSetup();
    return s;
}

// ---- the document --------------------------------------------------------------------------------
bool PrintJob::start(const std::string& name) {
    discard();
    static int serial = 0;
    NSString* dir = [NSTemporaryDirectory() stringByAppendingPathComponent:@"MacWin3-Print"];
    [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    if (!serial) {                                          // jobs of earlier sessions have been printed by now
        NSFileManager* fm = NSFileManager.defaultManager;
        for (NSString* f in [fm contentsOfDirectoryAtPath:dir error:nil]) {
            NSString* path = [dir stringByAppendingPathComponent:f];
            NSDate* made = [fm attributesOfItemAtPath:path error:nil].fileModificationDate;
            if ([f hasPrefix:@"job-"] && made && made.timeIntervalSinceNow < -86400) [fm removeItemAtPath:path error:nil];
        }
    }
    NSString* file = [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"job-%d-%d.pdf", getpid(), ++serial]];
    title = name.empty() ? "Untitled" : name;
    NSDictionary* info = @{(__bridge id)kCGPDFContextTitle : nsPath(text::toUtf8(title)), (__bridge id)kCGPDFContextCreator : @"MacWin3"};
    CGRect box = CGRectMake(0, 0, paperW * 72.0 / kDpi, paperH * 72.0 / kDpi);
    pdf = CGPDFContextCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:file], &box, (__bridge CFDictionaryRef)info);
    if (!pdf) return false;
    pdfPath = file.fileSystemRepresentation;
    state = State::Doc;
    pages = 0;
    inPage = bandGiven = bandDone = false;
    return true;
}
void PrintJob::beginPage() {
    px.assign(size_t(w) * size_t(h), 0xFFFFFFFF);
    runs.clear();
    inPage = true;
}
void PrintJob::finishPage() {
    if (!pdf) return;
    if (!inPage) beginPage();
    // Last text first: a run becomes real text when its pixels are still what it left behind. Putting its
    // background back uncovers the state in which the run before it was drawn.
    std::vector<const SavedRun*> live;
    for (size_t i = runs.size(); i-- > 0;) {
        SavedRun& s = runs[i];
        const Rect& r = s.bounds;
        if (hashRect(*this, r) != s.after) continue;
        for (int y = r.top; y < r.bottom; y++) {
            u32* d = &px[size_t(y) * size_t(w) + size_t(r.left)];
            if (s.uniform) std::fill_n(d, r.w(), s.back[0]);
            else std::copy_n(&s.back[size_t(y - r.top) * size_t(r.w())], r.w(), d);
        }
        live.push_back(&s);
    }
    // What remains is raster. Only the inked part goes into the file.
    int top = h, bottom = 0, left = w, right = 0;
    for (int y = 0; y < h; y++) {
        const u32* p = &px[size_t(y) * size_t(w)];
        int a = 0, b = w;
        while (a < w && p[a] == 0xFFFFFFFF) a++;
        if (a == w) continue;
        while (p[b - 1] == 0xFFFFFFFF) b--;
        top = std::min(top, y);
        bottom = y + 1;
        left = std::min(left, a);
        right = std::max(right, b);
    }
    CGRect box = CGRectMake(0, 0, paperW * 72.0 / kDpi, paperH * 72.0 / kDpi);
    NSDictionary* page = @{(__bridge id)kCGPDFContextMediaBox : [NSData dataWithBytes:&box length:sizeof box]};
    CGPDFContextBeginPage(pdf, (__bridge CFDictionaryRef)page);
    CGContextSaveGState(pdf);
    double k = 72.0 / kDpi;                                 // device space: 300 dpi, y down, origin at the printable area
    CGContextTranslateCTM(pdf, kMargin * k, (paperH - kMargin) * k);
    CGContextScaleCTM(pdf, k, -k);
    if (right > left) {
        int iw = right - left, ih = bottom - top;
        bool gray = true;
        for (int y = top; y < bottom && gray; y++)
            for (int x = left; x < right; x++) {
                u32 v = px[size_t(y) * size_t(w) + size_t(x)];
                if ((v & 255) != (v >> 8 & 255) || (v & 255) != (v >> 16 & 255)) { gray = false; break; }
            }
        size_t bpp = gray ? 1 : 3;
        NSMutableData* d = [NSMutableData dataWithLength:size_t(iw) * size_t(ih) * bpp];
        u8* o = static_cast<u8*>(d.mutableBytes);
        for (int y = top; y < bottom; y++)
            for (int x = left; x < right; x++) {
                u32 v = px[size_t(y) * size_t(w) + size_t(x)];
                if (!gray) { *o++ = u8(v >> 16); *o++ = u8(v >> 8); }
                *o++ = u8(v);
            }
        CfRef<CGColorSpaceRef> cs(CGColorSpaceCreateWithName(gray ? kCGColorSpaceGenericGrayGamma2_2 : kCGColorSpaceSRGB));
        CfRef<CGDataProviderRef> dp(CGDataProviderCreateWithCFData((__bridge CFDataRef)d));
        CfRef<CGImageRef> im(CGImageCreate(size_t(iw), size_t(ih), 8, 8 * bpp, size_t(iw) * bpp, cs.get(), kCGImageAlphaNone, dp.get(), nullptr,
                                           false, kCGRenderingIntentDefault));
        CGContextSaveGState(pdf);
        CGContextTranslateCTM(pdf, left, bottom);
        CGContextScaleCTM(pdf, 1, -1);
        CGContextDrawImage(pdf, CGRectMake(0, 0, iw, ih), im.get());
        CGContextRestoreGState(pdf);
    }
    for (size_t i = live.size(); i-- > 0;) drawRun(pdf, *live[i]);
    CGContextRestoreGState(pdf);
    CGPDFContextEndPage(pdf);
    pages++;
    inPage = false;
    runs.clear();
    open = {};
}
bool PrintJob::finish() {
    if (state != State::Doc) return false;
    bool ink = !runs.empty();
    if (inPage && !ink) ink = std::any_of(px.begin(), px.end(), [](u32 v) { return v != 0xFFFFFFFF; });
    if (inPage && ink) finishPage();                        // page left open by the program
    CGPDFContextClose(pdf);
    CGContextRelease(pdf);
    pdf = nullptr;
    std::string path = std::exchange(pdfPath, {});
    state = State::Idle;
    inPage = false;
    px = {};
    std::error_code ec;
    if (!pages) { std::filesystem::remove(path, ec); return true; }
    if (!outputPath.empty()) {                              // printing to a file
        std::filesystem::copy_file(path, outputPath, std::filesystem::copy_options::overwrite_existing, ec);
        bool ok = !ec;
        std::filesystem::remove(path, ec);
        return ok;
    }
    platform().submitPrintJob(path, text::toUtf8(title), std::max(1, setup.copies), !setup.confirmed);
    return true;
}
void PrintJob::discard() {
    if (pdf) {
        CGPDFContextClose(pdf);
        CGContextRelease(pdf);
        pdf = nullptr;
    }
    if (!pdfPath.empty()) { std::error_code ec; std::filesystem::remove(pdfPath, ec); pdfPath.clear(); }
    px = {};
    runs.clear();
    open = {};
    inPage = false;
    state = State::Idle;
}

// ---- drawing support -----------------------------------------------------------------------------
static u32 g_printSerial = 0;
u32 printSerial() { return g_printSerial; }

// Printer pages are only touched by the task that holds the baton, so no lock is needed.
bool printerCanvas(Dc& dc, Canvas& cv, std::unique_lock<std::mutex>&) {
    g_printSerial++;
    PrintJob* j = dc.job.get();
    if (!j || j->infoOnly || j->state != PrintJob::State::Doc) return false;
    if (!j->inPage) j->beginPage();
    cv.px = j->px.data();
    cv.stride = cv.pw = j->w;
    cv.ph = j->h;
    cv.scale = 1;
    cv.orgX = cv.orgY = 0;
    return true;
}

void printTextBegin(Dc& dc, const Rect& bounds) {
    PrintJob* j = dc.job.get();
    if (!j || !j->inPage) return;
    j->open = {};
    Rect r = bounds.intersect({0, 0, j->w, j->h});
    j->open.bounds = r;
    if (r.empty()) return;
    u32 first = j->px[size_t(r.top) * size_t(j->w) + size_t(r.left)];
    bool uniform = true;
    for (int y = r.top; y < r.bottom && uniform; y++) {
        const u32* p = &j->px[size_t(y) * size_t(j->w)];
        uniform = std::all_of(p + r.left, p + r.right, [&](u32 v) { return v == first; });
    }
    j->open.uniform = uniform;
    if (uniform) { j->open.back = {first}; return; }
    j->open.back.reserve(size_t(r.w()) * size_t(r.h()));
    for (int y = r.top; y < r.bottom; y++) {
        const u32* p = &j->px[size_t(y) * size_t(j->w)];
        j->open.back.insert(j->open.back.end(), p + r.left, p + r.right);
    }
}
void printTextEnd(Dc& dc, TextRun run) {
    PrintJob* j = dc.job.get();
    if (!j || !j->inPage || j->open.bounds.empty()) return;
    if (run.font->kind != RealFont::Kind::Outline) return;  // bitmap fonts stay bitmaps
    for (char c : run.chars) if (run.font->gkind[u8(c)] == RealFont::Glyph::Box) return;
    j->open.after = hashRect(*j, j->open.bounds);
    j->open.run = std::move(run);
    j->runs.push_back(std::move(j->open));
    j->open = {};
}

// ---- DEVMODE -------------------------------------------------------------------------------------
void encodeDevMode(const PrintSetup& s, u8 out[68]) {
    std::memset(out, 0, 68);
    std::strcpy(reinterpret_cast<char*>(out), kPrinterName);
    auto w = [&](int at, int v) { out[at] = u8(v); out[at + 1] = u8(v >> 8); };
    const Paper* p = paperBySize(s.paperWpt, s.paperHpt);
    w(32, DM_SPECVERSION);
    w(34, 0x0100);
    w(36, 68);
    w(40, DM_ORIENTATION | DM_PAPERSIZE | DM_PAPERLENGTH | DM_PAPERWIDTH | DM_COPIES | DM_DEFAULTSOURCE | DM_PRINTQUALITY | DM_COLOR | DM_YRESOLUTION | DM_TTOPTION);
    w(44, s.landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT);
    w(46, p ? p->id : DMPAPER_USER);
    w(48, int(std::lround(s.paperHpt * 254 / 72)));
    w(50, int(std::lround(s.paperWpt * 254 / 72)));
    w(52, 100);
    w(54, std::max(1, s.copies));
    w(56, DMBIN_AUTO);
    w(58, PrintJob::kDpi);
    w(60, DMCOLOR_COLOR);
    w(62, DMDUP_SIMPLEX);
    w(64, PrintJob::kDpi);
    w(66, DMTT_DOWNLOAD);
}
bool decodeDevMode(const u8* p, size_t n, PrintSetup& s) {
    if (n < 46) return false;
    auto w = [&](size_t at) { return at + 2 <= n ? p[at] | p[at + 1] << 8 : 0; };
    if (size_t size = size_t(w(36)); size < 44 || w(32) < 0x0300) return false;
    u32 fields = u32(w(40));
    if (fields & DM_ORIENTATION) s.landscape = w(44) == DMORIENT_LANDSCAPE;
    double len = (fields & DM_PAPERLENGTH) ? w(48) * 72 / 254.0 : 0, wid = (fields & DM_PAPERWIDTH) ? w(50) * 72 / 254.0 : 0;
    const Paper* paper = (fields & DM_PAPERSIZE) ? paperById(w(46)) : nullptr;
    if (paper) { s.paperWpt = paper->w; s.paperHpt = paper->h; }
    else {
        if (wid >= 72 && wid < 4000) s.paperWpt = wid;
        if (len >= 72 && len < 4000) s.paperHpt = len;
    }
    if ((fields & DM_COPIES) && w(54) > 0) s.copies = std::min(w(54), 999);
    return true;
}
static bool readDevMode(FarPtr p, PrintSetup& s) {
    if (!p || !mem::valid(p, 46)) return false;
    u32 n = std::min<u32>(68, std::max<u32>(46, mem::rd16(p + 36)));
    return mem::valid(p, n) && decodeDevMode(mem::ptr(p, n), n, s);
}

std::unique_ptr<Dc> createPrinterDC(bool infoOnly, FarPtr devmode) {
    auto d = std::make_unique<Dc>();
    d->kind = infoOnly ? DcKind::Info : DcKind::Printer;
    d->job = std::make_shared<PrintJob>();
    d->job->infoOnly = infoOnly;
    d->job->setup = printSetup();
    if (readDevMode(devmode, d->job->setup)) d->job->setup.confirmed = printSetup().confirmed;
    d->job->setGeometry();
    d->job->applyTo(*d);
    return d;
}

int printerDeviceCaps(const Dc& dc, int index) {
    const int w = dc.job ? dc.job->w : dc.devW, h = dc.job ? dc.job->h : dc.devH;
    switch (index) {
    case DRIVERVERSION: return 0x030A;
    case TECHNOLOGY: return DT_RASPRINTER;
    case HORZSIZE: return int(std::lround(w * 25.4 / dc.dpiX));
    case VERTSIZE: return int(std::lround(h * 25.4 / dc.dpiY));
    case HORZRES: return w;
    case VERTRES: return h;
    case BITSPIXEL: return 24;
    case PLANES: return 1;
    case NUMBRUSHES: case NUMPENS: case NUMCOLORS: return -1;
    case PDEVICESIZE: return 64;
    case CURVECAPS: return CC_CIRCLES | CC_PIE | CC_CHORD | CC_ELLIPSES | CC_WIDE | CC_STYLED | CC_WIDESTYLED | CC_INTERIORS | CC_ROUNDRECT;
    case LINECAPS: return LC_POLYLINE | LC_MARKER | LC_POLYMARKER | LC_WIDE | LC_STYLED | LC_WIDESTYLED | LC_INTERIORS;
    case POLYGONALCAPS: return PC_POLYGON | PC_RECTANGLE | PC_WINDPOLYGON | PC_SCANLINE | PC_WIDE | PC_STYLED | PC_WIDESTYLED | PC_INTERIORS;
    case TEXTCAPS:
        return TC_OP_CHARACTER | TC_OP_STROKE | TC_CP_STROKE | TC_CR_ANY | TC_CR_90 | TC_SF_X_YINDEP | TC_SA_CONTIN | TC_EA_DOUBLE | TC_IA_ABLE |
               TC_UA_ABLE | TC_SO_ABLE | TC_RA_ABLE | TC_VA_ABLE;
    case CLIPCAPS: return CP_RECTANGLE;
    case RASTERCAPS:                          // no RC_BANDING: NEXTBAND works, but the page is one band
        return RC_BITBLT | RC_BITMAP64 | RC_GDI20_OUTPUT | RC_GDI20_STATE | RC_DI_BITMAP | RC_DIBTODEV | RC_BIGFONT | RC_STRETCHBLT | RC_STRETCHDIB | RC_OP_DX_OUTPUT;
    case ASPECTX: case ASPECTY: return dc.dpiX;
    case ASPECTXY: return int(std::lround(dc.dpiX * std::sqrt(2.0)));
    case LOGPIXELSX: return dc.dpiX;
    case LOGPIXELSY: return dc.dpiY;
    default: return 0;
    }
}

// ---- job control ---------------------------------------------------------------------------------
namespace {

PrintJob* jobOf(Dc* dc) { return dc && dc->kind == DcKind::Printer ? dc->job.get() : nullptr; }

// Lets the program's abort procedure run its cancel dialog. False: the job is to be abandoned.
bool askAbortProc(u16 hdc, u16 code) {
    PrintJob* j = jobOf(dcPtr(hdc));
    if (!j || j->state != PrintJob::State::Doc) return false;
    if (!j->abortProc || j->inAbortProc) return true;
    std::shared_ptr<PrintJob> keep = dcPtr(hdc)->job;
    j->inAbortProc = true;
    api::CallOpts co;
    if (Task* t = sched::cur()) co.ax = t->hInst;
    bool go = u16(api::callFar(keep->abortProc, api::Args().w(hdc).w(code), co)) != 0;
    keep->inAbortProc = false;
    Dc* dc = dcPtr(hdc);
    return go && dc && dc->job == keep && keep->state == PrintJob::State::Doc;
}
s16 abortJob(u16 hdc) {
    PrintJob* j = jobOf(dcPtr(hdc));
    if (!j || j->state == PrintJob::State::Idle) return kSpError;
    j->discard();
    j->state = PrintJob::State::Aborted;
    return 1;
}

s16 beginDoc(u16 hdc, const std::string& name, const std::string& output) {
    PrintJob* j = jobOf(dcPtr(hdc));
    if (!j || j->state == PrintJob::State::Doc) return kSpError;
    j->outputPath.clear();
    if (!output.empty() && text::icmp(output, kPrinterPort) != 0 && text::icmp(output, "FILE:") != 0 && !(output.size() == 5 && output[4] == ':')) {
        std::optional<std::string> host = vfs::toHost(output);
        if (!host) return kSpError;
        j->outputPath = *host;
    }
    if (!j->start(name)) return kSpError;
    printSetup().confirmed = false;           // the confirmation covers the documents of this DC only
    static s16 jobId = 0;
    jobId = s16(jobId % 9999 + 1);
    return jobId;
}
s16 endPage(u16 hdc) {
    PrintJob* j = jobOf(dcPtr(hdc));
    if (!j || j->state != PrintJob::State::Doc) return kSpError;
    if (!askAbortProc(hdc, 0)) { abortJob(hdc); return kSpAppAbort; }
    if (j->bandDone && !j->inPage) { j->bandDone = false; return 1; }   // NEWFRAME after the last band
    j->finishPage();
    j->bandGiven = j->bandDone = false;
    return 1;
}
s16 endDoc(u16 hdc) {
    PrintJob* j = jobOf(dcPtr(hdc));
    if (!j) return kSpError;
    if (j->state == PrintJob::State::Aborted) { j->state = PrintJob::State::Idle; return kSpError; }
    if (j->state != PrintJob::State::Doc) return kSpError;
    if (!askAbortProc(hdc, 0)) { abortJob(hdc); return kSpAppAbort; }
    std::shared_ptr<PrintJob> keep = dcPtr(hdc)->job;
    return keep->finish() ? 1 : kSpError;
}
s16 nextBand(u16 hdc, FarPtr rect) {
    PrintJob* j = jobOf(dcPtr(hdc));
    if (!j || j->state != PrintJob::State::Doc || !mem::valid(rect, 8, true)) return kSpError;
    if (!askAbortProc(hdc, 0)) { abortJob(hdc); return kSpAppAbort; }
    if (!j->bandGiven) {
        j->bandGiven = true;
        j->bandDone = false;
        if (!j->inPage) j->beginPage();
        mem::wrRect(rect, {0, 0, j->w, j->h});
    } else {
        j->finishPage();
        j->bandGiven = false;
        j->bandDone = true;
        mem::wrRect(rect, {});
    }
    return 1;
}

bool escSupported(int f) {
    switch (f) {
    case NEWFRAME: case ABORTDOC: case NEXTBAND: case FLUSHOUTPUT: case QUERYESCSUPPORT: case SETABORTPROC: case STARTDOC: case ENDDOC:
    case GETPHYSPAGESIZE: case GETPRINTINGOFFSET: case GETSCALINGFACTOR: case MFCOMMENT: case SETCOPYCOUNT: case GETTECHNOLOGY: case BANDINFO:
    case GETSETPRINTORIENT: case GETEXTENTTABLE: return true;
    default: return false;
    }
}

s16 Escape(u16 hdc, s16 func, s16 cb, FarPtr in, FarPtr out) {
    Dc* dc = dcPtr(hdc);
    if (!dc) return 0;
    if (isMeta(*dc)) {
        u32 n = in && cb > 0 && mem::valid(in, u32(cb)) ? u32(cb) : 0;
        std::vector<u16> p{u16(func), u16(n)};
        for (u32 i = 0; i < n; i += 2) p.push_back(u16(mem::rd8(in + int(i)) | (i + 1 < n ? mem::rd8(in + int(i + 1)) << 8 : 0)));
        metaRecord(*dc, META_ESCAPE, p);
        return 1;
    }
    PrintJob* j = dc->job.get();
    if (!j) return 0;                         // the display driver has no escapes
    auto point = [&](int x, int y) -> s16 {
        if (!mem::valid(out, 4, true)) return 0;
        mem::wr16(out, u16(x));
        mem::wr16(out + 2, u16(y));
        return 1;
    };
    switch (func) {
    case QUERYESCSUPPORT: return mem::valid(in, 2) && escSupported(mem::rd16(in));
    case GETPHYSPAGESIZE: return point(j->paperW, j->paperH);
    case GETPRINTINGOFFSET: return point(PrintJob::kMargin, PrintJob::kMargin);
    case GETSCALINGFACTOR: return point(0, 0);
    case GETTECHNOLOGY:
        if (!mem::valid(out, 12, true)) return 0;
        mem::putStr(out, "MacWin3 PDF", 12);
        return 1;
    case MFCOMMENT: case FLUSHOUTPUT: return 1;
    case STARTDOC: {
        std::string name, port;
        if (in && mem::valid(in)) {
            name = mem::str(in, 260);
            if (cb > 0 && size_t(cb) < name.size()) name.resize(size_t(cb));
        }
        if (out && mem::valid(out, 10) && mem::rd16(out) == 10) {     // 3.1: DOCINFO as output argument
            FarPtr o = mem::rdFar(out + 6);
            if (o && mem::valid(o)) port = mem::str(o, 260);
        }
        return beginDoc(hdc, name, port);
    }
    case SETABORTPROC: j->abortProc = in; return 1;
    case NEWFRAME: return endPage(hdc);
    case NEXTBAND: return nextBand(hdc, out);
    case ENDDOC: return endDoc(hdc);
    case ABORTDOC: return abortJob(hdc);
    case BANDINFO:
        if (out) {
            if (!mem::valid(out, 12, true)) return 0;
            mem::wr16(out, 1);
            mem::wr16(out + 2, 1);
            mem::wrRect(out + 4, {0, 0, j->w, j->h});
        }
        return 1;
    case SETCOPYCOUNT: {
        if (!mem::valid(in, 2)) return 0;
        j->setup.copies = std::clamp<int>(mem::rds16(in), 1, 999);
        if (out && mem::valid(out, 2, true)) mem::wr16(out, u16(j->setup.copies));
        return 1;
    }
    case GETSETPRINTORIENT: {
        s16 old = j->setup.landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
        if (in) {
            if (!mem::valid(in, 4) || j->state == PrintJob::State::Doc) return -1;
            u16 want = mem::rd16(in);
            if (want != DMORIENT_PORTRAIT && want != DMORIENT_LANDSCAPE) return -1;
            printSetup().landscape = j->setup.landscape = want == DMORIENT_LANDSCAPE;
            j->setGeometry();
            j->applyTo(*dc);
        }
        return old;
    }
    case GETEXTENTTABLE: {
        if (!mem::valid(in, 2)) return 0;
        int first = mem::rd8(in), last = mem::rd8(in + 1);
        if (last < first || !mem::valid(out, u32(last - first + 1) * 2, true)) return 0;
        RealFontPtr rf = realize(*dc);
        for (int c = first; c <= last; c++) mem::wr16(out + (c - first) * 2, u16(std::abs(unscaleX(*dc, rf->adv[c]))));
        return 1;
    }
    default: return 0;
    }
}

s16 StartDoc(u16 hdc, FarPtr info) {
    if (!mem::valid(info, 6)) return kSpError;
    FarPtr n = mem::rdFar(info + 2), o;
    if (mem::rd16(info) >= 10 && mem::valid(info, 10)) o = mem::rdFar(info + 6);
    return beginDoc(hdc, n && mem::valid(n) ? mem::str(n, 260) : "", o && mem::valid(o) ? mem::str(o, 260) : "");
}
s16 EndDoc(u16 hdc) { return endDoc(hdc); }
s16 StartPage(u16 hdc) {
    PrintJob* j = jobOf(dcPtr(hdc));
    if (!j || j->state != PrintJob::State::Doc) return kSpError;
    if (!j->inPage) j->beginPage();
    j->bandGiven = j->bandDone = false;
    return 1;
}
s16 EndPage(u16 hdc) { return endPage(hdc); }
s16 AbortDoc(u16 hdc) { return abortJob(hdc); }
s16 SetAbortProc(u16 hdc, FarPtr proc) {
    PrintJob* j = jobOf(dcPtr(hdc));
    if (!j) return kSpError;
    j->abortProc = proc;
    return 1;
}
u16 QueryAbort(u16 hdc, s16 code) { return jobOf(dcPtr(hdc)) ? askAbortProc(hdc, u16(code)) : u16(1); }

u16 ResetDC(u16 hdc, FarPtr dm) {
    Dc* dc = dcPtr(hdc);
    PrintJob* j = dc ? dc->job.get() : nullptr;
    if (!j || j->inPage || !readDevMode(dm, j->setup)) return 0;
    j->setGeometry();
    j->applyTo(*dc);
    dc->s.clip.reset();
    return hdc;                               // later pages of an open document get the new size
}

// ---- the spooler interface used by old printer drivers -------------------------------------------
u16 OpenJob(FarPtr, FarPtr, u16) { return u16(kSpError); }          // drivers cannot be loaded, nothing to spool
s16 WriteSpool(u16, FarPtr, s16) { return kSpError; }
s16 WriteDialog(u16, FarPtr, s16) { return kSpError; }
s16 JobCall(u16) { return kSpError; }
s16 DeleteJob(u16, s16) { return kSpError; }
u16 SpoolFile(FarPtr, FarPtr, FarPtr, FarPtr) { return u16(kSpError); }
// What Print Manager asks for. Documents go to macOS at once, so there is a printer but never a waiting job.
u32 GetSpoolJob(s16 what, u32 arg) {
    enum : s16 { kPrinterList = 20, kRegister = 21, kConnectedPorts = 25, kListedPorts = 29 };
    switch (what) {
    case kPrinterList: {                      // the first word holds the size; pairs of port and printer, then an empty string
        const FarPtr out(arg);
        const u16 size = mem::valid(out, 2, true) ? mem::rd16(out) : 0;
        std::string list = std::string(kPrinterPort) + '\0' + kPrinterName + '\0' + '\0';
        if (size < 2 || !mem::valid(out, size, true)) return 0;
        if (list.size() > size) list.assign(2, '\0');
        std::memcpy(mem::ptr(out, u32(list.size())), list.data(), list.size());
        return u32(list.size());
    }
    case kRegister: case kConnectedPorts: case kListedPorts: return 1;
    default: return 0;
    }
}

// SetEnvironment/GetEnvironment keep driver settings per port, as an opaque block.
std::unordered_map<std::string, std::vector<u8>> g_env;
std::string envKey(FarPtr port) {
    if (!port.sel()) return "#" + std::to_string(port.off());
    return mem::valid(port) ? text::upperStr(mem::str(port, 80)) : std::string();
}
s16 SetEnvironment(FarPtr port, FarPtr data, u16 n) {
    std::string k = envKey(port);
    if (k.empty()) return 0;
    if (!data || !n) { g_env.erase(k); return n ? s16(0) : s16(-1); }
    if (!mem::valid(data, n)) return 0;
    const u8* p = mem::ptr(data, n);
    g_env[k].assign(p, p + n);
    if (n == 68) decodeDevMode(p, n, printSetup());
    return s16(n);
}
s16 GetEnvironment(FarPtr port, FarPtr out, u16 max) {
    auto it = g_env.find(envKey(port));
    std::vector<u8> d = it != g_env.end() ? it->second : std::vector<u8>();
    if (d.empty()) { d.resize(68); encodeDevMode(printSetup(), d.data()); }
    if (!out) return s16(d.size());
    u16 n = u16(std::min<size_t>(max, d.size()));
    if (!n || !mem::valid(out, n, true)) return 0;
    std::memcpy(mem::ptr(out, n), d.data(), n);
    return s16(n);
}

// ---- driver exports ------------------------------------------------------------------------------
bool promptSetup(PrintSetup& s) {
    PrintDialogReq r;
    r.setupOnly = true;
    r.landscape = s.landscape;
    r.paperWpt = s.paperWpt;
    r.paperHpt = s.paperHpt;
    r.copies = s.copies;
    if (!platform().printDialog(r)) return true;            // no dialog available: keep the settings
    if (!r.ok) return false;
    s.landscape = r.landscape;
    s.paperWpt = r.paperWpt;
    s.paperHpt = r.paperHpt;
    return true;
}
s16 ExtDeviceMode(u16, u16, FarPtr out, FarPtr, FarPtr, FarPtr in, FarPtr, u16 mode) {
    if (!mode) return 68;
    PrintSetup s = printSetup();
    if (mode & DM_IN_BUFFER) readDevMode(in, s);
    if ((mode & DM_IN_PROMPT) && !promptSetup(s)) return IDCANCEL;
    if (mode & DM_OUT_BUFFER) {
        if (!mem::valid(out, 68, true)) return -1;
        u8 b[68];
        encodeDevMode(s, b);
        std::memcpy(mem::ptr(out, 68), b, 68);
    }
    if (mode & DM_UPDATE) { bool confirmed = printSetup().confirmed; printSetup() = s; printSetup().confirmed = confirmed; }
    return IDOK;
}
u16 DeviceMode(u16, u16, FarPtr, FarPtr) { return promptSetup(printSetup()); }

u32 DeviceCapabilities(FarPtr, FarPtr, u16 index, FarPtr out, FarPtr dm) {
    constexpr u32 kFail = 0xFFFFFFFF;
    PrintSetup s = printSetup();
    readDevMode(dm, s);
    constexpr u32 papers = u32(std::size(kPapers));
    auto fits = [&](u32 n) { return out && mem::valid(out, n, true); };
    switch (index) {
    case DC_FIELDS: { u8 b[68]; encodeDevMode(s, b); return u32(b[40] | b[41] << 8); }
    case DC_PAPERS:
        if (out) { if (!fits(papers * 2)) return kFail; for (u32 i = 0; i < papers; i++) mem::wr16(out + int(i * 2), kPapers[i].id); }
        return papers;
    case DC_PAPERSIZE:
        if (out) {
            if (!fits(papers * 4)) return kFail;
            for (u32 i = 0; i < papers; i++) {
                mem::wr16(out + int(i * 4), u16(std::lround(kPapers[i].w * 254 / 72)));
                mem::wr16(out + int(i * 4 + 2), u16(std::lround(kPapers[i].h * 254 / 72)));
            }
        }
        return papers;
    case DC_PAPERNAMES:
        if (out) {
            if (!fits(papers * 64)) return kFail;
            for (u32 i = 0; i < papers; i++) { std::memset(mem::ptr(out + int(i * 64), 64), 0, 64); mem::putStr(out + int(i * 64), kPapers[i].name, 64); }
        }
        return papers;
    case DC_MINEXTENT: return make32(700, 1000);
    case DC_MAXEXTENT: return make32(2970, 4320);
    case DC_BINS: if (out) { if (!fits(2)) return kFail; mem::wr16(out, DMBIN_AUTO); } return 1;
    case DC_BINNAMES: if (out) { if (!fits(24)) return kFail; std::memset(mem::ptr(out, 24), 0, 24); mem::putStr(out, "Automatic", 24); } return 1;
    case DC_DUPLEX: return 0;
    case DC_SIZE: return 68;
    case DC_EXTRA: return 0;
    case DC_VERSION: return DM_SPECVERSION;
    case DC_DRIVER: return 0x0100;
    case DC_ENUMRESOLUTIONS:
        if (out) { if (!fits(8)) return kFail; mem::wr32(out, PrintJob::kDpi); mem::wr32(out + 4, PrintJob::kDpi); }
        return 1;
    case DC_FILEDEPENDENCIES: if (fits(64)) std::memset(mem::ptr(out, 64), 0, 64); return 0;
    case DC_TRUETYPE: return 2;               // DCTT_DOWNLOAD
    case DC_ORIENTATION: return 90;
    case DC_COPIES: return 999;
    default: return kFail;
    }
}

}  // namespace

// Makes the printer known to programs that read WIN.INI. The user's own entries win.
void installPrinter() {
    static bool done = false;
    if (done) return;
    std::optional<std::string> dir = vfs::toHost(vfs::windowsDir());
    std::error_code ec;
    if (!dir || !std::filesystem::is_directory(*dir, ec)) return;           // file system not ready yet
    done = true;
    const std::string dev = std::string(kPrinterName) + "," + kPrinterDriver + "," + kPrinterPort;
    const std::string drv = std::string(kPrinterDriver) + "," + kPrinterPort;
    if (kernel::profileString("devices", kPrinterName, "") != drv) kernel::writeProfileString("devices", kPrinterName, drv.c_str());
    if (kernel::profileString("PrinterPorts", kPrinterName, "").empty()) kernel::writeProfileString("PrinterPorts", kPrinterName, (drv + ",15,45").c_str());
    if (kernel::profileString("ports", kPrinterPort, "?") == "?") kernel::writeProfileString("ports", kPrinterPort, "");
    // Real printer drivers cannot run here, so any other default device would be unusable.
    if (kernel::profileString("windows", "device", "") != dev) kernel::writeProfileString("windows", "device", dev.c_str());
}

void registerPrintApi(api::ModuleDef& m) {
    m.fn(38, "ESCAPE", &Escape);
    m.fn(132, "SETENVIRONMENT", &SetEnvironment);
    m.fn(133, "GETENVIRONMENT", &GetEnvironment);
    m.fn(155, "QUERYABORT", &QueryAbort);
    m.fn(240, "OPENJOB", &OpenJob);
    m.fn(241, "WRITESPOOL", &WriteSpool);
    m.fn(242, "WRITEDIALOG", &WriteDialog);
    m.fn(243, "CLOSEJOB", &JobCall);
    m.fn(244, "DELETEJOB", &DeleteJob);
    m.fn(245, "GETSPOOLJOB", &GetSpoolJob);
    m.fn(246, "STARTSPOOLPAGE", &JobCall);
    m.fn(247, "ENDSPOOLPAGE", &JobCall);
    m.fn(253, "DELETESPOOLPAGE", &JobCall);
    m.fn(254, "SPOOLFILE", &SpoolFile);
    m.fn(376, "RESETDC", &ResetDC);
    m.fn(377, "STARTDOC", &StartDoc);
    m.fn(378, "ENDDOC", &EndDoc);
    m.fn(379, "STARTPAGE", &StartPage);
    m.fn(380, "ENDPAGE", &EndPage);
    m.fn(381, "SETABORTPROC", &SetAbortProc);
    m.fn(382, "ABORTDOC", &AbortDoc);

    api::ModuleDef& d = api::module(kPrinterDriver);
    d.fn(13, "DEVICEMODE", &DeviceMode);
    d.fn(90, "EXTDEVICEMODE", &ExtDeviceMode);
    d.fn(91, "DEVICECAPABILITIES", &DeviceCapabilities);
}

}  // namespace gdi
