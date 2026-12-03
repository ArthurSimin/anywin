/* GDI+ flat API probe (tests/gdiplus.sh).  Covers the image functions of runtime/gdiplus.c:
 * startup rules, bitmaps made from memory in every pixel format, Get/SetPixel, LockBits and its
 * conversions, clone / area / rotate-flip, palettes, HBITMAP / HICON / GDI DIB conversions,
 * Graphics on a memory DC and on a bitmap (DrawImage: nearest, bilinear, SourceOver vs SourceCopy,
 * source rectangles, clipping, page units, image dpi), error statuses, and decoding of files and
 * streams in every format (fixtures made by the script: fx_*.png/bmp/jpg/gif/ico).  Checks whose
 * names start with "load." depend on the image decoders; "nofx" as the first argument skips them
 * (no ImageMagick).  One "ok" / "FAIL" line per check, a summary line at the end.
 * The GDI+ prototypes are declared here: the MinGW gdiplus headers are C++ only. */
#include <windows.h>
#include <objidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int Status;
typedef void GpImage;
typedef void GpGraphics;
typedef unsigned int ARGB;
typedef struct { float X, Y, Width, Height; } RectF;
typedef struct { int X, Y, Width, Height; } RectI;
typedef struct { UINT Width, Height; INT Stride; INT PixelFormat; void *Scan0; UINT_PTR Reserved; } BmpData;
typedef struct { UINT Flags, Count; ARGB Entries[256]; } Pal256;
typedef struct { UINT id; ULONG length; WORD type; void *value; } PropItem;
typedef struct { UINT GdiplusVersion; void *DebugEventCallback; BOOL SuppressBackgroundThread; BOOL SuppressExternalCodecs; } StartupInput;
typedef struct { void *NotificationHook; void *NotificationUnhook; } StartupOutput;

#define PF_1BPP 0x00030101
#define PF_4BPP 0x00030402
#define PF_8BPP 0x00030803
#define PF_GRAY16 0x00101004
#define PF_555 0x00021005
#define PF_565 0x00021006
#define PF_1555 0x00061007
#define PF_24 0x00021808
#define PF_32RGB 0x00022009
#define PF_32ARGB 0x0026200A
#define PF_32PARGB 0x000E200B
#define PF_48 0x0010300C
#define PF_64ARGB 0x0034400D
#define PF_64PARGB 0x001C400E

enum { Ok = 0, GenericError, InvalidParameter, OutOfMemory, ObjectBusy, InsufficientBuffer, NotImplemented,
       Win32Error, WrongState, Aborted, FileNotFound, ValueOverflow, AccessDenied, UnknownImageFormat,
       UnsupportedGdiplusVersion = 17, GdiplusNotInitialized = 18, PropertyNotFound = 19 };

Status GdiplusStartup(ULONG_PTR *, const StartupInput *, StartupOutput *);
void GdiplusShutdown(ULONG_PTR);
void *GdipAlloc(size_t);
void GdipFree(void *);
Status GdipCreateBitmapFromScan0(int, int, int, int, void *, GpImage **);
Status GdipCreateBitmapFromStream(IStream *, GpImage **);
Status GdipCreateBitmapFromStreamICM(IStream *, GpImage **);
Status GdipLoadImageFromStream(IStream *, GpImage **);
Status GdipCreateBitmapFromFile(const WCHAR *, GpImage **);
Status GdipCreateBitmapFromFileICM(const WCHAR *, GpImage **);
Status GdipLoadImageFromFile(const WCHAR *, GpImage **);
Status GdipCreateBitmapFromHBITMAP(HBITMAP, HPALETTE, GpImage **);
Status GdipCreateBitmapFromHICON(HICON, GpImage **);
Status GdipCreateBitmapFromGdiDib(const BITMAPINFO *, void *, GpImage **);
Status GdipCreateBitmapFromResource(HINSTANCE, const WCHAR *, GpImage **);
Status GdipCreateBitmapFromGraphics(int, int, GpGraphics *, GpImage **);
Status GdipCreateHBITMAPFromBitmap(GpImage *, HBITMAP *, ARGB);
Status GdipCreateHICONFromBitmap(GpImage *, HICON *);
Status GdipDisposeImage(GpImage *);
Status GdipCloneImage(GpImage *, GpImage **);
Status GdipCloneBitmapArea(float, float, float, float, int, GpImage *, GpImage **);
Status GdipCloneBitmapAreaI(int, int, int, int, int, GpImage *, GpImage **);
Status GdipImageRotateFlip(GpImage *, int);
Status GdipGetImageType(GpImage *, int *);
Status GdipGetImageWidth(GpImage *, UINT *);
Status GdipGetImageHeight(GpImage *, UINT *);
Status GdipGetImageDimension(GpImage *, float *, float *);
Status GdipGetImageBounds(GpImage *, RectF *, int *);
Status GdipGetImagePixelFormat(GpImage *, int *);
Status GdipGetImageRawFormat(GpImage *, GUID *);
Status GdipGetImageFlags(GpImage *, UINT *);
Status GdipGetImageHorizontalResolution(GpImage *, float *);
Status GdipGetImageVerticalResolution(GpImage *, float *);
Status GdipBitmapSetResolution(GpImage *, float, float);
Status GdipGetImagePaletteSize(GpImage *, int *);
Status GdipGetImagePalette(GpImage *, void *, int);
Status GdipSetImagePalette(GpImage *, const void *);
Status GdipImageGetFrameDimensionsCount(GpImage *, UINT *);
Status GdipImageGetFrameDimensionsList(GpImage *, GUID *, UINT);
Status GdipImageGetFrameCount(GpImage *, const GUID *, UINT *);
Status GdipImageSelectActiveFrame(GpImage *, const GUID *, UINT);
Status GdipGetPropertyCount(GpImage *, UINT *);
Status GdipGetPropertyIdList(GpImage *, UINT, UINT *);
Status GdipGetPropertyItemSize(GpImage *, UINT, UINT *);
Status GdipGetPropertySize(GpImage *, UINT *, UINT *);
Status GdipGetAllPropertyItems(GpImage *, UINT, UINT, PropItem *);
Status GdipGetPropertyItem(GpImage *, UINT, UINT, PropItem *);
Status GdipBitmapGetPixel(GpImage *, int, int, ARGB *);
Status GdipBitmapSetPixel(GpImage *, int, int, ARGB);
Status GdipBitmapLockBits(GpImage *, const RectI *, UINT, int, BmpData *);
Status GdipBitmapUnlockBits(GpImage *, BmpData *);
Status GdipCreateFromHDC(HDC, GpGraphics **);
Status GdipCreateFromHDC2(HDC, HANDLE, GpGraphics **);
Status GdipGetImageGraphicsContext(GpImage *, GpGraphics **);
Status GdipDeleteGraphics(GpGraphics *);
Status GdipGetDC(GpGraphics *, HDC *);
Status GdipReleaseDC(GpGraphics *, HDC);
Status GdipGraphicsClear(GpGraphics *, ARGB);
Status GdipSetInterpolationMode(GpGraphics *, int);
Status GdipGetInterpolationMode(GpGraphics *, int *);
Status GdipSetSmoothingMode(GpGraphics *, int);
Status GdipGetSmoothingMode(GpGraphics *, int *);
Status GdipSetCompositingMode(GpGraphics *, int);
Status GdipGetCompositingMode(GpGraphics *, int *);
Status GdipSetCompositingQuality(GpGraphics *, int);
Status GdipGetCompositingQuality(GpGraphics *, int *);
Status GdipSetPixelOffsetMode(GpGraphics *, int);
Status GdipGetPixelOffsetMode(GpGraphics *, int *);
Status GdipSetPageUnit(GpGraphics *, int);
Status GdipGetPageUnit(GpGraphics *, int *);
Status GdipDrawImage(GpGraphics *, GpImage *, float, float);
Status GdipDrawImageI(GpGraphics *, GpImage *, int, int);
Status GdipDrawImageRect(GpGraphics *, GpImage *, float, float, float, float);
Status GdipDrawImageRectI(GpGraphics *, GpImage *, int, int, int, int);
Status GdipDrawImageRectRectI(GpGraphics *, GpImage *, int, int, int, int, int, int, int, int, int, const void *, void *, void *);
Status GdipDrawImagePointRectI(GpGraphics *, GpImage *, int, int, int, int, int, int, int);
Status GdipDrawImagePointsI(GpGraphics *, GpImage *, const int *, int);

static int checks, fails;

static void ck(const char *name, int cond)
{
    checks++;
    if (cond)
        printf("ok %s\n", name);
    else {
        fails++;
        printf("FAIL %s\n", name);
    }
}

static void ck_st(const char *name, int got, int want)
{
    checks++;
    if (got == want)
        printf("ok %s\n", name);
    else {
        fails++;
        printf("FAIL %s: status %d, want %d\n", name, got, want);
    }
}

static void ck_u(const char *name, unsigned got, unsigned want)
{
    checks++;
    if (got == want)
        printf("ok %s\n", name);
    else {
        fails++;
        printf("FAIL %s: %08x, want %08x\n", name, got, want);
    }
}

/* |a - b| <= tol per channel */
static void ck_near(const char *name, ARGB got, ARGB want, int tol)
{
    int ok = 1;
    for (int s = 0; s < 32; s += 8) {
        int d = (int)((got >> s) & 255) - (int)((want >> s) & 255);
        if (d < -tol || d > tol)
            ok = 0;
    }
    checks++;
    if (ok)
        printf("ok %s\n", name);
    else {
        fails++;
        printf("FAIL %s: %08x, want about %08x\n", name, got, want);
    }
}

static GpImage *mk(int w, int h, int fmt)
{
    GpImage *b = NULL;
    if (GdipCreateBitmapFromScan0(w, h, 0, fmt, NULL, &b) != Ok)
        return NULL;
    return b;
}

static ARGB px(GpImage *b, int x, int y)
{
    ARGB c = 0xDEADBEEF;
    GdipBitmapGetPixel(b, x, y, &c);
    return c;
}

/* ---- startup rules ---------------------------------------------------------------------- */
static ULONG_PTR token;

static void test_before_startup(void)
{
    GpImage *b = NULL;
    ck_st("init.scan0 before startup", GdipCreateBitmapFromScan0(2, 2, 0, PF_32ARGB, NULL, &b), GdiplusNotInitialized);
    ck_st("init.dispose before startup", GdipDisposeImage((GpImage *)0x1234), GdiplusNotInitialized);
    GpGraphics *g;
    ck_st("init.fromhdc before startup", GdipCreateFromHDC((HDC)0, &g), GdiplusNotInitialized);
    void *m = GdipAlloc(64);
    ck("init.GdipAlloc works before startup", m != NULL);
    if (m)
        memset(m, 0xAB, 64);
    GdipFree(m);

    StartupInput in = {1, NULL, FALSE, FALSE};
    ULONG_PTR t = 0;
    ck_st("init.startup NULL token", GdiplusStartup(NULL, &in, NULL), InvalidParameter);
    ck_st("init.startup NULL input", GdiplusStartup(&t, NULL, NULL), InvalidParameter);
    StartupInput bad = {0, NULL, FALSE, FALSE};
    ck_st("init.startup version 0", GdiplusStartup(&t, &bad, NULL), UnsupportedGdiplusVersion);
    bad.GdiplusVersion = 4;
    ck_st("init.startup version 4", GdiplusStartup(&t, &bad, NULL), UnsupportedGdiplusVersion);
    StartupInput sup = {1, NULL, TRUE, FALSE};
    ck_st("init.startup suppress thread needs output", GdiplusStartup(&t, &sup, NULL), InvalidParameter);

    /* suppressed background thread: the application calls the hook the library hands out */
    StartupOutput out = {0, 0};
    ck_st("init.startup suppress thread", GdiplusStartup(&t, &sup, &out), Ok);
    ck("init.hook and unhook given", out.NotificationHook && out.NotificationUnhook);
    ULONG_PTR ht = 0;
    typedef Status (WINAPI *hook_fn)(ULONG_PTR *);
    typedef void (WINAPI *unhook_fn)(ULONG_PTR);
    if (out.NotificationHook) {
        ck_st("init.hook call", ((hook_fn)out.NotificationHook)(&ht), Ok);
        b = mk(2, 2, PF_32ARGB);
        ck("init.bitmap after hook", b != NULL);
        if (b)
            GdipDisposeImage(b);
        ((unhook_fn)out.NotificationUnhook)(ht);
    }
    GdiplusShutdown(t);
    ck_st("init.scan0 after unhook and shutdown", GdipCreateBitmapFromScan0(2, 2, 0, PF_32ARGB, NULL, &b), GdiplusNotInitialized);

    in.GdiplusVersion = 2;
    ck_st("init.startup version 2", GdiplusStartup(&token, &in, NULL), Ok);
    ck("init.token nonzero", token != 0);
    ULONG_PTR t2 = 0;
    in.GdiplusVersion = 1;
    ck_st("init.second startup", GdiplusStartup(&t2, &in, NULL), Ok);
    ck("init.tokens differ", t2 != token);
    GdiplusShutdown(t2);
    b = mk(2, 2, PF_32ARGB);
    ck("init.still initialized after one shutdown", b != NULL);
    if (b)
        GdipDisposeImage(b);
}

/* ---- bitmaps from memory ---------------------------------------------------------------------- */
static void test_scan0_args(void)
{
    GpImage *b = NULL;
    unsigned char buf[256];
    memset(buf, 0, sizeof buf);
    ck_st("scan0.NULL out", GdipCreateBitmapFromScan0(2, 2, 0, PF_32ARGB, NULL, NULL), InvalidParameter);
    ck_st("scan0.width 0", GdipCreateBitmapFromScan0(0, 2, 0, PF_32ARGB, NULL, &b), InvalidParameter);
    ck_st("scan0.height -1", GdipCreateBitmapFromScan0(2, -1, 0, PF_32ARGB, NULL, &b), InvalidParameter);
    ck_st("scan0.stride 0 with buffer", GdipCreateBitmapFromScan0(2, 2, 0, PF_32ARGB, buf, &b), InvalidParameter);
    ck_st("scan0.stride not a multiple of 4", GdipCreateBitmapFromScan0(2, 2, 10, PF_32ARGB, buf, &b), InvalidParameter);
    ck_st("scan0.stride smaller than a row", GdipCreateBitmapFromScan0(4, 2, 8, PF_32ARGB, buf, &b), InvalidParameter);
    ck_st("scan0.unknown format", GdipCreateBitmapFromScan0(2, 2, 0, 0x12345, NULL, &b), InvalidParameter);
    ck_st("scan0.16bppGrayScale", GdipCreateBitmapFromScan0(2, 2, 0, PF_GRAY16, NULL, &b), NotImplemented);
    ck_st("scan0.huge", GdipCreateBitmapFromScan0(60000, 60000, 0, PF_32ARGB, NULL, &b), OutOfMemory);
    ck_st("scan0.stride ignored without buffer", GdipCreateBitmapFromScan0(3, 3, 7, PF_24, NULL, &b), Ok);
    if (b) {
        UINT w = 0, h = 0;
        GdipGetImageWidth(b, &w);
        GdipGetImageHeight(b, &h);
        ck("scan0.size", w == 3 && h == 3);
        GdipDisposeImage(b);
    }
    ck_st("dispose NULL", GdipDisposeImage(NULL), InvalidParameter);
    b = mk(1, 1, PF_32ARGB);
    ck_st("dispose", GdipDisposeImage(b), Ok);
    ck_st("dispose twice", GdipDisposeImage(b), ObjectBusy);
    ARGB c;
    ck_st("use after dispose", GdipBitmapGetPixel(b, 0, 0, &c), InvalidParameter);
}

static void test_formats(void)
{
    static const struct { int fmt; const char *name; } fmts[] = {
        {PF_1BPP, "1bpp"}, {PF_4BPP, "4bpp"}, {PF_8BPP, "8bpp"}, {PF_555, "555"}, {PF_565, "565"},
        {PF_1555, "1555"}, {PF_24, "24bpp"}, {PF_32RGB, "32rgb"}, {PF_32ARGB, "32argb"}, {PF_32PARGB, "32pargb"},
        {PF_48, "48bpp"}, {PF_64ARGB, "64argb"}, {PF_64PARGB, "64pargb"}};
    char n[96];
    for (unsigned i = 0; i < sizeof fmts / sizeof *fmts; i++) {
        GpImage *b = mk(5, 3, fmts[i].fmt);
        snprintf(n, sizeof n, "format.%s create", fmts[i].name);
        ck(n, b != NULL);
        if (!b)
            continue;
        int f = 0, t = 0;
        UINT w, h;
        float fw, fh, xr, yr;
        RectF r;
        int unit = -1;
        GdipGetImagePixelFormat(b, &f);
        snprintf(n, sizeof n, "format.%s pixel format", fmts[i].name);
        ck_u(n, (unsigned)f, (unsigned)fmts[i].fmt);
        GdipGetImageType(b, &t);
        GdipGetImageWidth(b, &w);
        GdipGetImageHeight(b, &h);
        GdipGetImageDimension(b, &fw, &fh);
        GdipGetImageBounds(b, &r, &unit);
        GdipGetImageHorizontalResolution(b, &xr);
        GdipGetImageVerticalResolution(b, &yr);
        snprintf(n, sizeof n, "format.%s geometry", fmts[i].name);
        ck(n, t == 1 && w == 5 && h == 3 && fw == 5 && fh == 3 && r.X == 0 && r.Y == 0 && r.Width == 5 &&
                  r.Height == 3 && unit == 2 && xr == 96 && yr == 96);
        GUID g;
        GdipGetImageRawFormat(b, &g);
        snprintf(n, sizeof n, "format.%s raw format is MemoryBMP", fmts[i].name);
        ck(n, g.Data1 == 0xB96B3CAAu && g.Data2 == 0x0728);
        GdipDisposeImage(b);
    }

    GpImage *b = mk(4, 4, PF_32ARGB);
    ck_u("pixel.new bitmap is zeroed", px(b, 1, 1), 0);
    GdipBitmapSetPixel(b, 1, 2, 0x80402010);
    ck_u("pixel.32argb round trip", px(b, 1, 2), 0x80402010);
    ARGB c;
    ck_st("pixel.get x out of range", GdipBitmapGetPixel(b, 4, 0, &c), InvalidParameter);
    ck_st("pixel.get y negative", GdipBitmapGetPixel(b, 0, -1, &c), InvalidParameter);
    ck_st("pixel.get NULL color", GdipBitmapGetPixel(b, 0, 0, NULL), InvalidParameter);
    ck_st("pixel.set out of range", GdipBitmapSetPixel(b, 0, 4, 0), InvalidParameter);
    GdipDisposeImage(b);

    b = mk(4, 4, PF_32PARGB);
    GdipBitmapSetPixel(b, 0, 0, 0xFF112233);
    ck_u("pixel.32pargb opaque", px(b, 0, 0), 0xFF112233);
    GdipBitmapSetPixel(b, 1, 0, 0x33646464);
    ck_u("pixel.32pargb a=51 round trip", px(b, 1, 0), 0x33646464);
    GdipBitmapSetPixel(b, 2, 0, 0x00FFFFFF);
    ck_u("pixel.32pargb alpha 0 loses color", px(b, 2, 0), 0);
    BmpData bd;
    RectI all = {0, 0, 4, 4};
    GdipBitmapLockBits(b, &all, 1, PF_32PARGB, &bd);
    ck_u("pixel.32pargb stored premultiplied", ((unsigned *)bd.Scan0)[1], 0x33141414);
    GdipBitmapUnlockBits(b, &bd);
    GdipDisposeImage(b);

    b = mk(4, 4, PF_32RGB);
    GdipBitmapSetPixel(b, 0, 0, 0x80112233);
    ck_u("pixel.32rgb alpha forced to 255", px(b, 0, 0), 0xFF112233);
    GdipDisposeImage(b);
    b = mk(4, 4, PF_24);
    GdipBitmapSetPixel(b, 0, 0, 0x80112233);
    ck_u("pixel.24bpp alpha forced to 255", px(b, 0, 0), 0xFF112233);
    ck_u("pixel.24bpp default black", px(b, 1, 1), 0xFF000000);
    GdipDisposeImage(b);

    b = mk(4, 4, PF_565);
    GdipBitmapSetPixel(b, 0, 0, 0xFFFF0000);
    ck_u("pixel.565 red", px(b, 0, 0), 0xFFFF0000);
    GdipBitmapSetPixel(b, 1, 0, 0xFF804020);
    ck_u("pixel.565 quantized", px(b, 1, 0), 0xFF844121);
    GdipDisposeImage(b);
    b = mk(4, 4, PF_555);
    GdipBitmapSetPixel(b, 0, 0, 0xFF804020);
    ck_u("pixel.555 quantized", px(b, 0, 0), 0xFF844221);
    GdipDisposeImage(b);
    b = mk(4, 4, PF_1555);
    GdipBitmapSetPixel(b, 0, 0, 0xFF00FF00);
    GdipBitmapSetPixel(b, 1, 0, 0x7F00FF00);
    ck_u("pixel.1555 opaque", px(b, 0, 0), 0xFF00FF00);
    ck_u("pixel.1555 alpha below 128 is transparent", px(b, 1, 0) >> 24, 0);
    GdipDisposeImage(b);
    b = mk(4, 4, PF_48);
    GdipBitmapSetPixel(b, 0, 0, 0xFF102030);
    ck_u("pixel.48bpp round trip", px(b, 0, 0), 0xFF102030);
    GdipDisposeImage(b);
    b = mk(4, 4, PF_64ARGB);
    GdipBitmapSetPixel(b, 0, 0, 0x80102030);
    ck_u("pixel.64argb round trip", px(b, 0, 0), 0x80102030);
    GdipDisposeImage(b);
    b = mk(4, 4, PF_64PARGB);
    GdipBitmapSetPixel(b, 0, 0, 0xFF102030);
    ck_u("pixel.64pargb opaque round trip", px(b, 0, 0), 0xFF102030);
    GdipBitmapSetPixel(b, 1, 0, 0x33646464);
    ck_u("pixel.64pargb a=51 round trip", px(b, 1, 0), 0x33646464);
    GdipDisposeImage(b);

    /* flags */
    UINT fl;
    b = mk(2, 2, PF_32ARGB);
    GdipGetImageFlags(b, &fl);
    ck_u("flags.32argb has alpha", fl & 0x2, 0x2);
    GdipDisposeImage(b);
    b = mk(2, 2, PF_24);
    GdipGetImageFlags(b, &fl);
    ck_u("flags.24bpp no alpha", fl & 0x2, 0);
    GdipDisposeImage(b);

    /* resolution */
    b = mk(2, 2, PF_24);
    float xr, yr;
    ck_st("dpi.set", GdipBitmapSetResolution(b, 300.0f, 150.0f), Ok);
    GdipGetImageHorizontalResolution(b, &xr);
    GdipGetImageVerticalResolution(b, &yr);
    ck("dpi.get", xr == 300.0f && yr == 150.0f);
    ck_st("dpi.set zero", GdipBitmapSetResolution(b, 0.0f, 96.0f), InvalidParameter);
    ck_st("dpi.set negative", GdipBitmapSetResolution(b, 96.0f, -1.0f), InvalidParameter);
    GdipDisposeImage(b);
}

static void test_external_memory(void)
{
    unsigned buf[4 * 3];
    memset(buf, 0, sizeof buf);
    GpImage *b = NULL;
    ck_st("ext.create", GdipCreateBitmapFromScan0(4, 3, 16, PF_32ARGB, buf, &b), Ok);
    GdipBitmapSetPixel(b, 1, 1, 0xFFAABBCC);
    ck_u("ext.SetPixel writes the caller's memory", buf[1 * 4 + 1], 0xFFAABBCC);
    buf[2 * 4 + 3] = 0x80010203;
    ck_u("ext.GetPixel reads the caller's memory", px(b, 3, 2), 0x80010203);
    BmpData bd;
    RectI r = {1, 1, 2, 2};
    ck_st("ext.lock", GdipBitmapLockBits(b, &r, 3, PF_32ARGB, &bd), Ok);
    ck("ext.lock gives a pointer into the caller's memory", bd.Scan0 == &buf[1 * 4 + 1] && bd.Stride == 16);
    ((unsigned *)bd.Scan0)[0] = 0xFF0000FF;
    GdipBitmapUnlockBits(b, &bd);
    ck_u("ext.lock write lands in the caller's memory", buf[1 * 4 + 1], 0xFF0000FF);
    GdipDisposeImage(b);
    ck_u("ext.memory survives dispose", buf[1 * 4 + 1], 0xFF0000FF);

    /* a negative stride: row 0 at Scan0, the next rows at lower addresses */
    unsigned bu[4 * 3];
    memset(bu, 0, sizeof bu);
    ck_st("ext.negative stride create", GdipCreateBitmapFromScan0(4, 3, -16, PF_32ARGB, bu + 2 * 4, &b), Ok);
    GdipBitmapSetPixel(b, 0, 0, 0xFF111111);
    GdipBitmapSetPixel(b, 0, 1, 0xFF222222);
    GdipBitmapSetPixel(b, 0, 2, 0xFF333333);
    ck("ext.negative stride rows", bu[2 * 4] == 0xFF111111 && bu[1 * 4] == 0xFF222222 && bu[0] == 0xFF333333);
    ck_st("ext.negative stride lock", GdipBitmapLockBits(b, NULL, 1, PF_32ARGB, &bd), Ok);
    ck("ext.negative stride lock stride", bd.Stride == -16 && bd.Scan0 == bu + 2 * 4);
    GdipBitmapUnlockBits(b, &bd);
    GdipDisposeImage(b);

    /* 24 bpp caller memory with padded rows */
    unsigned char b24[3 * 8];
    memset(b24, 0, sizeof b24);
    GdipCreateBitmapFromScan0(2, 3, 8, PF_24, b24, &b);
    GdipBitmapSetPixel(b, 1, 1, 0xFF010203);
    ck("ext.24bpp bytes are B G R", b24[8 + 3] == 0x03 && b24[8 + 4] == 0x02 && b24[8 + 5] == 0x01);
    GdipDisposeImage(b);
}

/* ---- LockBits --------------------------------------------------------------------------------- */
static void test_lockbits(void)
{
    GpImage *b = mk(4, 4, PF_32ARGB);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            GdipBitmapSetPixel(b, x, y, 0xFF000000 | (unsigned)(y * 16 + x));
    BmpData bd;
    RectI r = {1, 1, 2, 2};
    ck_st("lock.read", GdipBitmapLockBits(b, &r, 1, PF_32ARGB, &bd), Ok);
    ck("lock.data fields", bd.Width == 2 && bd.Height == 2 && bd.Stride == 16 && bd.PixelFormat == PF_32ARGB && bd.Scan0);
    ck_u("lock.read pixel (1,1)", ((unsigned *)bd.Scan0)[0], 0xFF000011);
    ck_u("lock.read pixel (2,2)", ((unsigned *)((char *)bd.Scan0 + bd.Stride))[1], 0xFF000022);
    BmpData bd2;
    ck_st("lock.second lock is WrongState", GdipBitmapLockBits(b, &r, 1, PF_32ARGB, &bd2), WrongState);
    ck_st("lock.GetPixel while locked", GdipBitmapGetPixel(b, 0, 0, (ARGB[1]){0}), WrongState);
    ck_st("lock.SetPixel while locked", GdipBitmapSetPixel(b, 0, 0, 0), WrongState);
    GpImage *cl = NULL;
    ck_st("lock.clone while locked", GdipCloneImage(b, &cl), ObjectBusy);
    ck_st("lock.unlock", GdipBitmapUnlockBits(b, &bd), Ok);
    ck_st("lock.unlock twice", GdipBitmapUnlockBits(b, &bd), WrongState);

    ck_st("lock.write", GdipBitmapLockBits(b, &r, 2, PF_32ARGB, &bd), Ok);
    ((unsigned *)bd.Scan0)[0] = 0xFFFF00FF;
    GdipBitmapUnlockBits(b, &bd);
    ck_u("lock.write result", px(b, 1, 1), 0xFFFF00FF);

    RectI bad = {3, 3, 2, 2};
    ck_st("lock.rect outside", GdipBitmapLockBits(b, &bad, 1, PF_32ARGB, &bd), InvalidParameter);
    RectI zero = {0, 0, 0, 2};
    ck_st("lock.rect empty", GdipBitmapLockBits(b, &zero, 1, PF_32ARGB, &bd), InvalidParameter);
    RectI neg = {-1, 0, 2, 2};
    ck_st("lock.rect negative origin", GdipBitmapLockBits(b, &neg, 1, PF_32ARGB, &bd), InvalidParameter);
    ck_st("lock.NULL data", GdipBitmapLockBits(b, &r, 1, PF_32ARGB, NULL), InvalidParameter);
    ck_st("lock.no mode flag", GdipBitmapLockBits(b, &r, 0, PF_32ARGB, &bd), InvalidParameter);
    ck_st("lock.unknown format", GdipBitmapLockBits(b, &r, 1, 0x1234, &bd), InvalidParameter);
    ck_st("lock.true color to indexed", GdipBitmapLockBits(b, &r, 1, PF_8BPP, &bd), NotImplemented);
    ck_st("unlock.NULL data", GdipBitmapUnlockBits(b, NULL), InvalidParameter);
    ck_st("lock after failures still works", GdipBitmapLockBits(b, NULL, 1, PF_32ARGB, &bd), Ok);
    ck("lock.NULL rect is the whole bitmap", bd.Width == 4 && bd.Height == 4);
    GdipBitmapUnlockBits(b, &bd);

    /* conversions, read */
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            GdipBitmapSetPixel(b, x, y, 0xFF000000 | (unsigned)((x * 60) << 16) | (unsigned)((y * 60) << 8) | 0x20);
    RectI two = {1, 2, 2, 1};
    GdipBitmapLockBits(b, &two, 1, PF_24, &bd);
    unsigned char *p = bd.Scan0;
    ck("lock.read as 24bpp", bd.Stride == 8 && p[0] == 0x20 && p[1] == 120 && p[2] == 60 && p[3] == 0x20 && p[4] == 120 && p[5] == 120);
    GdipBitmapUnlockBits(b, &bd);
    GdipBitmapLockBits(b, &two, 1, PF_565, &bd);
    unsigned short *w = bd.Scan0;
    ck_u("lock.read as 565", w[0], (60u >> 3) << 11 | (120u >> 2) << 5 | (0x20u >> 3));
    GdipBitmapUnlockBits(b, &bd);
    GdipBitmapLockBits(b, &two, 1, PF_555, &bd);
    w = bd.Scan0;
    ck_u("lock.read as 555", w[0], (60u >> 3) << 10 | (120u >> 3) << 5 | (0x20u >> 3));
    GdipBitmapUnlockBits(b, &bd);
    GdipBitmapLockBits(b, &two, 1, PF_32RGB, &bd);
    ck_u("lock.read as 32rgb", ((unsigned *)bd.Scan0)[0] & 0xFFFFFF, (60u << 16) | (120u << 8) | 0x20);
    GdipBitmapUnlockBits(b, &bd);
    GdipBitmapSetPixel(b, 0, 0, 0x33646464);
    RectI one = {0, 0, 1, 1};
    GdipBitmapLockBits(b, &one, 1, PF_32PARGB, &bd);
    ck_u("lock.read as 32pargb premultiplies", ((unsigned *)bd.Scan0)[0], 0x33141414);
    GdipBitmapUnlockBits(b, &bd);

    /* conversions, write: a 24 bpp lock edits a 32 bpp ARGB bitmap */
    GdipBitmapLockBits(b, &one, 2, PF_24, &bd);
    p = bd.Scan0;
    p[0] = 0x30;
    p[1] = 0x20;
    p[2] = 0x10;
    GdipBitmapUnlockBits(b, &bd);
    ck_u("lock.write as 24bpp", px(b, 0, 0), 0xFF102030);
    GdipBitmapLockBits(b, &one, 3, PF_32PARGB, &bd);
    ck_u("lock.read-write as 32pargb sees the pixel", ((unsigned *)bd.Scan0)[0], 0xFF102030);
    ((unsigned *)bd.Scan0)[0] = 0x80804020;
    GdipBitmapUnlockBits(b, &bd);
    ARGB back = px(b, 0, 0);
    ck_near("lock.write as 32pargb unpremultiplies", back, 0x80FF8040, 2);

    /* user buffer */
    unsigned ub[4] = {0xCCCCCCCC, 0xCCCCCCCC, 0xCCCCCCCC, 0xCCCCCCCC};
    GdipBitmapSetPixel(b, 2, 2, 0xFF223344);
    RectI one22 = {2, 2, 1, 1};
    bd.Width = 1;
    bd.Height = 1;
    bd.Stride = 4;
    bd.PixelFormat = PF_32ARGB;
    bd.Scan0 = ub;
    ck_st("lock.user buffer", GdipBitmapLockBits(b, &one22, 1 | 4, PF_32ARGB, &bd), Ok);
    ck("lock.user buffer filled", bd.Scan0 == ub && ub[0] == 0xFF223344 && ub[1] == 0xCCCCCCCC);
    GdipBitmapUnlockBits(b, &bd);
    ub[0] = 0xFFAA0000;
    bd.Scan0 = ub;
    bd.Stride = 4;
    GdipBitmapLockBits(b, &one22, 2 | 4, PF_32ARGB, &bd);
    GdipBitmapUnlockBits(b, &bd);
    ck_u("lock.user buffer write back", px(b, 2, 2), 0xFFAA0000);
    ck_st("lock.user buffer needs Scan0", GdipBitmapLockBits(b, &one22, 1 | 4, PF_32ARGB, (bd.Scan0 = NULL, &bd)), InvalidParameter);
    GdipDisposeImage(b);

    /* indexed */
    b = mk(8, 2, PF_8BPP);
    Pal256 pal;
    int psz = 0;
    GdipGetImagePaletteSize(b, &psz);
    ck("palette.8bpp size", psz == 8 + 4 * 256);
    ck_st("palette.get", GdipGetImagePalette(b, &pal, psz), Ok);
    ck("palette.8bpp count", pal.Count == 256);
    ck_st("palette.get buffer too small", GdipGetImagePalette(b, &pal, psz - 4), InsufficientBuffer);
    ck_st("palette.get NULL", GdipGetImagePalette(b, NULL, psz), InvalidParameter);
    Pal256 np;
    memset(&np, 0, sizeof np);
    np.Count = 256;
    for (int i = 0; i < 256; i++)
        np.Entries[i] = 0xFF000000 | (unsigned)(i << 16) | (unsigned)((255 - i) << 8) | (unsigned)(i / 2);
    ck_st("palette.set", GdipSetImagePalette(b, &np), Ok);
    GdipGetImagePalette(b, &pal, 8 + 4 * 256);
    ck("palette.set round trip", pal.Count == 256 && pal.Entries[7] == np.Entries[7] && pal.Entries[200] == np.Entries[200]);
    RectI row = {0, 0, 8, 1};
    GdipBitmapLockBits(b, &row, 2, PF_8BPP, &bd);
    ck("lock.8bpp is direct", bd.Stride >= 8 && bd.Scan0);
    for (int i = 0; i < 8; i++)
        ((unsigned char *)bd.Scan0)[i] = (unsigned char)(i * 3);
    GdipBitmapUnlockBits(b, &bd);
    ck_u("pixel.8bpp reads the palette", px(b, 4, 0), np.Entries[12]);
    GdipBitmapLockBits(b, &row, 1, PF_32ARGB, &bd);
    ck_u("lock.8bpp read as 32argb", ((unsigned *)bd.Scan0)[5], np.Entries[15]);
    GdipBitmapUnlockBits(b, &bd);
    GdipBitmapSetPixel(b, 0, 1, np.Entries[77]);
    ck_u("pixel.8bpp SetPixel takes the nearest entry", px(b, 0, 1), np.Entries[77]);
    Pal256 small;
    memset(&small, 0, sizeof small);
    small.Count = 300;
    ck_st("palette.set count too big", GdipSetImagePalette(b, &small), InvalidParameter);
    small.Count = 0;
    ck_st("palette.set count 0", GdipSetImagePalette(b, &small), InvalidParameter);
    GdipDisposeImage(b);

    b = mk(5, 2, PF_1BPP);
    GdipGetImagePaletteSize(b, &psz);
    ck("palette.1bpp size", psz == 8 + 8);
    GdipGetImagePalette(b, &pal, psz);
    ck("palette.1bpp black and white", pal.Count == 2 && pal.Entries[0] == 0xFF000000 && pal.Entries[1] == 0xFFFFFFFF);
    RectI whole5 = {0, 0, 5, 2};
    GdipBitmapLockBits(b, &whole5, 2, PF_1BPP, &bd);
    ((unsigned char *)bd.Scan0)[0] = 0xA8; /* 10101 */
    GdipBitmapUnlockBits(b, &bd);
    ck("pixel.1bpp bits, MSB first", px(b, 0, 0) == 0xFFFFFFFF && px(b, 1, 0) == 0xFF000000 && px(b, 2, 0) == 0xFFFFFFFF &&
                                         px(b, 3, 0) == 0xFF000000 && px(b, 4, 0) == 0xFFFFFFFF);
    GdipBitmapSetPixel(b, 1, 1, 0xFFF0F0F0);
    ck_u("pixel.1bpp nearest entry", px(b, 1, 1), 0xFFFFFFFF);
    RectI part = {1, 0, 2, 1};
    GdipBitmapLockBits(b, &part, 3, PF_1BPP, &bd);
    ck("lock.1bpp partial rect is a copy, bits start at the rect", ((unsigned char *)bd.Scan0)[0] == 0x40);
    ((unsigned char *)bd.Scan0)[0] = 0xC0;
    GdipBitmapUnlockBits(b, &bd);
    ck("lock.1bpp partial write only touches the rect", px(b, 0, 0) == 0xFFFFFFFF && px(b, 1, 0) == 0xFFFFFFFF &&
                                                          px(b, 2, 0) == 0xFFFFFFFF && px(b, 3, 0) == 0xFF000000);
    GdipDisposeImage(b);

    b = mk(5, 1, PF_4BPP);
    GdipGetImagePaletteSize(b, &psz);
    ck("palette.4bpp size", psz == 8 + 64);
    RectI r45 = {0, 0, 5, 1};
    GdipBitmapLockBits(b, &r45, 2, PF_4BPP, &bd);
    ((unsigned char *)bd.Scan0)[0] = 0x1F;
    ((unsigned char *)bd.Scan0)[1] = 0x20;
    ((unsigned char *)bd.Scan0)[2] = 0x30;
    GdipBitmapUnlockBits(b, &bd);
    GdipGetImagePalette(b, &pal, psz);
    ck("pixel.4bpp nibbles, high first", px(b, 0, 0) == pal.Entries[1] && px(b, 1, 0) == pal.Entries[15] &&
                                           px(b, 2, 0) == pal.Entries[2] && px(b, 3, 0) == pal.Entries[0] && px(b, 4, 0) == pal.Entries[3]);
    GdipBitmapLockBits(b, &r45, 1, PF_8BPP, &bd);
    ck("lock.4bpp as 8bpp widens the indices", ((unsigned char *)bd.Scan0)[1] == 15 && ((unsigned char *)bd.Scan0)[4] == 3);
    GdipBitmapUnlockBits(b, &bd);
    ck_st("lock.4bpp as 1bpp is not supported", GdipBitmapLockBits(b, &r45, 1, PF_1BPP, &bd), NotImplemented);
    GdipDisposeImage(b);

    /* non-indexed images have no palette */
    b = mk(2, 2, PF_24);
    GdipGetImagePaletteSize(b, &psz);
    ck("palette.24bpp size is the header", psz == 8);
    ck_st("palette.24bpp get", GdipGetImagePalette(b, &pal, 8 + 1024), GenericError);
    ck_st("palette.24bpp set", GdipSetImagePalette(b, &np), GenericError);
    GdipDisposeImage(b);
}

/* ---- clone, area, rotate-flip -------------------------------------------------------------------- */
static void test_clone_rotate(void)
{
    GpImage *b = mk(4, 3, PF_32ARGB), *c = NULL;
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 4; x++)
            GdipBitmapSetPixel(b, x, y, 0xFF000000 | (unsigned)(y * 4 + x));
    GdipBitmapSetResolution(b, 120, 110);
    ck_st("clone.image", GdipCloneImage(b, &c), Ok);
    ck("clone.is a new object", c && c != b);
    GdipBitmapSetPixel(c, 0, 0, 0xFFFFFFFF);
    ck_u("clone.independent of the original", px(b, 0, 0), 0xFF000000);
    ck_u("clone.copy", px(c, 3, 2), 0xFF00000B);
    float xr;
    GdipGetImageHorizontalResolution(c, &xr);
    ck("clone.keeps resolution", xr == 120.0f);
    int f = 0;
    GdipGetImagePixelFormat(c, &f);
    ck_u("clone.keeps format", (unsigned)f, PF_32ARGB);
    ck_st("clone.NULL", GdipCloneImage(b, NULL), InvalidParameter);
    GdipDisposeImage(c);

    ck_st("area.rect", GdipCloneBitmapAreaI(1, 1, 2, 2, PF_32ARGB, b, &c), Ok);
    UINT w, h;
    GdipGetImageWidth(c, &w);
    GdipGetImageHeight(c, &h);
    ck("area.size", w == 2 && h == 2);
    ck_u("area.pixel", px(c, 0, 0), 0xFF000005);
    ck_u("area.pixel 2", px(c, 1, 1), 0xFF00000A);
    GdipDisposeImage(c);
    ck_st("area.format conversion", GdipCloneBitmapAreaI(1, 1, 2, 2, PF_24, b, &c), Ok);
    GdipGetImagePixelFormat(c, &f);
    ck_u("area.converted format", (unsigned)f, PF_24);
    ck_u("area.converted pixel", px(c, 1, 0), 0xFF000006);
    GdipDisposeImage(c);
    ck_st("area.dont care keeps the format", GdipCloneBitmapAreaI(0, 0, 4, 3, 0, b, &c), Ok);
    GdipGetImagePixelFormat(c, &f);
    ck_u("area.dont care format", (unsigned)f, PF_32ARGB);
    GdipDisposeImage(c);
    ck_st("area.float rect rounds", GdipCloneBitmapArea(0.6f, 0.4f, 2.4f, 1.6f, PF_32ARGB, b, &c), Ok);
    GdipGetImageWidth(c, &w);
    GdipGetImageHeight(c, &h);
    ck("area.float size", w == 2 && h == 2);
    ck_u("area.float origin rounded", px(c, 0, 0), 0xFF000001);
    GdipDisposeImage(c);
    ck_st("area.outside", GdipCloneBitmapAreaI(3, 0, 2, 2, PF_32ARGB, b, &c), InvalidParameter);
    ck_st("area.empty", GdipCloneBitmapAreaI(0, 0, 0, 2, PF_32ARGB, b, &c), InvalidParameter);
    ck_st("area.negative origin", GdipCloneBitmapAreaI(-1, 0, 2, 2, PF_32ARGB, b, &c), InvalidParameter);
    ck_st("area.bad format", GdipCloneBitmapAreaI(0, 0, 2, 2, 0x1234, b, &c), InvalidParameter);
    ck_st("area.true color to indexed", GdipCloneBitmapAreaI(0, 0, 2, 2, PF_8BPP, b, &c), NotImplemented);
    GdipDisposeImage(b);

    /* rotate-flip of
     *   a b c
     *   d e f
     * as 3x2; letters are pixel values 'a'.. */
    static const struct { int type; const char *name; int w, h; const char *want; } rf[] = {
        {0, "none", 3, 2, "abcdef"},   {1, "rotate90", 2, 3, "daebfc"},   {2, "rotate180", 3, 2, "fedcba"},
        {3, "rotate270", 2, 3, "cfbead"}, {4, "flipx", 3, 2, "cbafed"},     {5, "rotate90 flipx", 2, 3, "adbecf"},
        {6, "rotate180 flipx (flipy)", 3, 2, "defabc"}, {7, "rotate270 flipx", 2, 3, "fcebda"}};
    char n[96];
    for (unsigned i = 0; i < sizeof rf / sizeof *rf; i++) {
        b = mk(3, 2, PF_32ARGB);
        for (int y = 0; y < 2; y++)
            for (int x = 0; x < 3; x++)
                GdipBitmapSetPixel(b, x, y, 0xFF000000 | (unsigned)('a' + y * 3 + x));
        snprintf(n, sizeof n, "rotateflip.%s status", rf[i].name);
        ck_st(n, GdipImageRotateFlip(b, rf[i].type), Ok);
        GdipGetImageWidth(b, &w);
        GdipGetImageHeight(b, &h);
        snprintf(n, sizeof n, "rotateflip.%s size", rf[i].name);
        ck(n, (int)w == rf[i].w && (int)h == rf[i].h);
        char got[8] = {0};
        for (int y = 0; y < rf[i].h; y++)
            for (int x = 0; x < rf[i].w; x++)
                got[y * rf[i].w + x] = (char)(px(b, x, y) & 0xFF);
        snprintf(n, sizeof n, "rotateflip.%s pixels (%s)", rf[i].name, got);
        ck(n, !strcmp(got, rf[i].want));
        GdipDisposeImage(b);
    }
    b = mk(3, 2, PF_8BPP);
    ck_st("rotateflip.indexed keeps indices", GdipImageRotateFlip(b, 1), Ok);
    ck_st("rotateflip.bad type", GdipImageRotateFlip(b, 8), InvalidParameter);
    ck_st("rotateflip.negative type", GdipImageRotateFlip(b, -1), InvalidParameter);
    GdipDisposeImage(b);

    /* frames of a still image */
    b = mk(2, 2, PF_24);
    UINT n1 = 0;
    GUID dims[2];
    ck_st("frames.dimension count", GdipImageGetFrameDimensionsCount(b, &n1), Ok);
    ck("frames.dimension count is 1", n1 == 1);
    ck_st("frames.dimension list", GdipImageGetFrameDimensionsList(b, dims, 1), Ok);
    ck("frames.dimension is Page", dims[0].Data1 == 0x7462dc86u);
    ck_st("frames.dimension list wrong count", GdipImageGetFrameDimensionsList(b, dims, 2), InvalidParameter);
    UINT fc = 0;
    ck_st("frames.count", GdipImageGetFrameCount(b, &dims[0], &fc), Ok);
    ck("frames.count is 1", fc == 1);
    ck_st("frames.select 0", GdipImageSelectActiveFrame(b, &dims[0], 0), Ok);
    ck_st("frames.select 1", GdipImageSelectActiveFrame(b, &dims[0], 1), InvalidParameter);
    GUID time = {0x6aedbd6d, 0x3fb5, 0x418a, {0x83, 0xa6, 0x7f, 0x45, 0x22, 0x9d, 0xc8, 0x72}};
    ck_st("frames.count of the Time dimension of a still image", GdipImageGetFrameCount(b, &time, &fc), Win32Error);
    UINT pc = 9, sz = 0;
    GdipGetPropertyCount(b, &pc);
    ck("properties.still image has none", pc == 0);
    ck_st("properties.frame delay of a still image", GdipGetPropertyItemSize(b, 0x5100, &sz), PropertyNotFound);
    GdipDisposeImage(b);
}

/* ---- GDI handles ------------------------------------------------------------------------------------- */
static void read_dib(HBITMAP hb, int w, int h, unsigned *out)
{
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(NULL);
    GetDIBits(dc, hb, 0, h, out, &bi, DIB_RGB_COLORS);
    DeleteDC(dc);
    for (int i = 0; i < w * h; i++)
        out[i] &= 0xFFFFFF;
}

static void test_gdi_handles(void)
{
    GpImage *b = mk(2, 2, PF_32ARGB);
    GdipBitmapSetPixel(b, 0, 0, 0xFF102030);
    GdipBitmapSetPixel(b, 1, 0, 0x80FF0000);
    GdipBitmapSetPixel(b, 0, 1, 0x00123456);
    GdipBitmapSetPixel(b, 1, 1, 0xFFFFFFFF);
    HBITMAP hb = NULL;
    unsigned bits[4];
    ck_st("hbitmap.opaque blue background", GdipCreateHBITMAPFromBitmap(b, &hb, 0xFF0000FF), Ok);
    ck("hbitmap.handle", hb != NULL);
    BITMAP bm;
    GetObject(hb, sizeof bm, &bm);
    ck("hbitmap.size", bm.bmWidth == 2 && bm.bmHeight == 2);
    read_dib(hb, 2, 2, bits);
    ck_u("hbitmap.opaque pixel", bits[0], 0x102030);
    ck_u("hbitmap.translucent over blue", bits[1], 0x80007F);
    ck_u("hbitmap.transparent shows the background", bits[2], 0x0000FF);
    ck_u("hbitmap.white", bits[3], 0xFFFFFF);
    DeleteObject(hb);
    ck_st("hbitmap.transparent background", GdipCreateHBITMAPFromBitmap(b, &hb, 0), Ok);
    read_dib(hb, 2, 2, bits);
    ck_u("hbitmap.transparent bg: premultiplied translucent", bits[1], 0x800000);
    ck_u("hbitmap.transparent bg: transparent pixel", bits[2], 0);
    DeleteObject(hb);
    ck_st("hbitmap.NULL out", GdipCreateHBITMAPFromBitmap(b, NULL, 0), InvalidParameter);
    ck_st("hbitmap.NULL image", GdipCreateHBITMAPFromBitmap(NULL, &hb, 0), InvalidParameter);

    /* a 24 bpp bitmap */
    GpImage *b24 = mk(2, 1, PF_24);
    GdipBitmapSetPixel(b24, 1, 0, 0xFF010203);
    GdipCreateHBITMAPFromBitmap(b24, &hb, 0xFFFFFFFF);
    read_dib(hb, 2, 1, bits);
    ck_u("hbitmap.from 24bpp", bits[1], 0x010203);
    DeleteObject(hb);
    GdipDisposeImage(b24);

    /* bitmap from an HBITMAP (a 32 bpp DIB section with an alpha byte: alpha is not read) */
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = 3;
    bi.bmiHeader.biHeight = -2;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    unsigned *dib = NULL;
    HBITMAP ds = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&dib, NULL, 0);
    ck("fromhbitmap.dib section", ds && dib);
    if (ds && dib) {
        dib[0] = 0x80ABCDEF;
        dib[5] = 0x00010203;
        GpImage *fb = NULL;
        ck_st("fromhbitmap.create", GdipCreateBitmapFromHBITMAP(ds, NULL, &fb), Ok);
        UINT w, h;
        int f = 0;
        GdipGetImageWidth(fb, &w);
        GdipGetImageHeight(fb, &h);
        GdipGetImagePixelFormat(fb, &f);
        ck("fromhbitmap.size", w == 3 && h == 2);
        ck_u("fromhbitmap.format is 32bppRGB", (unsigned)f, PF_32RGB);
        ck_u("fromhbitmap.pixel, alpha forced", px(fb, 0, 0), 0xFFABCDEF);
        ck_u("fromhbitmap.last pixel", px(fb, 2, 1), 0xFF010203);
        GdipDisposeImage(fb);
        DeleteObject(ds);
    }
    GpImage *fb = NULL;
    ck_st("fromhbitmap.NULL handle", GdipCreateBitmapFromHBITMAP(NULL, NULL, &fb), InvalidParameter);
    ck_st("fromhbitmap.garbage handle", GdipCreateBitmapFromHBITMAP((HBITMAP)0x1234, NULL, &fb), InvalidParameter);
    ck_st("fromhbitmap.NULL out", GdipCreateBitmapFromHBITMAP(ds, NULL, NULL), InvalidParameter);

    /* HICON round trip */
    GpImage *ib = mk(4, 4, PF_32ARGB);
    GdipBitmapSetPixel(ib, 1, 1, 0xFF3366CC);
    GdipBitmapSetPixel(ib, 2, 1, 0x80FF0000);
    HICON ic = NULL;
    ck_st("hicon.create", GdipCreateHICONFromBitmap(ib, &ic), Ok);
    ck("hicon.handle", ic != NULL);
    GpImage *rb = NULL;
    ck_st("hicon.back to a bitmap", GdipCreateBitmapFromHICON(ic, &rb), Ok);
    if (rb) {
        UINT w, h;
        int f = 0;
        GdipGetImageWidth(rb, &w);
        GdipGetImageHeight(rb, &h);
        GdipGetImagePixelFormat(rb, &f);
        ck("hicon.size", w == 4 && h == 4);
        ck_u("hicon.format is 32bppARGB", (unsigned)f, PF_32ARGB);
        ck_u("hicon.opaque pixel", px(rb, 1, 1), 0xFF3366CC);
        ck_u("hicon.translucent pixel", px(rb, 2, 1), 0x80FF0000);
        ck_u("hicon.transparent pixel", px(rb, 3, 3) >> 24, 0);
        GdipDisposeImage(rb);
    }
    DestroyIcon(ic);
    GdipDisposeImage(ib);
    ck_st("hicon.NULL out", GdipCreateHICONFromBitmap(b, NULL), InvalidParameter);
    ck_st("fromhicon.NULL", GdipCreateBitmapFromHICON(NULL, &rb), InvalidParameter);
    ck_st("fromhicon.garbage", GdipCreateBitmapFromHICON((HICON)0x1234, &rb), InvalidParameter);

    /* an icon made with CreateIconIndirect: color without alpha plus an AND mask */
    BITMAPINFO ci = bi;
    ci.bmiHeader.biWidth = 4;
    ci.bmiHeader.biHeight = -4;
    unsigned *cb = NULL;
    HBITMAP color = CreateDIBSection(NULL, &ci, DIB_RGB_COLORS, (void **)&cb, NULL, 0);
    unsigned char mask_bits[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    mask_bits[3 * 2] = 0x10; /* pixel (3,3) set: transparent */
    HBITMAP mask = CreateBitmap(4, 4, 1, 1, mask_bits);
    if (color && cb && mask) {
        for (int i = 0; i < 16; i++)
            cb[i] = 0x00112233;
        ICONINFO ii = {TRUE, 0, 0, mask, color};
        HICON ic2 = CreateIconIndirect(&ii);
        ck("icon.CreateIconIndirect", ic2 != NULL);
        if (ic2) {
            ck_st("icon.from indirect", GdipCreateBitmapFromHICON(ic2, &rb), Ok);
            ck_u("icon.opaque by mask", px(rb, 0, 0), 0xFF112233);
            ck_u("icon.transparent by mask", px(rb, 3, 3) >> 24, 0);
            GdipDisposeImage(rb);
            DestroyIcon(ic2);
        }
    }
    if (color)
        DeleteObject(color);
    if (mask)
        DeleteObject(mask);
    GdipDisposeImage(b);
}

/* ---- Graphics and DrawImage -------------------------------------------------------------------------------- */
#define RED 0xFFFF0000u
#define GREEN 0xFF00FF00u
#define BLUE 0xFF0000FFu
#define WHITE50 0x80FFFFFFu

static GpImage *src2x2(void)
{
    GpImage *s = mk(2, 2, PF_32ARGB);
    GdipBitmapSetPixel(s, 0, 0, RED);
    GdipBitmapSetPixel(s, 1, 0, GREEN);
    GdipBitmapSetPixel(s, 0, 1, BLUE);
    GdipBitmapSetPixel(s, 1, 1, WHITE50);
    return s;
}

typedef struct { HDC dc; HBITMAP bmp, old; unsigned *bits; int w, h; } Surf;

static Surf surf_new(int w, int h, unsigned fill)
{
    Surf s = {0};
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    s.bmp = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&s.bits, NULL, 0);
    s.dc = CreateCompatibleDC(NULL);
    s.old = SelectObject(s.dc, s.bmp);
    s.w = w;
    s.h = h;
    for (int i = 0; i < w * h; i++)
        s.bits[i] = fill;
    return s;
}

static void surf_free(Surf *s)
{
    SelectObject(s->dc, s->old);
    DeleteDC(s->dc);
    DeleteObject(s->bmp);
}

static unsigned sp(const Surf *s, int x, int y) { return s->bits[y * s->w + x] & 0xFFFFFF; }

static void test_draw_dc(void)
{
    Surf s = surf_new(8, 8, 0xFF0000); /* red background */
    GpGraphics *g = NULL;
    ck_st("draw.create from a memory DC", GdipCreateFromHDC(s.dc, &g), Ok);
    GpImage *src = src2x2();
    int m = -9;
    GdipGetInterpolationMode(g, &m);
    ck("draw.default interpolation is bilinear", m == 3);
    ck_st("draw.nearest", GdipSetInterpolationMode(g, 5), Ok);
    ck_st("draw.rect 4x4", GdipDrawImageRectI(g, src, 0, 0, 4, 4), Ok);
    ck_u("draw.nearest (0,0) red", sp(&s, 0, 0), 0xFF0000);
    ck_u("draw.nearest (1,1) red", sp(&s, 1, 1), 0xFF0000);
    ck_u("draw.nearest (2,0) green", sp(&s, 2, 0), 0x00FF00);
    ck_u("draw.nearest (3,1) green", sp(&s, 3, 1), 0x00FF00);
    ck_u("draw.nearest (0,2) blue", sp(&s, 0, 2), 0x0000FF);
    ck_u("draw.nearest (1,3) blue", sp(&s, 1, 3), 0x0000FF);
    ck_u("draw.SourceOver translucent white over red", sp(&s, 2, 2), 0xFF8080);
    ck_u("draw.SourceOver (3,3)", sp(&s, 3, 3), 0xFF8080);
    ck_u("draw.outside the rect is untouched (4,0)", sp(&s, 4, 0), 0xFF0000);
    ck_u("draw.outside the rect is untouched (0,4)", sp(&s, 0, 4), 0xFF0000);

    /* SourceCopy: the translucent pixel replaces the destination (composited over black) */
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0xFF0000;
    ck_st("draw.compositing mode copy", GdipSetCompositingMode(g, 1), Ok);
    GdipDrawImageRectI(g, src, 0, 0, 4, 4);
    ck_u("draw.SourceCopy opaque pixel", sp(&s, 0, 0), 0xFF0000);
    ck_u("draw.SourceCopy translucent pixel", sp(&s, 2, 2), 0x808080);
    GdipSetCompositingMode(g, 0);

    /* source rectangle: only the right column of the source, stretched to 2x2 */
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0xFF0000;
    ck_st("draw.rectrect source rect", GdipDrawImageRectRectI(g, src, 4, 4, 2, 2, 1, 0, 1, 2, 2, NULL, NULL, NULL), Ok);
    ck_u("draw.source rect top is green", sp(&s, 4, 4), 0x00FF00);
    ck_u("draw.source rect top right", sp(&s, 5, 4), 0x00FF00);
    ck_u("draw.source rect bottom is white over red", sp(&s, 4, 5), 0xFF8080);
    ck_u("draw.source rect outside", sp(&s, 3, 4), 0xFF0000);
    ck_st("draw.bad source unit", GdipDrawImageRectRectI(g, src, 0, 0, 2, 2, 0, 0, 2, 2, 0, NULL, NULL, NULL), InvalidParameter);
    ck_st("draw.source unit past the table", GdipDrawImageRectRectI(g, src, 0, 0, 2, 2, 0, 0, 2, 2, 9, NULL, NULL, NULL), InvalidParameter);
    ck_st("draw.empty source rect draws nothing", GdipDrawImageRectRectI(g, src, 0, 0, 2, 2, 0, 0, 0, 2, 2, NULL, NULL, NULL), Ok);

    /* point + source rect: unscaled */
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0xFF0000;
    ck_st("draw.pointrect", GdipDrawImagePointRectI(g, src, 5, 5, 0, 1, 2, 1, 2), Ok);
    ck_u("draw.pointrect blue", sp(&s, 5, 5), 0x0000FF);
    ck_u("draw.pointrect white", sp(&s, 6, 5), 0xFF8080);
    ck_u("draw.pointrect covers one row", sp(&s, 5, 6), 0xFF0000);

    /* bilinear upscale of a black / white pair */
    GpImage *bw = mk(2, 1, PF_32ARGB);
    GdipBitmapSetPixel(bw, 0, 0, 0xFF000000);
    GdipBitmapSetPixel(bw, 1, 0, 0xFFFFFFFF);
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0x808080;
    GdipSetInterpolationMode(g, 3);
    ck_st("draw.bilinear", GdipDrawImageRectI(g, bw, 0, 0, 4, 1), Ok);
    ck_u("draw.bilinear edge clamps to black", sp(&s, 0, 0), 0x000000);
    ck_u("draw.bilinear 1/4", sp(&s, 1, 0), 0x404040);
    ck_u("draw.bilinear 3/4", sp(&s, 2, 0), 0xBFBFBF);
    ck_u("draw.bilinear edge clamps to white", sp(&s, 3, 0), 0xFFFFFF);
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0x808080;
    GdipSetInterpolationMode(g, 5);
    GdipDrawImageRectI(g, bw, 0, 0, 4, 1);
    ck("draw.nearest of the same pair", sp(&s, 0, 0) == 0 && sp(&s, 1, 0) == 0 && sp(&s, 2, 0) == 0xFFFFFF && sp(&s, 3, 0) == 0xFFFFFF);
    /* high quality bilinear averages when shrinking */
    GpImage *wide = mk(4, 1, PF_32ARGB);
    GdipBitmapSetPixel(wide, 0, 0, 0xFF000000);
    GdipBitmapSetPixel(wide, 1, 0, 0xFFFFFFFF);
    GdipBitmapSetPixel(wide, 2, 0, 0xFF000000);
    GdipBitmapSetPixel(wide, 3, 0, 0xFFFFFFFF);
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0;
    GdipSetInterpolationMode(g, 6);
    GdipDrawImageRectI(g, wide, 0, 0, 2, 1);
    ck_u("draw.high quality shrink averages (0)", sp(&s, 0, 0), 0x808080);
    ck_u("draw.high quality shrink averages (1)", sp(&s, 1, 0), 0x808080);
    GdipDisposeImage(wide);
    GdipDisposeImage(bw);

    /* negative size mirrors */
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0xFF0000;
    GdipSetInterpolationMode(g, 5);
    GdipDrawImageRectI(g, src, 0, 0, 2, 2);
    ck_u("draw.1:1 (1,0) green", sp(&s, 1, 0), 0x00FF00);
    ck_u("draw.1:1 (0,1) blue", sp(&s, 0, 1), 0x0000FF);

    /* clipping: the DC clip region and the surface edge */
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0x404040;
    IntersectClipRect(s.dc, 0, 0, 2, 2);
    GdipDrawImageRectI(g, src, 0, 0, 4, 4);
    ck_u("clip.inside the DC clip", sp(&s, 1, 1), 0xFF0000);
    ck_u("clip.outside the DC clip, green block", sp(&s, 2, 0), 0x404040);
    ck_u("clip.outside the DC clip, blue block", sp(&s, 0, 2), 0x404040);
    SelectClipRgn(s.dc, NULL);
    GdipDrawImageRectI(g, src, 6, 6, 4, 4);
    ck_u("clip.partly outside the surface (6,6) red", sp(&s, 6, 6), 0xFF0000);
    ck_u("clip.partly outside the surface (7,7)", sp(&s, 7, 7), 0xFF0000);
    GdipDrawImageRectI(g, src, -2, 4, 4, 2);
    ck_u("clip.negative origin keeps the visible part (0,4) is green", sp(&s, 0, 4), 0x00FF00);
    ck_u("clip.negative origin (1,4)", sp(&s, 1, 4), 0x00FF00);
    ck_u("clip.negative origin (0,5) is white over gray", sp(&s, 0, 5), 0xA0A0A0);
    ck_u("clip.negative origin does not wrap (2,4)", sp(&s, 2, 4), 0x404040);
    ck_u("clip.negative origin does not wrap (7,4)", sp(&s, 7, 4), 0x404040);

    /* page units and image resolution */
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0xFF0000;
    int unit = -1;
    ck_st("unit.set point", GdipSetPageUnit(g, 3), Ok);
    GdipGetPageUnit(g, &unit);
    ck("unit.get", unit == 3);
    GdipDrawImageRect(g, src, 0, 0, 3, 3); /* 3 points = 4 pixels at 96 dpi */
    ck_u("unit.3 points cover 4 pixels (3,3)", sp(&s, 3, 3), 0xFF8080);
    ck_u("unit.3 points cover 4 pixels (4,4) untouched", sp(&s, 4, 4), 0xFF0000);
    ck_u("unit.3 points: green block", sp(&s, 2, 0), 0x00FF00);
    ck_st("unit.world rejected", GdipSetPageUnit(g, 0), InvalidParameter);
    ck_st("unit.7 rejected", GdipSetPageUnit(g, 7), InvalidParameter);
    ck_st("unit.display", GdipSetPageUnit(g, 1), Ok);
    ck_st("unit.millimeter", GdipSetPageUnit(g, 6), Ok);
    ck_st("unit.pixel", GdipSetPageUnit(g, 2), Ok);

    GpImage *hi = mk(4, 4, PF_32ARGB);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            GdipBitmapSetPixel(hi, x, y, (x < 2) ? 0xFF0000FF : 0xFF00FF00);
    GdipBitmapSetResolution(hi, 192, 192);
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0xFF0000;
    ck_st("dpi.DrawImageI scales by the resolution", GdipDrawImageI(g, hi, 0, 0), Ok);
    ck_u("dpi.192 dpi image is drawn at half size (0,0)", sp(&s, 0, 0), 0x0000FF);
    ck_u("dpi.192 dpi half size (1,1) is green", sp(&s, 1, 1), 0x00FF00);
    ck_u("dpi.192 dpi half size (2,2) untouched", sp(&s, 2, 2), 0xFF0000);
    GdipDisposeImage(hi);

    /* parallelogram: three points flip the image horizontally */
    for (int i = 0; i < 64; i++)
        s.bits[i] = 0xFF0000;
    int pts[6] = {4, 0, 0, 0, 4, 4};
    ck_st("points.mirror", GdipDrawImagePointsI(g, src, pts, 3), Ok);
    ck_u("points.mirrored: green is now at the left (0,0)", sp(&s, 0, 0), 0x00FF00);
    ck_u("points.mirrored: red is now at the right (3,0)", sp(&s, 3, 0), 0xFF0000);
    ck_u("points.mirrored: blue is now at the bottom right (3,3)", sp(&s, 3, 3), 0x0000FF);
    ck_u("points.mirrored: white is now at the bottom left (0,3)", sp(&s, 0, 3), 0xFF8080);
    ck_st("draw.NaN is rejected", GdipDrawImageRect(g, src, 0, 0, (float)(0.0 / (volatile double){0.0}), 2), InvalidParameter);
    ck_st("draw.huge coordinates are clipped", GdipDrawImageRectI(g, src, -2000000000, -2000000000, 2000000000, 2000000000), Ok);
    ck_st("draw.huge size is clipped", GdipDrawImageRectI(g, src, -5, -5, 2000000000, 2000000000), Ok);
    ck_st("points.perspective not implemented", GdipDrawImagePointsI(g, src, pts, 4), NotImplemented);
    ck_st("points.bad count", GdipDrawImagePointsI(g, src, pts, 2), InvalidParameter);

    /* settings */
    int v = -9;
    ck_st("mode.interpolation 8", GdipSetInterpolationMode(g, 8), InvalidParameter);
    ck_st("mode.interpolation -1", GdipSetInterpolationMode(g, -1), InvalidParameter);
    GdipSetInterpolationMode(g, 7);
    GdipGetInterpolationMode(g, &v);
    ck("mode.interpolation get", v == 7);
    ck_st("mode.smoothing", GdipSetSmoothingMode(g, 4), Ok);
    GdipGetSmoothingMode(g, &v);
    ck("mode.smoothing get", v == 4);
    ck_st("mode.smoothing 6", GdipSetSmoothingMode(g, 6), InvalidParameter);
    ck_st("mode.compositing 2", GdipSetCompositingMode(g, 2), InvalidParameter);
    GdipSetCompositingMode(g, 1);
    GdipGetCompositingMode(g, &v);
    ck("mode.compositing get", v == 1);
    ck_st("mode.compositing quality", GdipSetCompositingQuality(g, 2), Ok);
    GdipGetCompositingQuality(g, &v);
    ck("mode.compositing quality get", v == 2);
    ck_st("mode.compositing quality 5", GdipSetCompositingQuality(g, 5), InvalidParameter);
    ck_st("mode.pixel offset", GdipSetPixelOffsetMode(g, 4), Ok);
    GdipGetPixelOffsetMode(g, &v);
    ck("mode.pixel offset get", v == 4);
    ck_st("mode.pixel offset 5", GdipSetPixelOffsetMode(g, 5), InvalidParameter);
    ck_st("mode.get NULL", GdipGetSmoothingMode(g, NULL), InvalidParameter);

    /* GetDC on an HDC graphics: the same DC, and drawing is busy meanwhile */
    GdipSetCompositingMode(g, 0);
    HDC gd = NULL;
    ck_st("getdc", GdipGetDC(g, &gd), Ok);
    ck("getdc.is a DC", gd != NULL);
    ck_st("getdc.twice is busy", GdipGetDC(g, &(HDC){0}), ObjectBusy);
    ck_st("getdc.drawing while the DC is out is busy", GdipDrawImageRectI(g, src, 0, 0, 2, 2), ObjectBusy);
    ck_st("getdc.clear while the DC is out is busy", GdipGraphicsClear(g, 0xFF000000), ObjectBusy);
    ck_st("releasedc.wrong DC", GdipReleaseDC(g, (HDC)0x1234), InvalidParameter);
    ck_st("releasedc", GdipReleaseDC(g, gd), Ok);
    ck_st("releasedc.again", GdipReleaseDC(g, gd), InvalidParameter);

    /* Clear */
    ck_st("clear.opaque", GdipGraphicsClear(g, 0xFF204060), Ok);
    ck_u("clear.fills the surface (0,0)", sp(&s, 0, 0), 0x204060);
    ck_u("clear.fills the surface (7,7)", sp(&s, 7, 7), 0x204060);

    ck_st("delete graphics", GdipDeleteGraphics(g), Ok);
    ck_st("delete graphics twice", GdipDeleteGraphics(g), InvalidParameter);
    ck_st("delete graphics NULL", GdipDeleteGraphics(NULL), InvalidParameter);

    GpGraphics *g2 = NULL;
    ck_st("create from NULL DC", GdipCreateFromHDC(NULL, &g2), OutOfMemory);
    ck_st("create from garbage DC", GdipCreateFromHDC((HDC)0x1234, &g2), OutOfMemory);
    ck_st("create NULL out", GdipCreateFromHDC(s.dc, NULL), InvalidParameter);
    ck_st("create from HDC2", GdipCreateFromHDC2(s.dc, NULL, &g2), Ok);
    GdipDeleteGraphics(g2);
    ck_st("draw NULL graphics", GdipDrawImageRectI(NULL, src, 0, 0, 1, 1), InvalidParameter);
    GdipCreateFromHDC(s.dc, &g2);
    ck_st("draw NULL image", GdipDrawImageRectI(g2, NULL, 0, 0, 1, 1), InvalidParameter);
    GdipDeleteGraphics(g2);
    GdipDisposeImage(src);
    surf_free(&s);
}

static void test_draw_bitmap(void)
{
    GpImage *dst = mk(4, 4, PF_32ARGB), *src = src2x2();
    GpGraphics *g = NULL;
    ck_st("gfx.from image", GdipGetImageGraphicsContext(dst, &g), Ok);
    GdipSetInterpolationMode(g, 5);
    ck_st("gfx.draw onto transparent", GdipDrawImageRectI(g, src, 0, 0, 4, 4), Ok);
    ck_u("gfx.opaque red", px(dst, 0, 0), RED);
    ck_u("gfx.translucent over transparent keeps source", px(dst, 3, 3), WHITE50);
    ck_u("gfx.green", px(dst, 2, 1), GREEN);
    ck_st("gfx.clear", GdipGraphicsClear(g, 0xFFFF0000), Ok);
    ck_u("gfx.clear fills the bitmap", px(dst, 2, 2), 0xFFFF0000);
    GdipDrawImageRectI(g, src, 0, 0, 4, 4);
    ck_u("gfx.translucent white over opaque red", px(dst, 3, 3), 0xFFFF8080);
    ck_u("gfx.opaque stays", px(dst, 0, 3), BLUE);
    GdipSetCompositingMode(g, 1);
    GdipGraphicsClear(g, 0xFFFF0000);
    GdipDrawImageRectI(g, src, 0, 0, 4, 4);
    ck_u("gfx.SourceCopy keeps the translucent pixel", px(dst, 3, 3), WHITE50);
    GdipSetCompositingMode(g, 0);
    ck_st("gfx.draw the bitmap onto itself", GdipDrawImageRectI(g, dst, 0, 0, 2, 2), ObjectBusy);

    /* GetDC: GDI draws into a copy that is merged back */
    HDC dc = NULL;
    ck_st("gfx.getdc", GdipGetDC(g, &dc), Ok);
    ck("gfx.getdc handle", dc != NULL);
    HBRUSH br = CreateSolidBrush(RGB(10, 20, 30));
    RECT r = {1, 1, 3, 2};
    FillRect(dc, &r, br);
    DeleteObject(br);
    ck_st("gfx.releasedc", GdipReleaseDC(g, dc), Ok);
    ck_u("gfx.GDI fill reaches the bitmap", px(dst, 1, 1), 0xFF0A141E);
    ck_u("gfx.GDI fill reaches the bitmap (2,1)", px(dst, 2, 1), 0xFF0A141E);
    ck_u("gfx.untouched pixels keep their alpha", px(dst, 3, 3), WHITE50);
    ck_st("gfx.delete", GdipDeleteGraphics(g), Ok);

    /* disposing the bitmap while a Graphics uses it does not crash the Graphics */
    GpImage *tmp = mk(2, 2, PF_32ARGB);
    GpGraphics *gt;
    GdipGetImageGraphicsContext(tmp, &gt);
    ck_st("gfx.dispose with a graphics alive", GdipDisposeImage(tmp), Ok);
    ck_st("gfx.graphics survives", GdipGraphicsClear(gt, 0xFF000000), Ok);
    GdipDeleteGraphics(gt);

    /* formats the Graphics cannot draw into */
    GpImage *ix = mk(4, 4, PF_8BPP);
    ck_st("gfx.indexed bitmap", GdipGetImageGraphicsContext(ix, &g), OutOfMemory);
    GdipDisposeImage(ix);
    ix = mk(4, 4, PF_1BPP);
    ck_st("gfx.1bpp bitmap", GdipGetImageGraphicsContext(ix, &g), OutOfMemory);
    GdipDisposeImage(ix);
    ck_st("gfx.NULL image", GdipGetImageGraphicsContext(NULL, &g), InvalidParameter);

    /* drawing into other pixel formats */
    static const int fmts[] = {PF_24, PF_32RGB, PF_565, PF_555, PF_32PARGB, PF_48, PF_64ARGB};
    char n[64];
    for (unsigned i = 0; i < sizeof fmts / sizeof *fmts; i++) {
        GpImage *d = mk(4, 4, fmts[i]);
        GpGraphics *gg;
        GdipGetImageGraphicsContext(d, &gg);
        GdipSetInterpolationMode(gg, 5);
        GdipDrawImageRectI(gg, src, 0, 0, 4, 4);
        snprintf(n, sizeof n, "gfx.format %08x opaque red", fmts[i]);
        ck_u(n, px(d, 0, 0), RED);
        snprintf(n, sizeof n, "gfx.format %08x blue", fmts[i]);
        ck_u(n, px(d, 0, 3), BLUE);
        GdipDeleteGraphics(gg);
        GdipDisposeImage(d);
    }

    /* a bitmap from a Graphics */
    GpImage *fg = NULL;
    GpGraphics *g3;
    GdipGetImageGraphicsContext(src, &g3);
    ck_st("fromgraphics", GdipCreateBitmapFromGraphics(5, 3, g3, &fg), Ok);
    int f = 0;
    UINT w;
    GdipGetImagePixelFormat(fg, &f);
    GdipGetImageWidth(fg, &w);
    ck("fromgraphics.format and size", (unsigned)f == PF_32PARGB && w == 5);
    GdipDisposeImage(fg);
    ck_st("fromgraphics.bad size", GdipCreateBitmapFromGraphics(0, 3, g3, &fg), InvalidParameter);
    ck_st("fromgraphics.NULL graphics", GdipCreateBitmapFromGraphics(2, 3, NULL, &fg), InvalidParameter);
    GdipDeleteGraphics(g3);
    GdipDisposeImage(src);
    GdipDisposeImage(dst);
}

/* ---- decoding files and streams ------------------------------------------------------------------------------- */
static unsigned char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *d = malloc((size_t)n + 1);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *len = (size_t)n;
    return d;
}

static IStream *stream_of(const void *data, size_t len)
{
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, len ? len : 1);
    void *p = h ? GlobalLock(h) : NULL;
    if (!p)
        return NULL;
    memcpy(p, data, len);
    GlobalUnlock(h);
    IStream *s = NULL;
    if (CreateStreamOnHGlobal(h, TRUE, &s) != S_OK)
        return NULL;
    return s;
}

static WCHAR *wide(const char *s)
{
    static WCHAR buf[4][260];
    static int k;
    WCHAR *w = buf[k++ & 3];
    int i = 0;
    for (; s[i]; i++)
        w[i] = (unsigned char)s[i];
    w[i] = 0;
    return w;
}

/* loads `path` both ways and runs `check(name, image)` on each result */
typedef void (*check_fn)(const char *name, GpImage *im);

static void load_both(const char *tag, const char *path, check_fn check)
{
    char n[128];
    GpImage *im = NULL;
    snprintf(n, sizeof n, "load.%s file", tag);
    Status st = GdipCreateBitmapFromFile(wide(path), &im);
    ck_st(n, st, Ok);
    if (st == Ok) {
        snprintf(n, sizeof n, "load.%s file", tag);
        check(n, im);
        GdipDisposeImage(im);
    }
    im = NULL;
    snprintf(n, sizeof n, "load.%s LoadImageFromFile", tag);
    st = GdipLoadImageFromFile(wide(path), &im);
    ck_st(n, st, Ok);
    if (st == Ok)
        GdipDisposeImage(im);

    size_t len = 0;
    unsigned char *data = slurp(path, &len);
    if (!data) {
        ck("load fixture readable", 0);
        return;
    }
    IStream *s = stream_of(data, len);
    im = NULL;
    snprintf(n, sizeof n, "load.%s stream", tag);
    st = GdipCreateBitmapFromStream(s, &im);
    ck_st(n, st, Ok);
    if (st == Ok) {
        /* the image keeps a reference to the stream until it is disposed */
        ULONG left = s->lpVtbl->Release(s);
        snprintf(n, sizeof n, "load.%s stream is held by the image", tag);
        ck(n, left == 1);
        snprintf(n, sizeof n, "load.%s stream", tag);
        check(n, im);
        GdipDisposeImage(im); /* releases the last reference: the stream is gone */
    } else {
        s->lpVtbl->Release(s);
    }
    /* the same stream read twice from the start */
    s = stream_of(data, len);
    im = NULL;
    snprintf(n, sizeof n, "load.%s LoadImageFromStream", tag);
    ck_st(n, GdipLoadImageFromStream(s, &im), Ok);
    if (im)
        GdipDisposeImage(im);
    s->lpVtbl->Release(s);
    /* a stream positioned after leading bytes decodes from there */
    unsigned char *pad = malloc(len + 7);
    memset(pad, 0x55, 7);
    memcpy(pad + 7, data, len);
    s = stream_of(pad, len + 7);
    LARGE_INTEGER seek = {{7, 0}};
    s->lpVtbl->Seek(s, seek, STREAM_SEEK_SET, NULL);
    im = NULL;
    snprintf(n, sizeof n, "load.%s stream from the current position", tag);
    ck_st(n, GdipCreateBitmapFromStream(s, &im), Ok);
    if (im)
        GdipDisposeImage(im);
    s->lpVtbl->Release(s);
    free(pad);
    free(data);
}

static const ARGB rgba_px[3][4] = {
    {0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0x80FFFFFF},
    {0xFF0A141E, 0xFFFFFF00, 0xFF00FFFF, 0xFFFF00FF},
    {0xFF000000, 0xFF404040, 0xFF808080, 0xFFFFFFFF}};

static void check_rgba(const char *name, GpImage *im)
{
    char n[160];
    UINT w = 0, h = 0, fl = 0;
    int f = 0;
    GUID g;
    GdipGetImageWidth(im, &w);
    GdipGetImageHeight(im, &h);
    GdipGetImagePixelFormat(im, &f);
    GdipGetImageRawFormat(im, &g);
    GdipGetImageFlags(im, &fl);
    snprintf(n, sizeof n, "%s: 4x3", name);
    ck(n, w == 4 && h == 3);
    snprintf(n, sizeof n, "%s: format 32bppARGB", name);
    ck_u(n, (unsigned)f, PF_32ARGB);
    snprintf(n, sizeof n, "%s: raw format PNG", name);
    ck(n, g.Data1 == 0xB96B3CAFu);
    snprintf(n, sizeof n, "%s: flags have alpha, translucent, read-only", name);
    ck_u(n, fl & 0x10006, 0x10006);
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 4; x++) {
            snprintf(n, sizeof n, "%s: pixel (%d,%d)", name, x, y);
            ck_u(n, px(im, x, y), rgba_px[y][x]);
        }
}

static void check_rgb_png(const char *name, GpImage *im)
{
    char n[160];
    int f = 0;
    UINT fl = 0;
    GdipGetImagePixelFormat(im, &f);
    GdipGetImageFlags(im, &fl);
    snprintf(n, sizeof n, "%s: format 24bppRGB", name);
    ck_u(n, (unsigned)f, PF_24);
    snprintf(n, sizeof n, "%s: no alpha flag", name);
    ck_u(n, fl & 0x2, 0);
    snprintf(n, sizeof n, "%s: pixel (0,0)", name);
    ck_u(n, px(im, 0, 0), 0xFFFF0000);
    snprintf(n, sizeof n, "%s: translucent source pixel is opaque", name);
    ck_u(n, px(im, 3, 0) >> 24, 0xFF);
    snprintf(n, sizeof n, "%s: pixel (1,1)", name);
    ck_u(n, px(im, 1, 1), 0xFFFFFF00);
}

static void check_bmp(const char *name, GpImage *im)
{
    char n[160];
    int f = 0;
    GUID g;
    UINT w = 0, h = 0;
    GdipGetImagePixelFormat(im, &f);
    GdipGetImageRawFormat(im, &g);
    GdipGetImageWidth(im, &w);
    GdipGetImageHeight(im, &h);
    snprintf(n, sizeof n, "%s: 4x3 24bppRGB", name);
    ck(n, w == 4 && h == 3 && (unsigned)f == PF_24);
    snprintf(n, sizeof n, "%s: raw format BMP", name);
    ck(n, g.Data1 == 0xB96B3CABu);
    snprintf(n, sizeof n, "%s: bottom-up rows are flipped (0,0)", name);
    ck_u(n, px(im, 0, 0), 0xFFFF0000);
    snprintf(n, sizeof n, "%s: last row (3,2)", name);
    ck_u(n, px(im, 3, 2), 0xFFFFFFFF);
    snprintf(n, sizeof n, "%s: pixel (2,1)", name);
    ck_u(n, px(im, 2, 1), 0xFF00FFFF);
}

static void check_jpeg(const char *name, GpImage *im)
{
    char n[160];
    int f = 0;
    GUID g;
    UINT w = 0, h = 0, fl = 0;
    GdipGetImagePixelFormat(im, &f);
    GdipGetImageRawFormat(im, &g);
    GdipGetImageWidth(im, &w);
    GdipGetImageHeight(im, &h);
    GdipGetImageFlags(im, &fl);
    snprintf(n, sizeof n, "%s: 16x16 24bppRGB", name);
    ck(n, w == 16 && h == 16 && (unsigned)f == PF_24);
    snprintf(n, sizeof n, "%s: raw format JPEG", name);
    ck(n, g.Data1 == 0xB96B3CAEu);
    snprintf(n, sizeof n, "%s: ColorSpaceRGB, no alpha", name);
    ck_u(n, fl & 0x12, 0x10);
    snprintf(n, sizeof n, "%s: flat color (3,3)", name);
    ck_near(n, px(im, 3, 3), 0xFFC83232, 6);
    snprintf(n, sizeof n, "%s: flat color (12,9)", name);
    ck_near(n, px(im, 12, 9), 0xFFC83232, 6);
}

static void check_ico(const char *name, GpImage *im)
{
    char n[160];
    int f = 0;
    GUID g;
    UINT w = 0, h = 0;
    GdipGetImagePixelFormat(im, &f);
    GdipGetImageRawFormat(im, &g);
    GdipGetImageWidth(im, &w);
    GdipGetImageHeight(im, &h);
    snprintf(n, sizeof n, "%s: 16x16", name);
    ck(n, w == 16 && h == 16);
    snprintf(n, sizeof n, "%s: raw format Icon", name);
    ck(n, g.Data1 == 0xB96B3CB5u);
    snprintf(n, sizeof n, "%s: opaque red half", name);
    ck_u(n, px(im, 2, 5), 0xFFFF0000);
    snprintf(n, sizeof n, "%s: transparent half", name);
    ck_u(n, px(im, 13, 5) >> 24, 0);
}

static void test_gif(void)
{
    GpImage *im = NULL;
    Status st = GdipCreateBitmapFromFile(wide("fx_anim.gif"), &im);
    ck_st("load.gif file", st, Ok);
    if (st != Ok)
        return;
    UINT w, h, n1 = 0, fc = 0, pc = 0, sz = 0;
    int f = 0;
    GUID g, dim;
    GdipGetImageWidth(im, &w);
    GdipGetImageHeight(im, &h);
    GdipGetImagePixelFormat(im, &f);
    GdipGetImageRawFormat(im, &g);
    ck("load.gif 4x3", w == 4 && h == 3);
    ck_u("load.gif format is 8bppIndexed", (unsigned)f, PF_8BPP);
    ck("load.gif raw format GIF", g.Data1 == 0xB96B3CB0u);
    GdipImageGetFrameDimensionsCount(im, &n1);
    ck("load.gif one frame dimension", n1 == 1);
    GdipImageGetFrameDimensionsList(im, &dim, 1);
    ck("load.gif dimension is Time", dim.Data1 == 0x6aedbd6du);
    ck_st("load.gif frame count", GdipImageGetFrameCount(im, &dim, &fc), Ok);
    ck("load.gif 3 frames", fc == 3);
    ck_u("load.gif frame 0 red", px(im, 1, 1), 0xFFFF0000);
    ck_st("load.gif select frame 1", GdipImageSelectActiveFrame(im, &dim, 1), Ok);
    ck_u("load.gif frame 1 green", px(im, 1, 1), 0xFF00FF00);
    ck_st("load.gif select frame 2", GdipImageSelectActiveFrame(im, &dim, 2), Ok);
    ck_u("load.gif frame 2 blue", px(im, 3, 2), 0xFF0000FF);
    ck_st("load.gif select frame 3", GdipImageSelectActiveFrame(im, &dim, 3), InvalidParameter);
    ck_st("load.gif select with the Page dimension", GdipImageSelectActiveFrame(im, &(GUID){0x7462dc86u, 0x6180, 0x4c7e, {0x8e, 0x59, 0x85, 0x1b, 0x2a, 0x3f, 0x9f, 0xe6}}, 0), Win32Error);
    GdipImageSelectActiveFrame(im, &dim, 1);
    BmpData bd;
    RectI all = {0, 0, 4, 3};
    ck_st("load.gif lock frame as 8bpp", GdipBitmapLockBits(im, &all, 1, PF_8BPP, &bd), Ok);
    Pal256 pal;
    GdipGetImagePalette(im, &pal, 8 + 4 * 256);
    unsigned idx = ((unsigned char *)bd.Scan0)[0];
    ck("load.gif frame 1 indices point at green", idx < pal.Count && pal.Entries[idx] == 0xFF00FF00);
    GdipBitmapUnlockBits(im, &bd);
    GdipGetPropertyCount(im, &pc);
    ck("load.gif two properties", pc == 2);
    UINT ids[2] = {0, 0};
    ck_st("load.gif property ids", GdipGetPropertyIdList(im, 2, ids), Ok);
    ck("load.gif property ids are 0x5100 and 0x5101", ids[0] == 0x5100 && ids[1] == 0x5101);
    ck_st("load.gif property id list wrong count", GdipGetPropertyIdList(im, 1, ids), InvalidParameter);
    ck_st("load.gif delay size", GdipGetPropertyItemSize(im, 0x5100, &sz), Ok);
    ck("load.gif delay size is header + 3 longs", sz == sizeof(PropItem) + 12);
    PropItem *it = malloc(sz);
    ck_st("load.gif delay item", GdipGetPropertyItem(im, 0x5100, sz, it), Ok);
    unsigned *dl = it->value;
    ck("load.gif delay type is long, length 12", it->type == 4 && it->length == 12 && it->id == 0x5100);
    ck("load.gif delays 10 20 30", dl[0] == 10 && dl[1] == 20 && dl[2] == 30);
    ck_st("load.gif delay item with the wrong size", GdipGetPropertyItem(im, 0x5100, sz - 1, it), InvalidParameter);
    free(it);
    ck_st("load.gif loop count size", GdipGetPropertyItemSize(im, 0x5101, &sz), Ok);
    it = malloc(sz);
    ck_st("load.gif loop count item", GdipGetPropertyItem(im, 0x5101, sz, it), Ok);
    ck("load.gif loop forever", it->type == 3 && it->length == 2 && *(unsigned short *)it->value == 0);
    free(it);
    ck_st("load.gif unknown property", GdipGetPropertyItemSize(im, 0x1234, &sz), PropertyNotFound);
    ck_st("load.gif select frame 0 again", GdipImageSelectActiveFrame(im, &dim, 0), Ok);
    ck_u("load.gif frame 0 is red again", px(im, 1, 1), 0xFFFF0000);
    GdipImageSelectActiveFrame(im, &dim, 1);
    /* a clone keeps the animation */
    GpImage *cl = NULL;
    ck_st("load.gif clone", GdipCloneImage(im, &cl), Ok);
    GdipImageGetFrameCount(cl, &dim, &fc);
    ck("load.gif clone has 3 frames", fc == 3);
    ck_u("load.gif clone keeps the active frame", px(cl, 0, 0), 0xFF00FF00);
    GdipImageSelectActiveFrame(cl, &dim, 2);
    ck_u("load.gif clone selects frames on its own", px(im, 0, 0), 0xFF00FF00);
    ck_u("load.gif clone's other frame", px(cl, 0, 0), 0xFF0000FF);
    GdipImageSelectActiveFrame(im, &dim, 0);
    GdipDisposeImage(cl);
    /* turning an animation turns every frame */
    ck_st("load.gif rotate", GdipImageRotateFlip(im, 1), Ok);
    GdipGetImageWidth(im, &w);
    GdipGetImageHeight(im, &h);
    ck("load.gif rotated size 3x4", w == 3 && h == 4);
    GdipImageSelectActiveFrame(im, &dim, 2);
    GdipGetImageWidth(im, &w);
    ck("load.gif rotated frame keeps the size", w == 3);
    ck_u("load.gif rotated frame 2 is blue", px(im, 2, 3), 0xFF0000FF);
    GdipImageSelectActiveFrame(im, &dim, 0);
    ck_u("load.gif rotated frame 0 is red", px(im, 0, 0), 0xFFFF0000);
    GdipDisposeImage(im);

    /* an animation without a loop extension plays once: no PropertyTagLoopCount */
    im = NULL;
    st = GdipCreateBitmapFromFile(wide("fx_once.gif"), &im);
    ck_st("load.gif once file", st, Ok);
    if (st != Ok)
        return;
    pc = 0;
    GdipGetPropertyCount(im, &pc);
    ck("load.gif once has only the frame delay property", pc == 1);
    UINT ids1[1] = {0}, tot = 0, num = 0;
    ck_st("load.gif once property id", GdipGetPropertyIdList(im, 1, ids1), Ok);
    ck("load.gif once property id is 0x5100", ids1[0] == 0x5100);
    ck_st("load.gif once has no loop count", GdipGetPropertyItemSize(im, 0x5101, &sz), PropertyNotFound);
    ck_st("load.gif once property size", GdipGetPropertySize(im, &tot, &num), Ok);
    ck("load.gif once property size is one item + 2 longs", num == 1 && tot == sizeof(PropItem) + 8);
    PropItem *items = malloc(tot);
    ck_st("load.gif once all items", GdipGetAllPropertyItems(im, tot, num, items), Ok);
    ck("load.gif once all items is the delay", items->id == 0x5100 && items->length == 8);
    free(items);
    GdipDisposeImage(im);
}

static void test_corrupt(void)
{
    static const char *names[] = {"fx_rgba.png", "fx_24.bmp", "fx_flat.jpg", "fx_anim.gif", "fx_icon.ico"};
    char n[128];
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++) {
        size_t len = 0;
        unsigned char *d = slurp(names[i], &len);
        if (!d)
            continue;
        GpImage *im = NULL;
        IStream *s = stream_of(d, len * 2 / 5);
        snprintf(n, sizeof n, "load.corrupt %s truncated stream is an error", names[i]);
        Status st = GdipCreateBitmapFromStream(s, &im);
        ck(n, st != Ok && im == NULL);
        if (st == Ok && im)
            GdipDisposeImage(im);
        s->lpVtbl->Release(s);
        /* file: truncated copy on disk */
        FILE *f = fopen("fx_trunc.bin", "wb");
        fwrite(d, 1, len * 2 / 5, f);
        fclose(f);
        im = NULL;
        snprintf(n, sizeof n, "load.corrupt %s truncated file is an error", names[i]);
        st = GdipCreateBitmapFromFile(wide("fx_trunc.bin"), &im);
        ck(n, st != Ok && im == NULL);
        if (st == Ok && im)
            GdipDisposeImage(im);
        /* garbage after a valid signature: must not crash (any status) */
        unsigned char *junk = malloc(len);
        memcpy(junk, d, len);
        for (size_t k = 16; k < len; k++)
            junk[k] = (unsigned char)(k * 131u + 7u);
        s = stream_of(junk, len);
        im = NULL;
        st = GdipCreateBitmapFromStream(s, &im);
        snprintf(n, sizeof n, "load.corrupt %s scrambled body does not crash", names[i]);
        ck(n, 1);
        if (st == Ok && im)
            GdipDisposeImage(im);
        s->lpVtbl->Release(s);
        free(junk);
        free(d);
    }
    GpImage *im = NULL;
    unsigned char text[] = "this is not an image file, just some text";
    IStream *s = stream_of(text, sizeof text);
    ck_st("load.stream of text", GdipCreateBitmapFromStream(s, &im), InvalidParameter);
    s->lpVtbl->Release(s);
    s = stream_of(text, 0);
    ck_st("load.empty stream", GdipCreateBitmapFromStream(s, &im), InvalidParameter);
    s->lpVtbl->Release(s);
    FILE *f = fopen("fx_text.bin", "wb");
    fwrite(text, 1, sizeof text, f);
    fclose(f);
    ck_st("load.file of text is OutOfMemory", GdipCreateBitmapFromFile(wide("fx_text.bin"), &im), OutOfMemory);
    ck_st("load.LoadImageFromFile of text is OutOfMemory", GdipLoadImageFromFile(wide("fx_text.bin"), &im), OutOfMemory);
    ck_st("load.ICM file", GdipCreateBitmapFromFileICM(wide("fx_rgba.png"), &im), Ok);
    if (im)
        GdipDisposeImage(im);
    ck_st("load.missing file", GdipCreateBitmapFromFile(wide("fx_does_not_exist.png"), &im), FileNotFound);
    ck_st("load.missing directory", GdipCreateBitmapFromFile(wide("no_such_dir\\x.png"), &im), FileNotFound);
    ck_st("load.NULL file name", GdipCreateBitmapFromFile(NULL, &im), InvalidParameter);
    ck_st("load.NULL file out", GdipCreateBitmapFromFile(wide("fx_text.bin"), NULL), InvalidParameter);
    ck_st("load.NULL stream", GdipCreateBitmapFromStream(NULL, &im), InvalidParameter);
    s = stream_of(text, sizeof text);
    ck_st("load.NULL stream out", GdipCreateBitmapFromStream(s, NULL), InvalidParameter);
    s->lpVtbl->Release(s);
    ck_st("load.directory as file", GdipCreateBitmapFromFile(wide("."), &im), AccessDenied);
}

static void test_dib_resource(void)
{
    /* a 2x2 24 bpp bottom-up DIB, header and bits apart */
    struct { BITMAPINFOHEADER h; } bi;
    memset(&bi, 0, sizeof bi);
    bi.h.biSize = sizeof bi.h;
    bi.h.biWidth = 2;
    bi.h.biHeight = 2;
    bi.h.biPlanes = 1;
    bi.h.biBitCount = 24;
    unsigned char bits[16] = {0, 0, 255, /* bottom-left red  */ 0, 255, 0, /* bottom-right green */ 0, 0,
                              255, 0, 0, 0, /* top-left blue */ 255, 255, 255, 0 /* top-right white */};
    /* rows are 8 bytes: bottom row first */
    unsigned char dib[16] = {0, 0, 255, 0, 255, 0, 0, 0, 255, 0, 0, 255, 255, 255, 0, 0};
    (void)bits;
    GpImage *im = NULL;
    Status st = GdipCreateBitmapFromGdiDib((BITMAPINFO *)&bi, dib, &im);
    ck_st("load.gdidib", st, Ok);
    if (st == Ok) {
        int f = 0;
        GdipGetImagePixelFormat(im, &f);
        ck_u("load.gdidib format", (unsigned)f, PF_24);
        ck_u("load.gdidib top-left is blue", px(im, 0, 0), 0xFF0000FF);
        ck_u("load.gdidib bottom-left is red", px(im, 0, 1), 0xFFFF0000);
        ck_u("load.gdidib bottom-right is green", px(im, 1, 1), 0xFF00FF00);
        GdipDisposeImage(im);
    }
    ck_st("gdidib.NULL info", GdipCreateBitmapFromGdiDib(NULL, dib, &im), InvalidParameter);
    ck_st("gdidib.NULL bits", GdipCreateBitmapFromGdiDib((BITMAPINFO *)&bi, NULL, &im), InvalidParameter);
    ck_st("gdidib.NULL out", GdipCreateBitmapFromGdiDib((BITMAPINFO *)&bi, dib, NULL), InvalidParameter);

#ifdef HAVE_RES
    st = GdipCreateBitmapFromResource(GetModuleHandleW(NULL), MAKEINTRESOURCEW(101), &im);
    ck_st("load.resource bitmap", st, Ok);
    if (st == Ok) {
        UINT w = 0, h = 0;
        GdipGetImageWidth(im, &w);
        GdipGetImageHeight(im, &h);
        ck("load.resource size 4x3", w == 4 && h == 3);
        ck_u("load.resource pixel (0,0)", px(im, 0, 0), 0xFFFF0000);
        GdipDisposeImage(im);
    }
    st = GdipCreateBitmapFromResource(GetModuleHandleW(NULL), L"PICTURE", &im);
    ck_st("load.resource bitmap by name", st, Ok);
    if (st == Ok)
        GdipDisposeImage(im);
    ck_st("load.resource missing", GdipCreateBitmapFromResource(GetModuleHandleW(NULL), MAKEINTRESOURCEW(999), &im), InvalidParameter);
#endif
    ck_st("load.resource NULL name", GdipCreateBitmapFromResource(GetModuleHandleW(NULL), NULL, &im), InvalidParameter);
}

int main(int argc, char **argv)
{
    int nofx = argc > 1 && !strcmp(argv[1], "nofx");
    test_before_startup();
    test_scan0_args();
    test_formats();
    test_external_memory();
    test_lockbits();
    test_clone_rotate();
    test_gdi_handles();
    test_draw_dc();
    test_draw_bitmap();
    test_dib_resource();
    if (!nofx) {
        load_both("png rgba", "fx_rgba.png", check_rgba);
        load_both("png rgb", "fx_rgb.png", check_rgb_png);
        load_both("bmp", "fx_24.bmp", check_bmp);
        load_both("jpeg", "fx_flat.jpg", check_jpeg);
        load_both("ico", "fx_icon.ico", check_ico);
        test_gif();
        test_corrupt();
    }
    GpImage *b = NULL;
    ck_st("shutdown: still running before the last token goes", GdipCreateBitmapFromScan0(1, 1, 0, PF_32ARGB, NULL, &b), Ok);
    if (b)
        GdipDisposeImage(b);
    GdiplusShutdown(token);
    ck_st("shutdown: not initialized after the last token", GdipCreateBitmapFromScan0(1, 1, 0, PF_32ARGB, NULL, &b), GdiplusNotInitialized);
    printf("gdiplus_probe: %d checks, fails=%d\n", checks, fails);
    return fails ? 1 : 0;
}
