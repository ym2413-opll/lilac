/*
 * mermaid.h - Pure-C Mermaid diagram parser, 2D layout engine, and display-list emitter.
 *
 * Renders Mermaid fenced code blocks natively using an achromatic (monochrome) palette
 * derived from the document's light/dark theme. Zero external dependencies; UTF-8 input.
 */
#ifndef MV_MERMAID_H
#define MV_MERMAID_H

#include "util.h"
#include "layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MermaidTheme {
    uint32_t canvasBg;      /* outer diagram background */
    uint32_t canvasBorder;  /* outer diagram border */
    uint32_t nodeBg;        /* primary node fill */
    uint32_t nodeAltBg;     /* secondary fill (subgraph, class header, note) */
    uint32_t nodeBorder;    /* node outline */
    uint32_t text;          /* primary label text */
    uint32_t mutedText;     /* secondary label / edge label text */
    uint32_t edge;          /* connector line and arrowhead */
    uint32_t subtleLine;    /* lifeline, divider, dashed group border */
    uint32_t labelBg;       /* edge label pill background */
    uint32_t ramp[6];       /* monochrome grayscale ramp for pie/chart bars */
} MermaidTheme;

typedef struct MermaidDiagram {
    float width;
    float height;
    void *primHead;
    void *primTail;
} MermaidDiagram;

/* Populate an achromatic MermaidTheme matching the document light (dark=0) or dark (dark=1) theme. */
void mermaid_theme_init(MermaidTheme *th, int dark);

/* Parse and lay out a UTF-8 Mermaid diagram into arena, fitting within maxWidth.
 * Returns NULL if the input is empty or uses an unsupported diagram type (caller falls back to code block). */
MermaidDiagram *mermaid_layout(Arena *arena, const char *src, int len,
                               float maxWidth, float baseSize, const MermaidTheme *th);

/* Emit a positioned MermaidDiagram into Layout L at top-left (x, y) on the given page. */
void mermaid_emit(const MermaidDiagram *diag, Layout *L, int page, float x, float y);

/* Serialize a MermaidDiagram as a standalone UTF-8 vector SVG document. */
void mermaid_write_svg(const MermaidDiagram *diag, Buf *svg);

#ifdef __cplusplus
}
#endif
#endif
