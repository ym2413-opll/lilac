/*
 * aa_draw.c - Pure-C GDI+ Flat API anti-aliased vector drawing helpers.
 * Links against standard Windows gdiplus.lib (no external dependencies).
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include "aa_draw.h"

#pragma comment(lib, "gdiplus.lib")

/* Minimal pure-C GDI+ Flat API declarations */
typedef int GpStatus;
typedef uint32_t ARGB;
typedef void GpGraphics;
typedef void GpPen;
typedef void GpBrush;
typedef void GpSolidFill;
typedef void GpPath;

typedef struct GpPointF {
    float X;
    float Y;
} GpPointF;

typedef struct GdiplusStartupInputC {
    UINT32 GdiplusVersion;
    void  *DebugEventCallback;
    BOOL   SuppressBackgroundThread;
    BOOL   SuppressExternalCodecs;
} GdiplusStartupInputC;

#define GP_UNIT_WORLD           0
#define GP_FILL_ALTERNATE       0
#define GP_SMOOTHING_ANTIALIAS  4
#define GP_PIXEL_OFFSET_HQ      2
#define GP_LINECAP_ROUND        2
#define GP_LINEJOIN_ROUND       2

GpStatus WINAPI GdiplusStartup(ULONG_PTR *token, const GdiplusStartupInputC *input, void *output);
GpStatus WINAPI GdipCreateFromHDC(HDC hdc, GpGraphics **graphics);
GpStatus WINAPI GdipDeleteGraphics(GpGraphics *graphics);
GpStatus WINAPI GdipSetSmoothingMode(GpGraphics *graphics, int smoothingMode);
GpStatus WINAPI GdipSetPixelOffsetMode(GpGraphics *graphics, int pixelOffsetMode);
GpStatus WINAPI GdipCreatePen1(ARGB color, float width, int unit, GpPen **pen);
GpStatus WINAPI GdipDeletePen(GpPen *pen);
GpStatus WINAPI GdipSetPenStartCap(GpPen *pen, int startCap);
GpStatus WINAPI GdipSetPenEndCap(GpPen *pen, int endCap);
GpStatus WINAPI GdipSetPenLineJoin(GpPen *pen, int lineJoin);
GpStatus WINAPI GdipCreateSolidFill(ARGB color, GpSolidFill **brush);
GpStatus WINAPI GdipDeleteBrush(GpBrush *brush);
GpStatus WINAPI GdipDrawLine(GpGraphics *graphics, GpPen *pen, float x1, float y1, float x2, float y2);
GpStatus WINAPI GdipDrawLines(GpGraphics *graphics, GpPen *pen, const GpPointF *points, int count);
GpStatus WINAPI GdipDrawEllipse(GpGraphics *graphics, GpPen *pen, float x, float y, float width, float height);
GpStatus WINAPI GdipFillEllipse(GpGraphics *graphics, GpBrush *brush, float x, float y, float width, float height);
GpStatus WINAPI GdipFillPolygon(GpGraphics *graphics, GpBrush *brush, const GpPointF *points, int count, int fillMode);
GpStatus WINAPI GdipDrawPolygon(GpGraphics *graphics, GpPen *pen, const GpPointF *points, int count);
GpStatus WINAPI GdipFillRectangle(GpGraphics *graphics, GpBrush *brush, float x, float y, float width, float height);
GpStatus WINAPI GdipDrawRectangle(GpGraphics *graphics, GpPen *pen, float x, float y, float width, float height);
GpStatus WINAPI GdipCreatePath(int brushMode, GpPath **path);
GpStatus WINAPI GdipDeletePath(GpPath *path);
GpStatus WINAPI GdipAddPathArc(GpPath *path, float x, float y, float width, float height, float startAngle, float sweepAngle);
GpStatus WINAPI GdipClosePathFigure(GpPath *path);
GpStatus WINAPI GdipFillPath(GpGraphics *graphics, GpBrush *brush, GpPath *path);
GpStatus WINAPI GdipDrawPath(GpGraphics *graphics, GpPen *pen, GpPath *path);

static volatile LONG g_gdipInited = 0;
static ULONG_PTR g_gdipToken = 0;

static int aa_ensure_init(void)
{
    if (InterlockedCompareExchange(&g_gdipInited, 0, 0) == 2) return 1;
    if (InterlockedCompareExchange(&g_gdipInited, 1, 0) == 0) {
        GdiplusStartupInputC in;
        in.GdiplusVersion = 1;
        in.DebugEventCallback = NULL;
        in.SuppressBackgroundThread = FALSE;
        in.SuppressExternalCodecs = FALSE;
        if (GdiplusStartup(&g_gdipToken, &in, NULL) == 0) {
            InterlockedExchange(&g_gdipInited, 2);
            return 1;
        }
        InterlockedExchange(&g_gdipInited, 0);
        return 0;
    }
    while (InterlockedCompareExchange(&g_gdipInited, 0, 0) == 1) {
        Sleep(0);
    }
    return InterlockedCompareExchange(&g_gdipInited, 0, 0) == 2;
}

static ARGB argb_from_rgb(uint32_t rgb)
{
    return 0xFF000000u | (rgb & 0x00FFFFFFu);
}

int aa_begin(AaCtx *ctx, HDC hdc)
{
    GpGraphics *g = NULL;
    if (!ctx || !hdc) return 0;
    ctx->graphics = NULL;
    if (!aa_ensure_init()) return 0;
    if (GdipCreateFromHDC(hdc, &g) != 0 || !g) return 0;
    GdipSetSmoothingMode(g, GP_SMOOTHING_ANTIALIAS);
    GdipSetPixelOffsetMode(g, GP_PIXEL_OFFSET_HQ);
    ctx->graphics = g;
    return 1;
}

void aa_end(AaCtx *ctx)
{
    if (ctx && ctx->graphics) {
        GdipDeleteGraphics((GpGraphics *)ctx->graphics);
        ctx->graphics = NULL;
    }
}

static GpPath *make_round_rect_path(float x, float y, float w, float h, float r)
{
    GpPath *path = NULL;
    float d;
    if (w <= 0.0f || h <= 0.0f) return NULL;
    if (r < 0.0f) r = 0.0f;
    if (r > w * 0.5f) r = w * 0.5f;
    if (r > h * 0.5f) r = h * 0.5f;
    d = r * 2.0f;
    if (GdipCreatePath(GP_FILL_ALTERNATE, &path) != 0 || !path) return NULL;
    GdipAddPathArc(path, x, y, d, d, 180.0f, 90.0f);
    GdipAddPathArc(path, x + w - d, y, d, d, 270.0f, 90.0f);
    GdipAddPathArc(path, x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    GdipAddPathArc(path, x, y + h - d, d, d, 90.0f, 90.0f);
    GdipClosePathFigure(path);
    return path;
}

void aa_fill_round_rect(AaCtx *ctx, float x, float y, float w, float h, float r, uint32_t rgb)
{
    GpSolidFill *br = NULL;
    if (!ctx || !ctx->graphics || w <= 0.0f || h <= 0.0f) return;
    if (GdipCreateSolidFill(argb_from_rgb(rgb), &br) != 0 || !br) return;
    if (r > 0.5f) {
        GpPath *path = make_round_rect_path(x, y, w, h, r);
        if (path) {
            GdipFillPath((GpGraphics *)ctx->graphics, br, path);
            GdipDeletePath(path);
        }
    } else {
        GdipFillRectangle((GpGraphics *)ctx->graphics, br, x, y, w, h);
    }
    GdipDeleteBrush(br);
}

void aa_stroke_round_rect(AaCtx *ctx, float x, float y, float w, float h, float r, float lw, uint32_t rgb)
{
    GpPen *pen = NULL;
    if (!ctx || !ctx->graphics || w <= 0.0f || h <= 0.0f) return;
    if (lw < 0.75f) lw = 0.75f;
    if (GdipCreatePen1(argb_from_rgb(rgb), lw, GP_UNIT_WORLD, &pen) != 0 || !pen) return;
    GdipSetPenLineJoin(pen, GP_LINEJOIN_ROUND);
    if (r > 0.5f) {
        GpPath *path = make_round_rect_path(x, y, w, h, r);
        if (path) {
            GdipDrawPath((GpGraphics *)ctx->graphics, pen, path);
            GdipDeletePath(path);
        }
    } else {
        GdipDrawRectangle((GpGraphics *)ctx->graphics, pen, x, y, w, h);
    }
    GdipDeletePen(pen);
}

void aa_draw_line(AaCtx *ctx, float x1, float y1, float x2, float y2, float lw, uint32_t rgb)
{
    GpPen *pen = NULL;
    if (!ctx || !ctx->graphics) return;
    if (lw < 0.75f) lw = 0.75f;
    if (GdipCreatePen1(argb_from_rgb(rgb), lw, GP_UNIT_WORLD, &pen) != 0 || !pen) return;
    GdipSetPenStartCap(pen, GP_LINECAP_ROUND);
    GdipSetPenEndCap(pen, GP_LINECAP_ROUND);
    GdipDrawLine((GpGraphics *)ctx->graphics, pen, x1, y1, x2, y2);
    GdipDeletePen(pen);
}

void aa_fill_ellipse(AaCtx *ctx, float x, float y, float w, float h, uint32_t rgb)
{
    GpSolidFill *br = NULL;
    if (!ctx || !ctx->graphics || w <= 0.0f || h <= 0.0f) return;
    if (GdipCreateSolidFill(argb_from_rgb(rgb), &br) != 0 || !br) return;
    GdipFillEllipse((GpGraphics *)ctx->graphics, br, x, y, w, h);
    GdipDeleteBrush(br);
}

void aa_stroke_ellipse(AaCtx *ctx, float x, float y, float w, float h, float lw, uint32_t rgb)
{
    GpPen *pen = NULL;
    if (!ctx || !ctx->graphics || w <= 0.0f || h <= 0.0f) return;
    if (lw < 0.75f) lw = 0.75f;
    if (GdipCreatePen1(argb_from_rgb(rgb), lw, GP_UNIT_WORLD, &pen) != 0 || !pen) return;
    GdipDrawEllipse((GpGraphics *)ctx->graphics, pen, x, y, w, h);
    GdipDeletePen(pen);
}

static GpPointF *to_gp_points(const float *xy, int npts, GpPointF *stackBuf, int stackCap)
{
    GpPointF *pts = (npts <= stackCap) ? stackBuf : (GpPointF *)malloc((size_t)npts * sizeof(GpPointF));
    int i;
    if (!pts) return NULL;
    for (i = 0; i < npts; i++) {
        pts[i].X = xy[i * 2];
        pts[i].Y = xy[i * 2 + 1];
    }
    return pts;
}

void aa_fill_poly(AaCtx *ctx, const float *xy, int npts, uint32_t rgb)
{
    GpPointF stackPts[16];
    GpPointF *pts;
    GpSolidFill *br = NULL;
    if (!ctx || !ctx->graphics || !xy || npts < 3) return;
    pts = to_gp_points(xy, npts, stackPts, 16);
    if (!pts) return;
    if (GdipCreateSolidFill(argb_from_rgb(rgb), &br) == 0 && br) {
        GdipFillPolygon((GpGraphics *)ctx->graphics, br, pts, npts, GP_FILL_ALTERNATE);
        GdipDeleteBrush(br);
    }
    if (pts != stackPts) free(pts);
}

void aa_stroke_poly(AaCtx *ctx, const float *xy, int npts, float lw, uint32_t rgb)
{
    GpPointF stackPts[16];
    GpPointF *pts;
    GpPen *pen = NULL;
    if (!ctx || !ctx->graphics || !xy || npts < 3) return;
    if (lw < 0.75f) lw = 0.75f;
    pts = to_gp_points(xy, npts, stackPts, 16);
    if (!pts) return;
    if (GdipCreatePen1(argb_from_rgb(rgb), lw, GP_UNIT_WORLD, &pen) == 0 && pen) {
        GdipSetPenLineJoin(pen, GP_LINEJOIN_ROUND);
        GdipDrawPolygon((GpGraphics *)ctx->graphics, pen, pts, npts);
        GdipDeletePen(pen);
    }
    if (pts != stackPts) free(pts);
}

void aa_draw_polyline(AaCtx *ctx, const float *xy, int npts, float lw, uint32_t rgb)
{
    GpPointF stackPts[16];
    GpPointF *pts;
    GpPen *pen = NULL;
    if (!ctx || !ctx->graphics || !xy || npts < 2) return;
    if (lw < 0.75f) lw = 0.75f;
    pts = to_gp_points(xy, npts, stackPts, 16);
    if (!pts) return;
    if (GdipCreatePen1(argb_from_rgb(rgb), lw, GP_UNIT_WORLD, &pen) == 0 && pen) {
        GdipSetPenStartCap(pen, GP_LINECAP_ROUND);
        GdipSetPenEndCap(pen, GP_LINECAP_ROUND);
        GdipSetPenLineJoin(pen, GP_LINEJOIN_ROUND);
        GdipDrawLines((GpGraphics *)ctx->graphics, pen, pts, npts);
        GdipDeletePen(pen);
    }
    if (pts != stackPts) free(pts);
}
