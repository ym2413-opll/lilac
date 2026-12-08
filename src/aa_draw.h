/*
 * aa_draw.h - Pure-C GDI+ Flat API anti-aliased vector drawing helpers.
 * Used by viewer (main.c) and PNG exporter (png.c) for smooth shapes, lines, circles, and polygons.
 */
#ifndef MV_AA_DRAW_H
#define MV_AA_DRAW_H

#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AaCtx {
    void *graphics; /* GpGraphics* */
} AaCtx;

/* Ensure GDI+ is initialized and begin anti-aliased drawing on hdc.
 * Always call aa_end() before issuing raw GDI calls (e.g. ExtTextOutW / StretchDIBits) on the same hdc. */
int  aa_begin(AaCtx *ctx, HDC hdc);
void aa_end(AaCtx *ctx);

void aa_fill_round_rect(AaCtx *ctx, float x, float y, float w, float h, float r, uint32_t rgb);
void aa_stroke_round_rect(AaCtx *ctx, float x, float y, float w, float h, float r, float lw, uint32_t rgb);
void aa_draw_line(AaCtx *ctx, float x1, float y1, float x2, float y2, float lw, uint32_t rgb);
void aa_fill_ellipse(AaCtx *ctx, float x, float y, float w, float h, uint32_t rgb);
void aa_stroke_ellipse(AaCtx *ctx, float x, float y, float w, float h, float lw, uint32_t rgb);
void aa_fill_poly(AaCtx *ctx, const float *xy, int npts, uint32_t rgb);
void aa_stroke_poly(AaCtx *ctx, const float *xy, int npts, float lw, uint32_t rgb);
void aa_draw_polyline(AaCtx *ctx, const float *xy, int npts, float lw, uint32_t rgb);

#ifdef __cplusplus
}
#endif
#endif
