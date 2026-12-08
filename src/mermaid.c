/*
 * mermaid.c - Pure-C Mermaid diagram parser, 2D layout engine, and display-list emitter.
 *
 * Supports:
 *   - flowchart / graph (TD, TB, BT, LR, RL; node shapes; solid/dotted/thick/bidir edges; subgraphs)
 *   - sequenceDiagram (participants/actors, messages, self-calls, activations, notes, loop/alt/opt)
 *   - stateDiagram / stateDiagram-v2 (start/end [*], states, transitions)
 *   - classDiagram (class boxes with attributes/methods, UML relationships)
 *   - pie (monochrome stacked proportion bar + breakdown bars & percentages)
 *
 * Monochrome palette derived from the document's light/dark theme.
 * Zero external dependencies. All internal strings are UTF-8.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <math.h>
#include <limits.h>
#include "mermaid.h"
#include "font.h"

#define MMD_MAX_NODES       128
#define MMD_MAX_EDGES       256
#define MMD_MAX_SUBGRAPHS    32
#define MMD_MAX_PARTS        32
#define MMD_MAX_SEQ_EVENTS  160
#define MMD_MAX_SEQ_BLOCKS   32
#define MMD_MAX_CLASSES      64
#define MMD_MAX_MEMBERS      24
#define MMD_MAX_PIE_ITEMS    32
#define MMD_MAX_LABEL_LEN   256

/* ========================================================================= */
/* 1. Monochrome Theme (aligned with document Light/Dark palette)            */
/* ========================================================================= */

void mermaid_theme_init(MermaidTheme *th, int dark)
{
    if (!th) return;
    if (dark) {
        th->canvasBg     = 0x161B22;
        th->canvasBorder = 0x30363D;
        th->nodeBg       = 0x1C2128;
        th->nodeAltBg    = 0x12161C;
        th->nodeBorder   = 0x8B949E;
        th->text         = 0xE6EDF3;
        th->mutedText    = 0x8D96A0;
        th->edge         = 0x9CA3AF;
        th->subtleLine   = 0x484F58;
        th->labelBg      = 0x161B22;
        th->ramp[0]      = 0xE6EDF3;
        th->ramp[1]      = 0xB1BAC4;
        th->ramp[2]      = 0x8B949E;
        th->ramp[3]      = 0x6E7681;
        th->ramp[4]      = 0x484F58;
        th->ramp[5]      = 0x30363D;
    } else {
        th->canvasBg     = 0xF8F9FA;
        th->canvasBorder = 0xD0D7DE;
        th->nodeBg       = 0xFFFFFF;
        th->nodeAltBg    = 0xF1F3F5;
        th->nodeBorder   = 0x4B5563;
        th->text         = 0x1F2328;
        th->mutedText    = 0x59636E;
        th->edge         = 0x4B5563;
        th->subtleLine   = 0x8C959F;
        th->labelBg      = 0xF8F9FA;
        th->ramp[0]      = 0x24292F;
        th->ramp[1]      = 0x4B5563;
        th->ramp[2]      = 0x6E7781;
        th->ramp[3]      = 0x8C959F;
        th->ramp[4]      = 0xAFB8C1;
        th->ramp[5]      = 0xD0D7DE;
    }
}

/* ========================================================================= */
/* 2. Internal Primitive List & Drawing Helpers                              */
/* ========================================================================= */

typedef enum MmdPrimType {
    MMP_FILL = 0,
    MMP_STROKE,
    MMP_LINE,
    MMP_DISC,
    MMP_CIRCLE,
    MMP_POLY_FILL,
    MMP_POLY_STROKE,
    MMP_TEXT
} MmdPrimType;

typedef struct MmdPrim {
    int      type;
    int      layer;
    float    x, y, w, h;
    float    lw;
    float    radius;
    uint32_t color;
    float    size;
    int      bold;
    int      italic;
    int      centered;
    float    maxW;
    char    *text;
    float   *pts;
    int      npts;
    struct MmdPrim *next;
} MmdPrim;

static MermaidDiagram *mmd_new(Arena *a)
{
    return (MermaidDiagram *)arena_alloc(a, sizeof(MermaidDiagram));
}

static MmdPrim *mmd_push(Arena *a, MermaidDiagram *d, int type, int layer)
{
    MmdPrim *p = (MmdPrim *)arena_alloc(a, sizeof(MmdPrim));
    p->type = type;
    p->layer = layer;
    if (!d->primHead) d->primHead = p;
    else ((MmdPrim *)d->primTail)->next = p;
    d->primTail = p;
    return p;
}

static void mmd_fill(Arena *a, MermaidDiagram *d, int layer,
                     float x, float y, float w, float h, float radius, uint32_t col)
{
    MmdPrim *p = mmd_push(a, d, MMP_FILL, layer);
    p->x = x; p->y = y; p->w = w; p->h = h; p->radius = radius; p->color = col;
}

static void mmd_stroke(Arena *a, MermaidDiagram *d, int layer,
                       float x, float y, float w, float h, float radius, float lw, uint32_t col)
{
    MmdPrim *p = mmd_push(a, d, MMP_STROKE, layer);
    p->x = x; p->y = y; p->w = w; p->h = h; p->radius = radius; p->lw = lw; p->color = col;
}

static void mmd_line(Arena *a, MermaidDiagram *d, int layer,
                     float x1, float y1, float x2, float y2, float lw, uint32_t col)
{
    MmdPrim *p = mmd_push(a, d, MMP_LINE, layer);
    p->x = x1; p->y = y1; p->w = x2 - x1; p->h = y2 - y1; p->lw = lw; p->color = col;
}

static void mmd_disc(Arena *a, MermaidDiagram *d, int layer,
                     float x, float y, float w, float h, uint32_t col)
{
    MmdPrim *p = mmd_push(a, d, MMP_DISC, layer);
    p->x = x; p->y = y; p->w = w; p->h = h; p->color = col;
}

static void mmd_circle(Arena *a, MermaidDiagram *d, int layer,
                       float x, float y, float w, float h, float lw, uint32_t col)
{
    MmdPrim *p = mmd_push(a, d, MMP_CIRCLE, layer);
    p->x = x; p->y = y; p->w = w; p->h = h; p->lw = lw; p->color = col;
}

static void mmd_poly(Arena *a, MermaidDiagram *d, int layer, int stroke,
                     const float *xy, int npts, float lw, uint32_t col)
{
    MmdPrim *p;
    if (!xy || npts < 3) return;
    p = mmd_push(a, d, stroke ? MMP_POLY_STROKE : MMP_POLY_FILL, layer);
    p->pts = (float *)arena_alloc(a, (size_t)npts * 2u * sizeof(float));
    memcpy(p->pts, xy, (size_t)npts * 2u * sizeof(float));
    p->npts = npts;
    p->lw = lw;
    p->color = col;
}

static void mmd_dashed_line(Arena *a, MermaidDiagram *d, int layer,
                            float x1, float y1, float x2, float y2,
                            float lw, float dashLen, float gapLen, uint32_t col)
{
    float dx = x2 - x1, dy = y2 - y1;
    float dist = sqrtf(dx * dx + dy * dy);
    float pos = 0.0f;
    float step = dashLen + gapLen;
    if (dist < 0.5f || step <= 0.0f) return;
    /* Cap emitted dash segments per line to 256 to prevent primitive amplification */
    if (dist / step > 256.0f) {
        float mul = (dist / 256.0f) / step;
        dashLen *= mul;
        gapLen *= mul;
        step = dashLen + gapLen;
    }
    while (pos < dist) {
        float end = pos + dashLen;
        if (end > dist) end = dist;
        mmd_line(a, d, layer,
                 x1 + dx * (pos / dist), y1 + dy * (pos / dist),
                 x1 + dx * (end / dist), y1 + dy * (end / dist),
                 lw, col);
        pos += step;
    }
}

static void mmd_dashed_rect(Arena *a, MermaidDiagram *d, int layer,
                            float x, float y, float w, float h, float lw, uint32_t col)
{
    mmd_dashed_line(a, d, layer, x, y, x + w, y, lw, 5.0f, 3.5f, col);
    mmd_dashed_line(a, d, layer, x + w, y, x + w, y + h, lw, 5.0f, 3.5f, col);
    mmd_dashed_line(a, d, layer, x + w, y + h, x, y + h, lw, 5.0f, 3.5f, col);
    mmd_dashed_line(a, d, layer, x, y + h, x, y, lw, 5.0f, 3.5f, col);
}

static void mmd_arrow_head(Arena *a, MermaidDiagram *d, int layer,
                           float x1, float y1, float x2, float y2,
                           float headLen, float lw, uint32_t col)
{
    float dx = x2 - x1, dy = y2 - y1;
    float dist = sqrtf(dx * dx + dy * dy);
    float ux, uy, px, py;
    float bx, by;
    float tri[6];
    (void)lw;
    if (dist < 0.5f) return;
    ux = dx / dist;
    uy = dy / dist;
    px = -uy;
    py = ux;
    bx = x2 - ux * headLen;
    by = y2 - uy * headLen;
    tri[0] = x2;
    tri[1] = y2;
    tri[2] = bx + px * (headLen * 0.44f);
    tri[3] = by + py * (headLen * 0.44f);
    tri[4] = bx - px * (headLen * 0.44f);
    tri[5] = by - py * (headLen * 0.44f);
    mmd_poly(a, d, layer, 0, tri, 3, 0.0f, col);
}

static void mmd_cross_end(Arena *a, MermaidDiagram *d, int layer,
                          float cx, float cy, float sz, float lw, uint32_t col)
{
    mmd_line(a, d, layer, cx - sz, cy - sz, cx + sz, cy + sz, lw, col);
    mmd_line(a, d, layer, cx - sz, cy + sz, cx + sz, cy - sz, lw, col);
}

static float mmd_snap_font(float size)
{
    float s = floorf(size + 0.5f);
    return (s < 10.0f) ? 10.0f : s;
}

static float mmd_glyph_adv(Font *f, int gid, uint32_t cp, float size)
{
    float adv = (f && f->upem > 0)
        ? ((float)font_adv(f, gid) * size / (float)f->upem)
        : (size * 0.55f);
    if (cp >= 0x20 && cp != ' ') {
        float ratio = size / 12.0f;
        adv += ((cp < 0x80) ? 0.30f : 0.15f) * ratio;
    }
    return adv;
}

static float mmd_measure_line_exact(const char *s, int len, float size, int bold, int italic,
                                    float *outAsc, float *outDsc)
{
    int i = 0;
    float w = 0.0f;
    Font *pf = font_primary(FAM_BODY, bold, italic);
    float asc = (pf && pf->upem > 0) ? ((float)pf->ascent * size / (float)pf->upem) : size * 0.8f;
    float dsc = (pf && pf->upem > 0) ? ((float)pf->descent * size / (float)pf->upem) : size * 0.25f;

    while (i < len) {
        uint32_t cp = utf8_next(s, len, &i);
        int gid = 0;
        Font *f = font_resolve(FAM_BODY, bold, italic, cp, &gid);
        w += mmd_glyph_adv(f, gid, cp, size);
    }
    if (outAsc) *outAsc = asc;
    if (outDsc) *outDsc = dsc;
    return w;
}

static float mmd_measure_line(const char *s, int len, float size, int bold, int italic,
                              float *outAsc, float *outDsc)
{
    return mmd_measure_line_exact(s, len, mmd_snap_font(size), bold, italic, outAsc, outDsc);
}

static void mmd_measure_text(const char *text, float size, int bold, int italic,
                             float *outW, float *outH, float *outLineH, float *outAsc)
{
    float sz = mmd_snap_font(size);
    float maxW = 0.0f, asc = sz * 0.8f, dsc = sz * 0.25f, lineH;
    int lines = 0;
    const char *p = text ? text : "";

    while (*p) {
        const char *nl = strchr(p, '\n');
        int len = nl ? (int)(nl - p) : (int)strlen(p);
        float a = 0, d = 0;
        float lw = mmd_measure_line(p, len, sz, bold, italic, &a, &d);
        if (lines == 0) { asc = a; dsc = d; }
        if (lw > maxW) maxW = lw;
        lines++;
        if (!nl) break;
        p = nl + 1;
    }
    if (lines == 0) lines = 1;
    lineH = (asc + dsc) * 1.25f;
    if (lineH < sz * 1.25f) lineH = sz * 1.25f;
    if (outW) *outW = maxW;
    if (outH) *outH = (float)lines * lineH;
    if (outLineH) *outLineH = lineH;
    if (outAsc) *outAsc = asc;
}

static void mmd_text_centered(Arena *a, MermaidDiagram *d, const char *text,
                              float cx, float topY, float boxH,
                              float size, int bold, int italic, uint32_t col)
{
    float sz = mmd_snap_font(size);
    float tw = 0, th = 0, lineH = 0, asc = 0;
    float y;
    const char *p = text ? text : "";
    if (!*p) return;

    mmd_measure_text(p, sz, bold, italic, &tw, &th, &lineH, &asc);
    y = topY + (boxH - th) * 0.5f + asc;

    while (*p) {
        const char *nl = strchr(p, '\n');
        int len = nl ? (int)(nl - p) : (int)strlen(p);
        if (len > 0) {
            float lw = mmd_measure_line(p, len, sz, bold, italic, NULL, NULL);
            MmdPrim *pr = mmd_push(a, d, MMP_TEXT, 1);
            pr->x = cx;
            pr->y = y;
            pr->size = sz;
            pr->bold = bold;
            pr->italic = italic;
            pr->centered = 1;
            pr->maxW = lw + 2.0f;
            pr->color = col;
            pr->text = arena_strndup(a, p, len);
        }
        y += lineH;
        if (!nl) break;
        p = nl + 1;
    }
}

static void mmd_text_left(Arena *a, MermaidDiagram *d, const char *text,
                          float x, float baselineY,
                          float size, int bold, int italic, uint32_t col)
{
    MmdPrim *pr;
    float sz;
    if (!text || !*text) return;
    sz = mmd_snap_font(size);
    pr = mmd_push(a, d, MMP_TEXT, 1);
    pr->x = x;
    pr->y = baselineY;
    pr->size = sz;
    pr->bold = bold;
    pr->italic = italic;
    pr->centered = 0;
    pr->maxW = mmd_measure_line_exact(text, (int)strlen(text), sz, bold, italic, NULL, NULL) + 2.0f;
    pr->color = col;
    pr->text = arena_strndup(a, text, -1);
}

static void mmd_scale(MermaidDiagram *d, float scale)
{
    MmdPrim *p;
    if (!d || scale >= 0.999f || scale <= 0.05f) return;
    d->width *= scale;
    d->height *= scale;
    for (p = (MmdPrim *)d->primHead; p; p = p->next) {
        p->x *= scale;
        p->y *= scale;
        p->w *= scale;
        p->h *= scale;
        p->radius *= scale;
        if (p->lw > 0.0f) {
            p->lw *= scale;
            if (p->lw < 0.7f) p->lw = 0.7f;
        }
        if (p->type == MMP_TEXT) {
            p->size *= scale;
            if (p->size < 5.5f) p->size = 5.5f;
            p->maxW *= scale;
        }
        if ((p->type == MMP_POLY_FILL || p->type == MMP_POLY_STROKE) && p->pts && p->npts > 0) {
            int k;
            for (k = 0; k < p->npts * 2; k++) p->pts[k] *= scale;
        }
    }
}

/* ========================================================================= */
/* 3. String / Line Parsing Utilities                                        */
/* ========================================================================= */

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r') p++;
    return p;
}

static void trim_inplace(char *s)
{
    size_t len;
    char *start = s;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = 0;
    }
}

/* Normalize Mermaid label: strip surrounding quotes, convert <br>/<br/>/\n to '\n' */
static void clean_label(const char *src, int len, char *out, size_t outCap)
{
    size_t o = 0;
    int i = 0;
    if (!out || outCap == 0) return;
    out[0] = 0;
    if (!src || len <= 0) return;

    while (len > 0 && (src[0] == ' ' || src[0] == '\t')) { src++; len--; }
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t')) len--;
    if (len >= 2 && ((src[0] == '"' && src[len - 1] == '"') || (src[0] == '\'' && src[len - 1] == '\''))) {
        src++;
        len -= 2;
    }

    while (i < len && o + 1 < outCap) {
        if (src[i] == '<' && i + 3 < len && !ascii_nicmp(src + i, "<br", 3)) {
            int j = i + 3;
            while (j < len && src[j] != '>') j++;
            if (j < len && src[j] == '>') {
                out[o++] = '\n';
                i = j + 1;
                continue;
            }
        }
        if (src[i] == '\\' && i + 1 < len && src[i + 1] == 'n') {
            out[o++] = '\n';
            i += 2;
            continue;
        }
        out[o++] = src[i++];
    }
    out[o] = 0;
    trim_inplace(out);
}

static int is_id_char(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-' || c >= 0x80;
}

static void strip_comment(char *line)
{
    int inQ = 0;
    char *p = line;
    while (*p) {
        if (*p == '"') inQ = !inQ;
        else if (!inQ && p[0] == '%' && p[1] == '%') {
            *p = 0;
            break;
        }
        p++;
    }
    trim_inplace(line);
}

/* Extract next logical line from source buffer. Returns 1 if a line was read. */
static int next_line(const char **cursor, const char *end, char *buf, size_t cap)
{
    const char *p = *cursor;
    const char *nl;
    size_t n;
    if (p >= end) return 0;
    nl = p;
    while (nl < end && *nl != '\n') nl++;
    n = (size_t)(nl - p);
    if (n >= cap) n = cap - 1;
    memcpy(buf, p, n);
    buf[n] = 0;
    if (nl < end && *nl == '\n') nl++;
    *cursor = nl;
    return 1;
}

/* ========================================================================= */
/* 4. Flowchart / Graph / State Diagram Engine                               */
/* ========================================================================= */

typedef enum FlowDir {
    FD_TD = 0, /* Top -> Bottom */
    FD_BT,     /* Bottom -> Top */
    FD_LR,     /* Left -> Right */
    FD_RL      /* Right -> Left */
} FlowDir;

typedef enum NodeShape {
    SH_RECT = 0,
    SH_ROUND,
    SH_STADIUM,
    SH_CIRCLE,
    SH_DIAMOND,
    SH_SUBROUTINE,
    SH_CYLINDER,
    SH_PARALLELOGRAM,
    SH_STATE_START,
    SH_STATE_END
} NodeShape;

typedef enum EdgeStyle {
    ES_SOLID = 0,
    ES_DOTTED,
    ES_THICK
} EdgeStyle;

typedef struct FlowNode {
    char  id[64];
    char  label[MMD_MAX_LABEL_LEN];
    int   shape;
    int   subgraph; /* -1 if none */
    int   layer;
    int   order;
    float x, y, w, h;
} FlowNode;

typedef struct FlowEdge {
    int  from;
    int  to;
    int  style;     /* EdgeStyle */
    int  arrowEnd;  /* 1 = arrow at 'to' */
    int  arrowStart;/* 1 = arrow at 'from' */
    char label[128];
} FlowEdge;

typedef struct FlowSubgraph {
    char  id[64];
    char  title[128];
    float x, y, w, h;
    int   hasNodes;
} FlowSubgraph;

typedef struct FlowGraph {
    int          dir;
    FlowNode     nodes[MMD_MAX_NODES];
    int          nnodes;
    FlowEdge     edges[MMD_MAX_EDGES];
    int          nedges;
    FlowSubgraph subgraphs[MMD_MAX_SUBGRAPHS];
    int          nsubgraphs;
} FlowGraph;

static int fg_find_or_add_node(FlowGraph *fg, const char *id, const char *label, int shape, int curSg)
{
    int i;
    if (!id || !id[0]) return -1;
    for (i = 0; i < fg->nnodes; i++) {
        if (strcmp(fg->nodes[i].id, id) == 0) {
            if (label && label[0]) {
                strncpy_s(fg->nodes[i].label, sizeof(fg->nodes[i].label), label, _TRUNCATE);
            }
            if (shape != SH_RECT || fg->nodes[i].shape == SH_RECT) {
                if (shape != SH_RECT) fg->nodes[i].shape = shape;
            }
            if (fg->nodes[i].subgraph < 0 && curSg >= 0) {
                fg->nodes[i].subgraph = curSg;
            }
            return i;
        }
    }
    if (fg->nnodes >= MMD_MAX_NODES) return -1;
    i = fg->nnodes++;
    memset(&fg->nodes[i], 0, sizeof(FlowNode));
    strncpy_s(fg->nodes[i].id, sizeof(fg->nodes[i].id), id, _TRUNCATE);
    strncpy_s(fg->nodes[i].label, sizeof(fg->nodes[i].label), (label && label[0]) ? label : id, _TRUNCATE);
    fg->nodes[i].shape = shape;
    fg->nodes[i].subgraph = curSg;
    return i;
}

static void fg_add_edge(FlowGraph *fg, int from, int to, int style, int arrowStart, int arrowEnd, const char *label)
{
    FlowEdge *e;
    if (from < 0 || to < 0 || fg->nedges >= MMD_MAX_EDGES) return;
    e = &fg->edges[fg->nedges++];
    memset(e, 0, sizeof(*e));
    e->from = from;
    e->to = to;
    e->style = style;
    e->arrowStart = arrowStart;
    e->arrowEnd = arrowEnd;
    if (label && label[0]) {
        clean_label(label, (int)strlen(label), e->label, sizeof(e->label));
    }
}

/* Parse a node reference starting at *pp. Advances *pp. Returns node index or -1. */
static int parse_flow_node(FlowGraph *fg, const char **pp, int curSg)
{
    const char *p = skip_ws(*pp);
    char id[64] = {0};
    char label[MMD_MAX_LABEL_LEN] = {0};
    int shape = SH_RECT;
    int idLen = 0;

    if (!*p) return -1;

    while (*p && is_id_char((unsigned char)*p)) {
        /* Stop before arrow tokens like -- or -. or == */
        if (p[0] == '-' && (p[1] == '-' || p[1] == '.' || p[1] == '>')) break;
        if (idLen < 63) id[idLen++] = *p;
        p++;
    }
    id[idLen] = 0;
    if (idLen == 0) return -1;

    /* Check optional shape & label brackets immediately after id */
    if (p[0] == '[' && p[1] == '[') {
        const char *end = strstr(p + 2, "]]");
        if (end) {
            shape = SH_SUBROUTINE;
            clean_label(p + 2, (int)(end - (p + 2)), label, sizeof(label));
            p = end + 2;
        }
    } else if (p[0] == '[' && p[1] == '(') {
        const char *end = strstr(p + 2, ")]");
        if (end) {
            shape = SH_CYLINDER;
            clean_label(p + 2, (int)(end - (p + 2)), label, sizeof(label));
            p = end + 2;
        }
    } else if (p[0] == '(' && p[1] == '[') {
        const char *end = strstr(p + 2, "])");
        if (end) {
            shape = SH_STADIUM;
            clean_label(p + 2, (int)(end - (p + 2)), label, sizeof(label));
            p = end + 2;
        }
    } else if (p[0] == '(' && p[1] == '(') {
        const char *end = strstr(p + 2, "))");
        if (end) {
            shape = SH_CIRCLE;
            clean_label(p + 2, (int)(end - (p + 2)), label, sizeof(label));
            p = end + 2;
        }
    } else if (p[0] == '[' && p[1] == '/') {
        const char *end = strstr(p + 2, "/]");
        if (!end) end = strstr(p + 2, "\\]");
        if (end) {
            shape = SH_PARALLELOGRAM;
            clean_label(p + 2, (int)(end - (p + 2)), label, sizeof(label));
            p = end + 2;
        }
    } else if (p[0] == '{' && p[1] == '{') {
        const char *end = strstr(p + 2, "}}");
        if (end) {
            shape = SH_DIAMOND;
            clean_label(p + 2, (int)(end - (p + 2)), label, sizeof(label));
            p = end + 2;
        }
    } else if (p[0] == '[') {
        const char *q = p + 1;
        int inQ = 0;
        while (*q && (inQ || *q != ']')) {
            if (*q == '"') inQ = !inQ;
            q++;
        }
        if (*q == ']') {
            shape = SH_RECT;
            clean_label(p + 1, (int)(q - (p + 1)), label, sizeof(label));
            p = q + 1;
        }
    } else if (p[0] == '(') {
        const char *q = p + 1;
        int inQ = 0;
        while (*q && (inQ || *q != ')')) {
            if (*q == '"') inQ = !inQ;
            q++;
        }
        if (*q == ')') {
            shape = SH_ROUND;
            clean_label(p + 1, (int)(q - (p + 1)), label, sizeof(label));
            p = q + 1;
        }
    } else if (p[0] == '{') {
        const char *q = p + 1;
        int inQ = 0;
        while (*q && (inQ || *q != '}')) {
            if (*q == '"') inQ = !inQ;
            q++;
        }
        if (*q == '}') {
            shape = SH_DIAMOND;
            clean_label(p + 1, (int)(q - (p + 1)), label, sizeof(label));
            p = q + 1;
        }
    }

    /* Skip optional :::className suffix */
    if (p[0] == ':' && p[1] == ':' && p[2] == ':') {
        p += 3;
        while (*p && is_id_char((unsigned char)*p)) p++;
    }

    *pp = p;
    return fg_find_or_add_node(fg, id, label, shape, curSg);
}

/* Parse an edge operator at *pp. Returns 1 if matched and advances *pp. */
static int parse_flow_edge_op(const char **pp, int *outStyle, int *outStart, int *outEnd,
                              char *labelOut, size_t labelCap)
{
    const char *p = skip_ws(*pp);
    int style = ES_SOLID, aStart = 0, aEnd = 0;
    labelOut[0] = 0;

    if (*p == '<') {
        aStart = 1;
        p++;
    }

    /* Dotted edge: -.-> , -..-> , -.- , -. text .-> */
    if (p[0] == '-' && p[1] == '.') {
        const char *q = p + 2;
        style = ES_DOTTED;
        while (*q == '.') q++;
        if (*q == '-' && q[1] == '>') {
            aEnd = 1;
            p = q + 2;
        } else if (*q == '-') {
            p = q + 1;
        } else {
            /* Inline dotted label: -. text .-> or -. text .- */
            const char *endArrow = strstr(q, ".->");
            const char *endLine = strstr(q, ".-");
            if (endArrow && (!endLine || endArrow <= endLine)) {
                clean_label(q, (int)(endArrow - q), labelOut, labelCap);
                aEnd = 1;
                p = endArrow + 3;
            } else if (endLine) {
                clean_label(q, (int)(endLine - q), labelOut, labelCap);
                p = endLine + 2;
            } else {
                return 0;
            }
        }
    }
    /* Thick edge: ==> , === , == text ==> */
    else if (p[0] == '=' && p[1] == '=') {
        const char *q = p + 2;
        style = ES_THICK;
        while (*q == '=') q++;
        if (*q == '>') {
            aEnd = 1;
            p = q + 1;
        } else if (q - p >= 3) {
            p = q;
        } else {
            const char *endArrow = strstr(q, "==>");
            const char *endLine = strstr(q, "===");
            if (endArrow && (!endLine || endArrow <= endLine)) {
                clean_label(q, (int)(endArrow - q), labelOut, labelCap);
                aEnd = 1;
                p = endArrow + 3;
            } else if (endLine) {
                clean_label(q, (int)(endLine - q), labelOut, labelCap);
                p = endLine + 3;
            } else {
                return 0;
            }
        }
    }
    /* Solid edge: --> , ---> , --- , -- text --> , -- text --- */
    else if (p[0] == '-' && p[1] == '-') {
        const char *q = p + 2;
        style = ES_SOLID;
        while (*q == '-') q++;
        if (*q == '>') {
            aEnd = 1;
            p = q + 1;
        } else if (q - p >= 3 && (*q == ' ' || *q == '\t' || *q == '|' || !*q)) {
            p = q;
        } else if (*q == ' ' || *q == '\t') {
            const char *endArrow = strstr(q, "-->");
            const char *endLine = strstr(q, "---");
            if (endArrow && (!endLine || endArrow <= endLine)) {
                clean_label(q, (int)(endArrow - q), labelOut, labelCap);
                aEnd = 1;
                p = endArrow + 3;
            } else if (endLine) {
                clean_label(q, (int)(endLine - q), labelOut, labelCap);
                p = endLine + 3;
            } else {
                return 0;
            }
        } else {
            return 0;
        }
    } else {
        return 0;
    }

    /* Optional |label| immediately after edge operator */
    p = skip_ws(p);
    if (*p == '|') {
        const char *endPipe = strchr(p + 1, '|');
        if (endPipe) {
            clean_label(p + 1, (int)(endPipe - (p + 1)), labelOut, labelCap);
            p = endPipe + 1;
        }
    }

    *pp = p;
    *outStyle = style;
    *outStart = aStart;
    *outEnd = aEnd;
    return 1;
}

static void parse_flow_statement(FlowGraph *fg, const char *stmt, int curSg)
{
    const char *p = skip_ws(stmt);
    int leftIds[16], nLeft = 0;

    if (!*p) return;
    if (!ascii_nicmp(p, "style ", 6) || !ascii_nicmp(p, "classDef ", 9) ||
        !ascii_nicmp(p, "class ", 6) || !ascii_nicmp(p, "click ", 6) ||
        !ascii_nicmp(p, "linkStyle ", 10) || !ascii_nicmp(p, "direction ", 10)) {
        return;
    }

    /* Parse initial node(s) separated by '&' */
    while (*p && nLeft < 16) {
        int id = parse_flow_node(fg, &p, curSg);
        if (id < 0) break;
        leftIds[nLeft++] = id;
        p = skip_ws(p);
        if (*p == '&') { p++; continue; }
        break;
    }
    if (nLeft == 0) return;

    /* Parse chained edges */
    while (*p) {
        int style = 0, aStart = 0, aEnd = 0;
        char elabel[128] = {0};
        int rightIds[16], nRight = 0;
        int i, j;

        if (!parse_flow_edge_op(&p, &style, &aStart, &aEnd, elabel, sizeof(elabel))) {
            break;
        }
        while (*p && nRight < 16) {
            int id = parse_flow_node(fg, &p, curSg);
            if (id < 0) break;
            rightIds[nRight++] = id;
            p = skip_ws(p);
            if (*p == '&') { p++; continue; }
            break;
        }
        if (nRight == 0) break;

        for (i = 0; i < nLeft; i++) {
            for (j = 0; j < nRight; j++) {
                fg_add_edge(fg, leftIds[i], rightIds[j], style, aStart, aEnd, elabel);
            }
        }
        memcpy(leftIds, rightIds, (size_t)nRight * sizeof(int));
        nLeft = nRight;
    }
}

/* DFS cycle-breaking + longest-path layering */
static void fg_dfs_rank(const FlowGraph *fg, int u, uint8_t *vis, int *rank, int depth)
{
    int e;
    if (depth > MMD_MAX_NODES) return;
    vis[u] = 1; /* in stack */
    for (e = 0; e < fg->nedges; e++) {
        if (fg->edges[e].from == u) {
            int v = fg->edges[e].to;
            if (v == u) continue;
            if (vis[v] == 1) continue; /* back-edge (cycle): ignore for rank */
            if (rank[v] < rank[u] + 1) {
                rank[v] = rank[u] + 1;
            }
            if (vis[v] == 0) {
                fg_dfs_rank(fg, v, vis, rank, depth + 1);
            } else {
                /* Propagate updated rank safely without re-entering cycles */
                int e2;
                for (e2 = 0; e2 < fg->nedges; e2++) {
                    if (fg->edges[e2].from == v && fg->edges[e2].to != v &&
                        vis[fg->edges[e2].to] != 1 &&
                        rank[fg->edges[e2].to] < rank[v] + 1) {
                        rank[fg->edges[e2].to] = rank[v] + 1;
                    }
                }
            }
        }
    }
    vis[u] = 2;
}

static MermaidDiagram *layout_flow_graph(Arena *a, FlowGraph *fg,
                                         float maxWidth, float baseSize, const MermaidTheme *th)
{
    MermaidDiagram *d;
    float fontSize = baseSize * 0.86f;
    float edgeFontSize = baseSize * 0.76f;
    int isHoriz = (fg->dir == FD_LR || fg->dir == FD_RL);
    int isRev = (fg->dir == FD_BT || fg->dir == FD_RL);
    int indeg[MMD_MAX_NODES] = {0};
    uint8_t vis[MMD_MAX_NODES] = {0};
    int rank[MMD_MAX_NODES] = {0};
    int maxLayer = 0;
    int *layerNodes;
    int layerCount[MMD_MAX_NODES] = {0};
    float layerPrimarySize[MMD_MAX_NODES] = {0};
    float layerCrossSize[MMD_MAX_NODES] = {0};
    float primaryGap = isHoriz ? 56.0f : 44.0f;
    float crossGap = isHoriz ? 26.0f : 32.0f;
    float outerPad = 24.0f;
    float maxCross = 0.0f;
    float totalPrimary = 0.0f;
    int i, l, pass;
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;

    if (fg->nnodes == 0) return NULL;
    layerNodes = (int *)calloc((size_t)MMD_MAX_NODES * (size_t)MMD_MAX_NODES, sizeof(int));
    if (!layerNodes) return NULL;

    /* 1. Measure node boxes */
    for (i = 0; i < fg->nnodes; i++) {
        FlowNode *n = &fg->nodes[i];
        float tw = 0, thh = 0;
        if (n->shape == SH_STATE_START) {
            n->w = 22.0f; n->h = 22.0f;
        } else if (n->shape == SH_STATE_END) {
            n->w = 26.0f; n->h = 26.0f;
        } else {
            mmd_measure_text(n->label, fontSize, 0, 0, &tw, &thh, NULL, NULL);
            if (n->shape == SH_DIAMOND) {
                n->w = tw + 46.0f;
                n->h = thh + 34.0f;
                if (n->w < 78.0f) n->w = 78.0f;
                if (n->h < 52.0f) n->h = 52.0f;
            } else if (n->shape == SH_CIRCLE) {
                float diam = max(tw, thh) + 28.0f;
                if (diam < 48.0f) diam = 48.0f;
                n->w = diam;
                n->h = diam;
            } else {
                n->w = tw + 28.0f;
                n->h = thh + 18.0f;
                if (n->shape == SH_SUBROUTINE) n->w += 14.0f;
                if (n->shape == SH_PARALLELOGRAM) n->w += 18.0f;
                if (n->shape == SH_CYLINDER) n->h += 10.0f;
                if (n->w < 64.0f) n->w = 64.0f;
                if (n->h < 34.0f) n->h = 34.0f;
            }
        }
    }

    /* 2. Assign layers */
    for (i = 0; i < fg->nedges; i++) {
        if (fg->edges[i].from != fg->edges[i].to) indeg[fg->edges[i].to]++;
    }
    for (i = 0; i < fg->nnodes; i++) {
        if (indeg[i] == 0 && !vis[i]) fg_dfs_rank(fg, i, vis, rank, 0);
    }
    for (i = 0; i < fg->nnodes; i++) {
        if (!vis[i]) fg_dfs_rank(fg, i, vis, rank, 0);
    }
    for (i = 0; i < fg->nnodes; i++) {
        if (rank[i] >= MMD_MAX_NODES) rank[i] = MMD_MAX_NODES - 1;
        if (rank[i] > maxLayer) maxLayer = rank[i];
    }
    for (i = 0; i < fg->nnodes; i++) {
        int ly = isRev ? (maxLayer - rank[i]) : rank[i];
        fg->nodes[i].layer = ly;
        fg->nodes[i].order = layerCount[ly];
        layerNodes[ly * MMD_MAX_NODES + layerCount[ly]++] = i;
    }

    /* 3. Barycenter ordering (2 passes) to reduce edge crossings */
    for (pass = 0; pass < 2; pass++) {
        for (l = 1; l <= maxLayer; l++) {
            float bary[MMD_MAX_NODES];
            int cnt = layerCount[l];
            int *row = layerNodes + l * MMD_MAX_NODES;
            int aIdx, bIdx;
            for (aIdx = 0; aIdx < cnt; aIdx++) {
                int u = row[aIdx];
                float sum = 0.0f;
                int deg = 0, e;
                for (e = 0; e < fg->nedges; e++) {
                    if (fg->edges[e].to == u && fg->nodes[fg->edges[e].from].layer == l - 1) {
                        sum += (float)fg->nodes[fg->edges[e].from].order;
                        deg++;
                    }
                }
                bary[aIdx] = deg ? (sum / (float)deg) : (float)aIdx;
            }
            for (aIdx = 0; aIdx < cnt - 1; aIdx++) {
                for (bIdx = aIdx + 1; bIdx < cnt; bIdx++) {
                    if (bary[bIdx] < bary[aIdx]) {
                        float tb = bary[aIdx]; int tn = row[aIdx];
                        bary[aIdx] = bary[bIdx]; row[aIdx] = row[bIdx];
                        bary[bIdx] = tb; row[bIdx] = tn;
                    }
                }
            }
            for (aIdx = 0; aIdx < cnt; aIdx++) {
                fg->nodes[row[aIdx]].order = aIdx;
            }
        }
    }

    /* 4. Position nodes */
    for (l = 0; l <= maxLayer; l++) {
        float pMax = 0.0f, cSum = 0.0f;
        for (i = 0; i < layerCount[l]; i++) {
            FlowNode *n = &fg->nodes[layerNodes[l * MMD_MAX_NODES + i]];
            float ps = isHoriz ? n->w : n->h;
            float cs = isHoriz ? n->h : n->w;
            if (ps > pMax) pMax = ps;
            cSum += cs + (i > 0 ? crossGap : 0.0f);
        }
        layerPrimarySize[l] = pMax;
        layerCrossSize[l] = cSum;
        if (cSum > maxCross) maxCross = cSum;
        totalPrimary += pMax + (l > 0 ? primaryGap : 0.0f);
    }

    {
        float pCur = outerPad;
        for (l = 0; l <= maxLayer; l++) {
            float cCur = outerPad + (maxCross - layerCrossSize[l]) * 0.5f;
            for (i = 0; i < layerCount[l]; i++) {
                FlowNode *n = &fg->nodes[layerNodes[l * MMD_MAX_NODES + i]];
                if (isHoriz) {
                    n->x = pCur + (layerPrimarySize[l] - n->w) * 0.5f;
                    n->y = cCur;
                    cCur += n->h + crossGap;
                } else {
                    n->x = cCur;
                    n->y = pCur + (layerPrimarySize[l] - n->h) * 0.5f;
                    cCur += n->w + crossGap;
                }
            }
            pCur += layerPrimarySize[l] + primaryGap;
        }
    }
    free(layerNodes);

    /* 5. Compute subgraph bounding boxes */
    for (i = 0; i < fg->nsubgraphs; i++) {
        FlowSubgraph *sg = &fg->subgraphs[i];
        float sx1 = 1e9f, sy1 = 1e9f, sx2 = -1e9f, sy2 = -1e9f;
        int k;
        for (k = 0; k < fg->nnodes; k++) {
            if (fg->nodes[k].subgraph == i) {
                if (fg->nodes[k].x < sx1) sx1 = fg->nodes[k].x;
                if (fg->nodes[k].y < sy1) sy1 = fg->nodes[k].y;
                if (fg->nodes[k].x + fg->nodes[k].w > sx2) sx2 = fg->nodes[k].x + fg->nodes[k].w;
                if (fg->nodes[k].y + fg->nodes[k].h > sy2) sy2 = fg->nodes[k].y + fg->nodes[k].h;
                sg->hasNodes = 1;
            }
        }
        if (sg->hasNodes) {
            sg->x = sx1 - 14.0f;
            sg->y = sy1 - 28.0f;
            sg->w = (sx2 - sx1) + 28.0f;
            sg->h = (sy2 - sy1) + 42.0f;
        }
    }

    /* 6. Determine overall bounds and normalize origin */
    for (i = 0; i < fg->nnodes; i++) {
        FlowNode *n = &fg->nodes[i];
        if (n->x < minX) minX = n->x;
        if (n->y < minY) minY = n->y;
        if (n->x + n->w > maxX) maxX = n->x + n->w;
        if (n->y + n->h > maxY) maxY = n->y + n->h;
    }
    for (i = 0; i < fg->nsubgraphs; i++) {
        if (fg->subgraphs[i].hasNodes) {
            if (fg->subgraphs[i].x < minX) minX = fg->subgraphs[i].x;
            if (fg->subgraphs[i].y < minY) minY = fg->subgraphs[i].y;
            if (fg->subgraphs[i].x + fg->subgraphs[i].w > maxX) maxX = fg->subgraphs[i].x + fg->subgraphs[i].w;
            if (fg->subgraphs[i].y + fg->subgraphs[i].h > maxY) maxY = fg->subgraphs[i].y + fg->subgraphs[i].h;
        }
    }
    /* Reserve small extra room for self-loops / back-edges */
    {
        float shiftX = outerPad - minX;
        float shiftY = outerPad - minY;
        float extraRight = 0.0f;
        for (i = 0; i < fg->nedges; i++) {
            if (fg->edges[i].from == fg->edges[i].to ||
                fg->nodes[fg->edges[i].to].layer <= fg->nodes[fg->edges[i].from].layer) {
                extraRight = 28.0f;
            }
        }
        for (i = 0; i < fg->nnodes; i++) {
            fg->nodes[i].x += shiftX;
            fg->nodes[i].y += shiftY;
        }
        for (i = 0; i < fg->nsubgraphs; i++) {
            if (fg->subgraphs[i].hasNodes) {
                fg->subgraphs[i].x += shiftX;
                fg->subgraphs[i].y += shiftY;
            }
        }

        d = mmd_new(a);
        d->width = (maxX - minX) + outerPad * 2.0f + extraRight;
        d->height = (maxY - minY) + outerPad * 2.0f;
        if (d->width < 180.0f) d->width = 180.0f;
        if (d->height < 80.0f) d->height = 80.0f;
    }

    /* 7. Emit canvas background & border */
    mmd_fill(a, d, 0, 0, 0, d->width, d->height, 6.0f, th->canvasBg);
    mmd_stroke(a, d, 1, 0, 0, d->width, d->height, 6.0f, 1.0f, th->canvasBorder);

    /* 8. Emit subgraphs */
    for (i = 0; i < fg->nsubgraphs; i++) {
        FlowSubgraph *sg = &fg->subgraphs[i];
        if (!sg->hasNodes) continue;
        mmd_fill(a, d, 0, sg->x, sg->y, sg->w, sg->h, 5.0f, th->nodeAltBg);
        mmd_dashed_rect(a, d, 1, sg->x, sg->y, sg->w, sg->h, 1.0f, th->subtleLine);
        if (sg->title[0]) {
            mmd_text_left(a, d, sg->title, sg->x + 10.0f, sg->y + 17.0f,
                          edgeFontSize, 1, 0, th->mutedText);
        }
    }

    /* 9. Emit edges */
    for (i = 0; i < fg->nedges; i++) {
        const FlowEdge *e = &fg->edges[i];
        const FlowNode *fn = &fg->nodes[e->from];
        const FlowNode *tn = &fg->nodes[e->to];
        float lw = (e->style == ES_THICK) ? 2.2f : 1.25f;
        float x1, y1, x2, y2, mx, my;

        if (e->from == e->to) {
            /* Self-loop on right side */
            float lx = fn->x + fn->w;
            float ly1 = fn->y + fn->h * 0.30f;
            float ly2 = fn->y + fn->h * 0.72f;
            float ox = lx + 22.0f;
            if (e->style == ES_DOTTED) {
                mmd_dashed_line(a, d, 1, lx, ly1, ox, ly1, lw, 4.0f, 3.0f, th->edge);
                mmd_dashed_line(a, d, 1, ox, ly1, ox, ly2, lw, 4.0f, 3.0f, th->edge);
                mmd_dashed_line(a, d, 1, ox, ly2, lx, ly2, lw, 4.0f, 3.0f, th->edge);
            } else {
                mmd_line(a, d, 1, lx, ly1, ox, ly1, lw, th->edge);
                mmd_line(a, d, 1, ox, ly1, ox, ly2, lw, th->edge);
                mmd_line(a, d, 1, ox, ly2, lx, ly2, lw, th->edge);
            }
            if (e->arrowEnd) mmd_arrow_head(a, d, 1, ox, ly2, lx, ly2, 7.0f, lw, th->edge);
            mx = ox + 4.0f; my = (ly1 + ly2) * 0.5f;
        } else if (tn->layer <= fn->layer) {
            /* Back-edge detour around side */
            if (isHoriz) {
                float sx = fn->x + fn->w * 0.5f;
                float sy = fn->y + fn->h;
                float ex = tn->x + tn->w * 0.5f;
                float ey = tn->y + tn->h;
                float by = max(sy, ey) + 20.0f;
                if (by > d->height - 10.0f) by = d->height - 10.0f;
                if (e->style == ES_DOTTED) {
                    mmd_dashed_line(a, d, 1, sx, sy, sx, by, lw, 4.0f, 3.0f, th->edge);
                    mmd_dashed_line(a, d, 1, sx, by, ex, by, lw, 4.0f, 3.0f, th->edge);
                    mmd_dashed_line(a, d, 1, ex, by, ex, ey, lw, 4.0f, 3.0f, th->edge);
                } else {
                    mmd_line(a, d, 1, sx, sy, sx, by, lw, th->edge);
                    mmd_line(a, d, 1, sx, by, ex, by, lw, th->edge);
                    mmd_line(a, d, 1, ex, by, ex, ey, lw, th->edge);
                }
                if (e->arrowEnd) mmd_arrow_head(a, d, 1, ex, by, ex, ey, 7.5f, lw, th->edge);
                if (e->arrowStart) mmd_arrow_head(a, d, 1, sx, by, sx, sy, 7.5f, lw, th->edge);
                mx = (sx + ex) * 0.5f; my = by;
            } else {
                float sx = fn->x + fn->w;
                float sy = fn->y + fn->h * 0.5f;
                float ex = tn->x + tn->w;
                float ey = tn->y + tn->h * 0.5f;
                float bx = max(sx, ex) + 22.0f;
                if (bx > d->width - 10.0f) bx = d->width - 10.0f;
                if (e->style == ES_DOTTED) {
                    mmd_dashed_line(a, d, 1, sx, sy, bx, sy, lw, 4.0f, 3.0f, th->edge);
                    mmd_dashed_line(a, d, 1, bx, sy, bx, ey, lw, 4.0f, 3.0f, th->edge);
                    mmd_dashed_line(a, d, 1, bx, ey, ex, ey, lw, 4.0f, 3.0f, th->edge);
                } else {
                    mmd_line(a, d, 1, sx, sy, bx, sy, lw, th->edge);
                    mmd_line(a, d, 1, bx, sy, bx, ey, lw, th->edge);
                    mmd_line(a, d, 1, bx, ey, ex, ey, lw, th->edge);
                }
                if (e->arrowEnd) mmd_arrow_head(a, d, 1, bx, ey, ex, ey, 7.5f, lw, th->edge);
                if (e->arrowStart) mmd_arrow_head(a, d, 1, bx, sy, sx, sy, 7.5f, lw, th->edge);
                mx = bx; my = (sy + ey) * 0.5f;
            }
        } else {
            /* Forward edge */
            if (isHoriz) {
                x1 = fn->x + fn->w; y1 = fn->y + fn->h * 0.5f;
                x2 = tn->x;         y2 = tn->y + tn->h * 0.5f;
            } else {
                x1 = fn->x + fn->w * 0.5f; y1 = fn->y + fn->h;
                x2 = tn->x + tn->w * 0.5f; y2 = tn->y;
            }
            if (e->style == ES_DOTTED) {
                mmd_dashed_line(a, d, 1, x1, y1, x2, y2, lw, 4.5f, 3.0f, th->edge);
            } else {
                mmd_line(a, d, 1, x1, y1, x2, y2, lw, th->edge);
            }
            if (e->arrowEnd) mmd_arrow_head(a, d, 1, x1, y1, x2, y2, 7.5f, lw, th->edge);
            if (e->arrowStart) mmd_arrow_head(a, d, 1, x2, y2, x1, y1, 7.5f, lw, th->edge);
            mx = (x1 + x2) * 0.5f;
            my = (y1 + y2) * 0.5f;
        }

        if (e->label[0]) {
            float ltw = 0, lth = 0;
            mmd_measure_text(e->label, edgeFontSize, 0, 0, &ltw, &lth, NULL, NULL);
            mmd_fill(a, d, 1, mx - ltw * 0.5f - 4.0f, my - lth * 0.5f - 2.0f,
                     ltw + 8.0f, lth + 4.0f, 3.0f, th->labelBg);
            mmd_text_centered(a, d, e->label, mx, my - lth * 0.5f, lth,
                              edgeFontSize, 0, 0, th->mutedText);
        }
    }

    /* 10. Emit nodes */
    for (i = 0; i < fg->nnodes; i++) {
        const FlowNode *n = &fg->nodes[i];
        switch (n->shape) {
        case SH_STATE_START:
            mmd_disc(a, d, 1, n->x, n->y, n->w, n->h, th->nodeBorder);
            break;
        case SH_STATE_END:
            mmd_disc(a, d, 1, n->x, n->y, n->w, n->h, th->canvasBg);
            mmd_circle(a, d, 1, n->x, n->y, n->w, n->h, 1.5f, th->nodeBorder);
            mmd_disc(a, d, 1, n->x + 5.0f, n->y + 5.0f, n->w - 10.0f, n->h - 10.0f, th->nodeBorder);
            break;
        case SH_CIRCLE:
            mmd_disc(a, d, 1, n->x, n->y, n->w, n->h, th->nodeBg);
            mmd_circle(a, d, 1, n->x, n->y, n->w, n->h, 1.3f, th->nodeBorder);
            mmd_text_centered(a, d, n->label, n->x + n->w * 0.5f, n->y, n->h,
                              fontSize, 0, 0, th->text);
            break;
        case SH_DIAMOND: {
            float cx = n->x + n->w * 0.5f;
            float cy = n->y + n->h * 0.5f;
            float pts[8] = {
                cx, n->y,
                n->x + n->w, cy,
                cx, n->y + n->h,
                n->x, cy
            };
            mmd_poly(a, d, 1, 0, pts, 4, 0.0f, th->nodeBg);
            mmd_poly(a, d, 1, 1, pts, 4, 1.35f, th->nodeBorder);
            mmd_text_centered(a, d, n->label, cx, n->y, n->h,
                              fontSize, 0, 0, th->text);
            break;
        }
        case SH_PARALLELOGRAM: {
            float sk = 10.0f;
            float pts[8] = {
                n->x + sk, n->y,
                n->x + n->w, n->y,
                n->x + n->w - sk, n->y + n->h,
                n->x, n->y + n->h
            };
            mmd_poly(a, d, 1, 0, pts, 4, 0.0f, th->nodeBg);
            mmd_poly(a, d, 1, 1, pts, 4, 1.35f, th->nodeBorder);
            mmd_text_centered(a, d, n->label, n->x + n->w * 0.5f, n->y, n->h,
                              fontSize, 0, 0, th->text);
            break;
        }
        case SH_SUBROUTINE:
            mmd_fill(a, d, 1, n->x, n->y, n->w, n->h, 2.0f, th->nodeBg);
            mmd_stroke(a, d, 1, n->x, n->y, n->w, n->h, 2.0f, 1.3f, th->nodeBorder);
            mmd_line(a, d, 1, n->x + 7.0f, n->y, n->x + 7.0f, n->y + n->h, 1.1f, th->nodeBorder);
            mmd_line(a, d, 1, n->x + n->w - 7.0f, n->y, n->x + n->w - 7.0f, n->y + n->h, 1.1f, th->nodeBorder);
            mmd_text_centered(a, d, n->label, n->x + n->w * 0.5f, n->y, n->h,
                              fontSize, 0, 0, th->text);
            break;
        case SH_CYLINDER:
            mmd_fill(a, d, 1, n->x, n->y + 5.0f, n->w, n->h - 5.0f, 7.0f, th->nodeBg);
            mmd_stroke(a, d, 1, n->x, n->y + 5.0f, n->w, n->h - 5.0f, 7.0f, 1.3f, th->nodeBorder);
            mmd_disc(a, d, 1, n->x, n->y, n->w, 12.0f, th->nodeBg);
            mmd_circle(a, d, 1, n->x, n->y, n->w, 12.0f, 1.3f, th->nodeBorder);
            mmd_text_centered(a, d, n->label, n->x + n->w * 0.5f, n->y + 9.0f, n->h - 9.0f,
                              fontSize, 0, 0, th->text);
            break;
        case SH_STADIUM:
            mmd_fill(a, d, 1, n->x, n->y, n->w, n->h, n->h * 0.48f, th->nodeBg);
            mmd_stroke(a, d, 1, n->x, n->y, n->w, n->h, n->h * 0.48f, 1.3f, th->nodeBorder);
            mmd_text_centered(a, d, n->label, n->x + n->w * 0.5f, n->y, n->h,
                              fontSize, 0, 0, th->text);
            break;
        case SH_ROUND:
            mmd_fill(a, d, 1, n->x, n->y, n->w, n->h, 7.0f, th->nodeBg);
            mmd_stroke(a, d, 1, n->x, n->y, n->w, n->h, 7.0f, 1.3f, th->nodeBorder);
            mmd_text_centered(a, d, n->label, n->x + n->w * 0.5f, n->y, n->h,
                              fontSize, 0, 0, th->text);
            break;
        default:
            mmd_fill(a, d, 1, n->x, n->y, n->w, n->h, 2.0f, th->nodeBg);
            mmd_stroke(a, d, 1, n->x, n->y, n->w, n->h, 2.0f, 1.3f, th->nodeBorder);
            mmd_text_centered(a, d, n->label, n->x + n->w * 0.5f, n->y, n->h,
                              fontSize, 0, 0, th->text);
            break;
        }
    }

    if (maxWidth >= 200.0f && d->width > maxWidth) {
        mmd_scale(d, maxWidth / d->width);
    }
    return d;
}

static MermaidDiagram *parse_and_layout_flowchart(Arena *a, const char *body, const char *end,
                                                  int dir, float maxWidth, float baseSize,
                                                  const MermaidTheme *th)
{
    FlowGraph *fg = (FlowGraph *)calloc(1, sizeof(FlowGraph));
    char line[1024];
    int sgStack[MMD_MAX_SUBGRAPHS];
    int sgTop = 0;
    MermaidDiagram *d;

    if (!fg) return NULL;
    fg->dir = dir;

    while (next_line(&body, end, line, sizeof(line))) {
        strip_comment(line);
        if (!line[0]) continue;

        if (!ascii_nicmp(line, "subgraph", 8) && (line[8] == ' ' || line[8] == '\t' || line[8] == 0)) {
            if (fg->nsubgraphs < MMD_MAX_SUBGRAPHS && sgTop < MMD_MAX_SUBGRAPHS) {
                FlowSubgraph *sg = &fg->subgraphs[fg->nsubgraphs];
                const char *rest = skip_ws(line + 8);
                const char *br = strchr(rest, '[');
                if (br) {
                    const char *bre = strrchr(br + 1, ']');
                    if (bre && bre > br + 1) {
                        clean_label(br + 1, (int)(bre - (br + 1)), sg->title, sizeof(sg->title));
                    }
                } else {
                    clean_label(rest, (int)strlen(rest), sg->title, sizeof(sg->title));
                }
                sgStack[sgTop++] = fg->nsubgraphs++;
            }
            continue;
        }
        if (!ascii_icmp(line, "end")) {
            if (sgTop > 0) sgTop--;
            continue;
        }

        /* Split multiple statements by ';' outside quotes */
        {
            char *p = line;
            while (*p) {
                char *q = p;
                int inQ = 0;
                char saved;
                while (*q && (inQ || *q != ';')) {
                    if (*q == '"') inQ = !inQ;
                    q++;
                }
                saved = *q;
                *q = 0;
                parse_flow_statement(fg, p, sgTop > 0 ? sgStack[sgTop - 1] : -1);
                if (!saved) break;
                p = q + 1;
            }
        }
    }

    d = layout_flow_graph(a, fg, maxWidth, baseSize, th);
    free(fg);
    return d;
}

static MermaidDiagram *parse_and_layout_state(Arena *a, const char *body, const char *end,
                                              float maxWidth, float baseSize,
                                              const MermaidTheme *th)
{
    FlowGraph *fg = (FlowGraph *)calloc(1, sizeof(FlowGraph));
    char line[1024];
    int startCounter = 0, endCounter = 0;
    MermaidDiagram *d;

    if (!fg) return NULL;
    fg->dir = FD_TD;

    while (next_line(&body, end, line, sizeof(line))) {
        const char *arrow;
        strip_comment(line);
        if (!line[0]) continue;
        if (!ascii_nicmp(line, "direction ", 10)) {
            const char *dv = skip_ws(line + 10);
            if (!ascii_nicmp(dv, "LR", 2)) fg->dir = FD_LR;
            else if (!ascii_nicmp(dv, "RL", 2)) fg->dir = FD_RL;
            else if (!ascii_nicmp(dv, "BT", 2)) fg->dir = FD_BT;
            else fg->dir = FD_TD;
            continue;
        }
        if (!ascii_nicmp(line, "note ", 5) || !ascii_icmp(line, "end note")) continue;

        /* state "Description" as id */
        if (!ascii_nicmp(line, "state ", 6)) {
            const char *q1 = strchr(line + 6, '"');
            if (q1) {
                const char *q2 = strchr(q1 + 1, '"');
                if (q2) {
                    const char *asPos = strstr(q2 + 1, " as ");
                    if (asPos) {
                        char lbl[MMD_MAX_LABEL_LEN], id[64];
                        clean_label(q1 + 1, (int)(q2 - (q1 + 1)), lbl, sizeof(lbl));
                        clean_label(asPos + 4, (int)strlen(asPos + 4), id, sizeof(id));
                        fg_find_or_add_node(fg, id, lbl, SH_ROUND, -1);
                    }
                }
            }
            continue;
        }

        arrow = strstr(line, "-->");
        if (arrow) {
            char lhs[64] = {0}, rhs[64] = {0}, elbl[128] = {0};
            const char *colon = strchr(arrow + 3, ':');
            int u, v;
            clean_label(line, (int)(arrow - line), lhs, sizeof(lhs));
            if (colon) {
                clean_label(arrow + 3, (int)(colon - (arrow + 3)), rhs, sizeof(rhs));
                clean_label(colon + 1, (int)strlen(colon + 1), elbl, sizeof(elbl));
            } else {
                clean_label(arrow + 3, (int)strlen(arrow + 3), rhs, sizeof(rhs));
            }
            if (strcmp(lhs, "[*]") == 0) {
                char sid[32];
                _snprintf_s(sid, sizeof(sid), _TRUNCATE, "__start_%d", startCounter++);
                u = fg_find_or_add_node(fg, sid, "", SH_STATE_START, -1);
            } else {
                u = fg_find_or_add_node(fg, lhs, lhs, SH_ROUND, -1);
            }
            if (strcmp(rhs, "[*]") == 0) {
                char eid[32];
                _snprintf_s(eid, sizeof(eid), _TRUNCATE, "__end_%d", endCounter++);
                v = fg_find_or_add_node(fg, eid, "", SH_STATE_END, -1);
            } else {
                v = fg_find_or_add_node(fg, rhs, rhs, SH_ROUND, -1);
            }
            fg_add_edge(fg, u, v, ES_SOLID, 0, 1, elbl);
            continue;
        }

        /* id : description */
        {
            const char *colon = strchr(line, ':');
            if (colon) {
                char id[64], desc[128];
                int idx;
                clean_label(line, (int)(colon - line), id, sizeof(id));
                clean_label(colon + 1, (int)strlen(colon + 1), desc, sizeof(desc));
                idx = fg_find_or_add_node(fg, id, id, SH_ROUND, -1);
                if (idx >= 0 && desc[0]) {
                    char combined[MMD_MAX_LABEL_LEN];
                    _snprintf_s(combined, sizeof(combined), _TRUNCATE, "%s\n%s", fg->nodes[idx].label, desc);
                    strncpy_s(fg->nodes[idx].label, sizeof(fg->nodes[idx].label), combined, _TRUNCATE);
                }
            }
        }
    }

    d = layout_flow_graph(a, fg, maxWidth, baseSize, th);
    free(fg);
    return d;
}

/* ========================================================================= */
/* 5. Sequence Diagram Engine                                                */
/* ========================================================================= */

typedef enum SeqEventType {
    SE_MSG = 0,
    SE_NOTE,
    SE_BLOCK_START,
    SE_BLOCK_ELSE,
    SE_BLOCK_END
} SeqEventType;

typedef struct SeqParticipant {
    char  id[64];
    char  label[128];
    int   isActor;
    float cx;
    float boxW;
} SeqParticipant;

typedef struct SeqEvent {
    int  type;
    int  from;
    int  to;
    int  dotted;
    int  isCross;
    int  activate;   /* +1 activate target, -1 deactivate source */
    int  notePos;    /* 0 = left of, 1 = right of, 2 = over */
    char kind[24];   /* loop / alt / opt / par / else */
    char text[MMD_MAX_LABEL_LEN];
    float y;
} SeqEvent;

typedef struct SeqDiag {
    SeqParticipant parts[MMD_MAX_PARTS];
    int            nparts;
    SeqEvent       events[MMD_MAX_SEQ_EVENTS];
    int            nevents;
} SeqDiag;

static int seq_find_or_add_part(SeqDiag *sd, const char *id, const char *alias, int isActor)
{
    int i;
    if (!id || !id[0]) return -1;
    for (i = 0; i < sd->nparts; i++) {
        if (strcmp(sd->parts[i].id, id) == 0) {
            if (alias && alias[0]) {
                strncpy_s(sd->parts[i].label, sizeof(sd->parts[i].label), alias, _TRUNCATE);
            }
            if (isActor) sd->parts[i].isActor = 1;
            return i;
        }
    }
    if (sd->nparts >= MMD_MAX_PARTS) return -1;
    i = sd->nparts++;
    memset(&sd->parts[i], 0, sizeof(SeqParticipant));
    strncpy_s(sd->parts[i].id, sizeof(sd->parts[i].id), id, _TRUNCATE);
    strncpy_s(sd->parts[i].label, sizeof(sd->parts[i].label), (alias && alias[0]) ? alias : id, _TRUNCATE);
    sd->parts[i].isActor = isActor;
    return i;
}

static MermaidDiagram *parse_and_layout_sequence(Arena *a, const char *body, const char *end,
                                                 float maxWidth, float baseSize,
                                                 const MermaidTheme *th)
{
    SeqDiag *sd = (SeqDiag *)calloc(1, sizeof(SeqDiag));
    char line[1024];
    float fontSize = baseSize * 0.84f;
    float smallSize = baseSize * 0.76f;
    float boxH = 34.0f;
    float padX = 24.0f, padY = 20.0f;
    float colGap = 36.0f;
    float curX, curY, topLineY, botBoxY, totalW, totalH;
    int i;
    int blockStack[MMD_MAX_SEQ_BLOCKS];
    int blockTop = 0;
    float blockStartY[MMD_MAX_SEQ_BLOCKS];
    int actDepth[MMD_MAX_PARTS] = {0};
    float actStartY[MMD_MAX_PARTS] = {0};
    MermaidDiagram *d;

    if (!sd) return NULL;

    while (next_line(&body, end, line, sizeof(line))) {
        strip_comment(line);
        if (!line[0]) continue;

        if (!ascii_nicmp(line, "participant ", 12) || !ascii_nicmp(line, "actor ", 6)) {
            int isActor = !ascii_nicmp(line, "actor ", 6);
            const char *rest = skip_ws(line + (isActor ? 6 : 12));
            const char *asPos = strstr(rest, " as ");
            char id[64] = {0}, alias[128] = {0};
            if (asPos) {
                clean_label(rest, (int)(asPos - rest), id, sizeof(id));
                clean_label(asPos + 4, (int)strlen(asPos + 4), alias, sizeof(alias));
            } else {
                clean_label(rest, (int)strlen(rest), id, sizeof(id));
            }
            seq_find_or_add_part(sd, id, alias, isActor);
            continue;
        }

        if (!ascii_nicmp(line, "Note ", 5)) {
            if (sd->nevents < MMD_MAX_SEQ_EVENTS) {
                const char *rest = skip_ws(line + 5);
                const char *colon = strchr(rest, ':');
                int notePos = 2;
                if (!ascii_nicmp(rest, "left of ", 8)) { notePos = 0; rest = skip_ws(rest + 8); }
                else if (!ascii_nicmp(rest, "right of ", 9)) { notePos = 1; rest = skip_ws(rest + 9); }
                else if (!ascii_nicmp(rest, "over ", 5)) { notePos = 2; rest = skip_ws(rest + 5); }
                if (colon) {
                    char pspec[128] = {0}, p1[64] = {0}, p2[64] = {0};
                    char *comma;
                    SeqEvent *ev = &sd->events[sd->nevents];
                    clean_label(rest, (int)(colon - rest), pspec, sizeof(pspec));
                    comma = strchr(pspec, ',');
                    if (comma) {
                        clean_label(pspec, (int)(comma - pspec), p1, sizeof(p1));
                        clean_label(comma + 1, (int)strlen(comma + 1), p2, sizeof(p2));
                    } else {
                        strncpy_s(p1, sizeof(p1), pspec, _TRUNCATE);
                        strncpy_s(p2, sizeof(p2), pspec, _TRUNCATE);
                    }
                    memset(ev, 0, sizeof(*ev));
                    ev->type = SE_NOTE;
                    ev->notePos = notePos;
                    ev->from = seq_find_or_add_part(sd, p1, NULL, 0);
                    ev->to = seq_find_or_add_part(sd, p2, NULL, 0);
                    clean_label(colon + 1, (int)strlen(colon + 1), ev->text, sizeof(ev->text));
                    if (ev->from >= 0) sd->nevents++;
                }
            }
            continue;
        }

        if (!ascii_nicmp(line, "loop ", 5) || !ascii_nicmp(line, "alt ", 4) ||
            !ascii_nicmp(line, "opt ", 4) || !ascii_nicmp(line, "par ", 4) ||
            !ascii_nicmp(line, "critical ", 9)) {
            if (sd->nevents < MMD_MAX_SEQ_EVENTS) {
                SeqEvent *ev = &sd->events[sd->nevents++];
                const char *sp = strchr(line, ' ');
                memset(ev, 0, sizeof(*ev));
                ev->type = SE_BLOCK_START;
                if (sp) {
                    clean_label(line, (int)(sp - line), ev->kind, sizeof(ev->kind));
                    clean_label(sp + 1, (int)strlen(sp + 1), ev->text, sizeof(ev->text));
                }
            }
            continue;
        }
        if (!ascii_nicmp(line, "else", 4) && (line[4] == ' ' || line[4] == 0)) {
            if (sd->nevents < MMD_MAX_SEQ_EVENTS) {
                SeqEvent *ev = &sd->events[sd->nevents++];
                memset(ev, 0, sizeof(*ev));
                ev->type = SE_BLOCK_ELSE;
                strncpy_s(ev->kind, sizeof(ev->kind), "else", _TRUNCATE);
                if (line[4] == ' ') clean_label(line + 5, (int)strlen(line + 5), ev->text, sizeof(ev->text));
            }
            continue;
        }
        if (!ascii_icmp(line, "end")) {
            if (sd->nevents < MMD_MAX_SEQ_EVENTS) {
                SeqEvent *ev = &sd->events[sd->nevents++];
                memset(ev, 0, sizeof(*ev));
                ev->type = SE_BLOCK_END;
            }
            continue;
        }
        if (!ascii_nicmp(line, "activate ", 9) || !ascii_nicmp(line, "deactivate ", 11) ||
            !ascii_nicmp(line, "autonumber", 10)) {
            continue;
        }

        /* Message: A ->> B : text  (supports -->>, ->>, -->, ->, --x, -x, --), -)) */
        {
            static const char *ops[] = {"-->>", "->>", "--x", "-x", "--)", "-)", "-->", "->"};
            int oi;
            const char *hit = NULL;
            int hitIdx = -1;
            for (oi = 0; oi < (int)(sizeof(ops) / sizeof(ops[0])); oi++) {
                const char *f = strstr(line, ops[oi]);
                if (f && (!hit || f < hit)) {
                    hit = f;
                    hitIdx = oi;
                }
            }
            if (hit && sd->nevents < MMD_MAX_SEQ_EVENTS) {
                size_t opLen = strlen(ops[hitIdx]);
                const char *after = hit + opLen;
                const char *colon = strchr(after, ':');
                int act = 0;
                char fromId[64] = {0}, toId[64] = {0};
                SeqEvent *ev = &sd->events[sd->nevents];

                if (*after == '+') { act = 1; after++; }
                else if (*after == '-') { act = -1; after++; }

                clean_label(line, (int)(hit - line), fromId, sizeof(fromId));
                if (colon) {
                    clean_label(after, (int)(colon - after), toId, sizeof(toId));
                    clean_label(colon + 1, (int)strlen(colon + 1), ev->text, sizeof(ev->text));
                } else {
                    clean_label(after, (int)strlen(after), toId, sizeof(toId));
                    ev->text[0] = 0;
                }
                ev->type = SE_MSG;
                ev->from = seq_find_or_add_part(sd, fromId, NULL, 0);
                ev->to = seq_find_or_add_part(sd, toId, NULL, 0);
                ev->dotted = (ops[hitIdx][0] == '-' && ops[hitIdx][1] == '-');
                ev->isCross = (ops[hitIdx][opLen - 1] == 'x');
                ev->activate = act;
                if (ev->from >= 0 && ev->to >= 0) sd->nevents++;
            }
        }
    }

    if (sd->nparts == 0) {
        free(sd);
        return NULL;
    }

    /* Layout participant columns */
    curX = padX;
    for (i = 0; i < sd->nparts; i++) {
        float tw = 0;
        mmd_measure_text(sd->parts[i].label, fontSize, 1, 0, &tw, NULL, NULL, NULL);
        sd->parts[i].boxW = max(86.0f, tw + 26.0f);
    }

    /* Expand spacing if messages between adjacent participants have long labels */
    {
        float colSpace[MMD_MAX_PARTS];
        for (i = 0; i < sd->nparts; i++) colSpace[i] = colGap;
        for (i = 0; i < sd->nevents; i++) {
            const SeqEvent *ev = &sd->events[i];
            if (ev->type == SE_MSG && ev->from != ev->to && ev->text[0]) {
                int lo = min(ev->from, ev->to);
                int hi = max(ev->from, ev->to);
                if (hi == lo + 1) {
                    float tw = 0;
                    float need;
                    mmd_measure_text(ev->text, smallSize, 0, 0, &tw, NULL, NULL, NULL);
                    need = tw + 24.0f - (sd->parts[lo].boxW * 0.5f + sd->parts[hi].boxW * 0.5f);
                    if (need > colSpace[lo]) colSpace[lo] = need;
                }
            }
        }
        for (i = 0; i < sd->nparts; i++) {
            sd->parts[i].cx = curX + sd->parts[i].boxW * 0.5f;
            curX += sd->parts[i].boxW + (i + 1 < sd->nparts ? colSpace[i] : 0.0f);
        }
    }

    totalW = curX + padX;
    topLineY = padY + boxH;
    curY = topLineY + 22.0f;

    /* Assign Y positions to events */
    for (i = 0; i < sd->nevents; i++) {
        SeqEvent *ev = &sd->events[i];
        ev->y = curY;
        if (ev->type == SE_MSG) {
            if (ev->from == ev->to) curY += 48.0f;
            else curY += 38.0f;
        } else if (ev->type == SE_NOTE) {
            float nh = 0;
            mmd_measure_text(ev->text, smallSize, 0, 0, NULL, &nh, NULL, NULL);
            curY += max(30.0f, nh + 16.0f) + 12.0f;
        } else if (ev->type == SE_BLOCK_START) {
            curY += 26.0f;
        } else if (ev->type == SE_BLOCK_ELSE) {
            curY += 22.0f;
        } else if (ev->type == SE_BLOCK_END) {
            curY += 14.0f;
        }
    }

    botBoxY = curY + 12.0f;
    totalH = botBoxY + boxH + padY;

    d = mmd_new(a);
    d->width = totalW;
    d->height = totalH;

    /* Canvas */
    mmd_fill(a, d, 0, 0, 0, d->width, d->height, 6.0f, th->canvasBg);
    mmd_stroke(a, d, 1, 0, 0, d->width, d->height, 6.0f, 1.0f, th->canvasBorder);

    /* Lifelines */
    for (i = 0; i < sd->nparts; i++) {
        mmd_dashed_line(a, d, 0, sd->parts[i].cx, topLineY, sd->parts[i].cx, botBoxY,
                        1.0f, 4.5f, 3.5f, th->subtleLine);
    }

    /* Events */
    for (i = 0; i < sd->nevents; i++) {
        const SeqEvent *ev = &sd->events[i];
        if (ev->type == SE_BLOCK_START) {
            if (blockTop < MMD_MAX_SEQ_BLOCKS) {
                blockStack[blockTop] = i;
                blockStartY[blockTop] = ev->y - 8.0f;
                blockTop++;
            }
        } else if (ev->type == SE_BLOCK_ELSE && blockTop > 0) {
            float bx = padX - 10.0f;
            float bw = totalW - (padX - 10.0f) * 2.0f;
            mmd_dashed_line(a, d, 1, bx, ev->y - 4.0f, bx + bw, ev->y - 4.0f, 1.0f, 4.0f, 3.0f, th->subtleLine);
            if (ev->text[0]) {
                char lbl[160];
                _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "[%s]", ev->text);
                mmd_text_left(a, d, lbl, bx + 10.0f, ev->y + 10.0f, smallSize, 0, 1, th->mutedText);
            }
        } else if (ev->type == SE_BLOCK_END && blockTop > 0) {
            int startIdx = blockStack[--blockTop];
            float sy = blockStartY[blockTop];
            float ey = ev->y;
            float bx = padX - 10.0f + (float)blockTop * 6.0f;
            float bw = totalW - bx * 2.0f;
            float kw = 0;
            const SeqEvent *sev = &sd->events[startIdx];
            mmd_stroke(a, d, 1, bx, sy, bw, ey - sy, 3.0f, 1.0f, th->subtleLine);
            mmd_measure_text(sev->kind, smallSize, 1, 0, &kw, NULL, NULL, NULL);
            mmd_fill(a, d, 1, bx, sy, kw + 14.0f, 18.0f, 2.0f, th->nodeAltBg);
            mmd_stroke(a, d, 1, bx, sy, kw + 14.0f, 18.0f, 2.0f, 1.0f, th->subtleLine);
            mmd_text_centered(a, d, sev->kind, bx + (kw + 14.0f) * 0.5f, sy, 18.0f, smallSize, 1, 0, th->text);
            if (sev->text[0]) {
                char lbl[160];
                _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "[%s]", sev->text);
                mmd_text_left(a, d, lbl, bx + kw + 20.0f, sy + 13.0f, smallSize, 0, 1, th->mutedText);
            }
        } else if (ev->type == SE_NOTE) {
            float tw = 0, thh = 0, nw, nh, nx;
            mmd_measure_text(ev->text, smallSize, 0, 0, &tw, &thh, NULL, NULL);
            nw = max(72.0f, tw + 18.0f);
            nh = max(26.0f, thh + 12.0f);
            if (ev->notePos == 0) {
                nx = sd->parts[ev->from].cx - nw - 10.0f;
                if (nx < 8.0f) nx = 8.0f;
            } else if (ev->notePos == 1) {
                nx = sd->parts[ev->from].cx + 10.0f;
            } else {
                float c1 = sd->parts[ev->from].cx;
                float c2 = (ev->to >= 0) ? sd->parts[ev->to].cx : c1;
                if (fabsf(c2 - c1) + 20.0f > nw) nw = fabsf(c2 - c1) + 24.0f;
                nx = (c1 + c2) * 0.5f - nw * 0.5f;
            }
            mmd_fill(a, d, 1, nx, ev->y - 4.0f, nw, nh, 3.0f, th->nodeAltBg);
            mmd_stroke(a, d, 1, nx, ev->y - 4.0f, nw, nh, 3.0f, 1.0f, th->subtleLine);
            mmd_text_centered(a, d, ev->text, nx + nw * 0.5f, ev->y - 4.0f, nh, smallSize, 0, 0, th->mutedText);
        } else if (ev->type == SE_MSG) {
            float x1 = sd->parts[ev->from].cx;
            float x2 = sd->parts[ev->to].cx;
            float y = ev->y + 12.0f;

            if (ev->activate > 0) {
                if (actDepth[ev->to] == 0) actStartY[ev->to] = y;
                actDepth[ev->to]++;
            }

            if (ev->from == ev->to) {
                float ox = x1 + 32.0f;
                if (ev->dotted) {
                    mmd_dashed_line(a, d, 1, x1, y, ox, y, 1.2f, 4.0f, 3.0f, th->edge);
                    mmd_dashed_line(a, d, 1, ox, y, ox, y + 20.0f, 1.2f, 4.0f, 3.0f, th->edge);
                    mmd_dashed_line(a, d, 1, ox, y + 20.0f, x1, y + 20.0f, 1.2f, 4.0f, 3.0f, th->edge);
                } else {
                    mmd_line(a, d, 1, x1, y, ox, y, 1.2f, th->edge);
                    mmd_line(a, d, 1, ox, y, ox, y + 20.0f, 1.2f, th->edge);
                    mmd_line(a, d, 1, ox, y + 20.0f, x1, y + 20.0f, 1.2f, th->edge);
                }
                mmd_arrow_head(a, d, 1, ox, y + 20.0f, x1, y + 20.0f, 7.0f, 1.2f, th->edge);
                if (ev->text[0]) {
                    mmd_text_left(a, d, ev->text, x1 + 8.0f, y - 4.0f, smallSize, 0, 0, th->text);
                }
            } else {
                if (ev->dotted) {
                    mmd_dashed_line(a, d, 1, x1, y, x2, y, 1.2f, 4.5f, 3.0f, th->edge);
                } else {
                    mmd_line(a, d, 1, x1, y, x2, y, 1.2f, th->edge);
                }
                if (ev->isCross) {
                    mmd_cross_end(a, d, 1, x2, y, 4.5f, 1.4f, th->edge);
                } else {
                    mmd_arrow_head(a, d, 1, x1, y, x2, y, 7.5f, 1.2f, th->edge);
                }
                if (ev->text[0]) {
                    mmd_text_centered(a, d, ev->text, (x1 + x2) * 0.5f, y - 18.0f, 16.0f,
                                      smallSize, 0, 0, th->text);
                }
            }

            if (ev->activate < 0 && actDepth[ev->from] > 0) {
                actDepth[ev->from]--;
                if (actDepth[ev->from] == 0) {
                    float ah = max(12.0f, y - actStartY[ev->from]);
                    mmd_fill(a, d, 1, x1 - 4.0f, actStartY[ev->from], 8.0f, ah, 1.0f, th->nodeAltBg);
                    mmd_stroke(a, d, 1, x1 - 4.0f, actStartY[ev->from], 8.0f, ah, 1.0f, 1.0f, th->nodeBorder);
                }
            }
        }
    }

    /* Close any still-open activation bars */
    for (i = 0; i < sd->nparts; i++) {
        if (actDepth[i] > 0) {
            float ah = max(12.0f, (botBoxY - 12.0f) - actStartY[i]);
            mmd_fill(a, d, 1, sd->parts[i].cx - 4.0f, actStartY[i], 8.0f, ah, 1.0f, th->nodeAltBg);
            mmd_stroke(a, d, 1, sd->parts[i].cx - 4.0f, actStartY[i], 8.0f, ah, 1.0f, 1.0f, th->nodeBorder);
        }
    }

    /* Top & Bottom participant boxes */
    for (i = 0; i < sd->nparts; i++) {
        const SeqParticipant *pt = &sd->parts[i];
        float bx = pt->cx - pt->boxW * 0.5f;
        float rad = pt->isActor ? (boxH * 0.48f) : 4.0f;

        mmd_fill(a, d, 1, bx, padY, pt->boxW, boxH, rad, th->nodeBg);
        mmd_stroke(a, d, 1, bx, padY, pt->boxW, boxH, rad, 1.3f, th->nodeBorder);
        mmd_text_centered(a, d, pt->label, pt->cx, padY, boxH, fontSize, 1, 0, th->text);

        mmd_fill(a, d, 1, bx, botBoxY, pt->boxW, boxH, rad, th->nodeBg);
        mmd_stroke(a, d, 1, bx, botBoxY, pt->boxW, boxH, rad, 1.3f, th->nodeBorder);
        mmd_text_centered(a, d, pt->label, pt->cx, botBoxY, boxH, fontSize, 1, 0, th->text);
    }

    free(sd);
    if (maxWidth >= 200.0f && d->width > maxWidth) {
        mmd_scale(d, maxWidth / d->width);
    }
    return d;
}

/* ========================================================================= */
/* 6. Class Diagram Engine                                                   */
/* ========================================================================= */

typedef struct ClassBox {
    char  name[64];
    char  fields[MMD_MAX_MEMBERS][96];
    int   nfields;
    char  methods[MMD_MAX_MEMBERS][96];
    int   nmethods;
    int   layer, order;
    float x, y, w, h, hdrH, fldH, mthH;
} ClassBox;

typedef struct ClassDiag {
    ClassBox classes[MMD_MAX_CLASSES];
    int      nclasses;
    FlowEdge edges[MMD_MAX_EDGES];
    int      nedges;
} ClassDiag;

static int cd_find_or_add(ClassDiag *cd, const char *name)
{
    int i;
    if (!name || !name[0]) return -1;
    for (i = 0; i < cd->nclasses; i++) {
        if (strcmp(cd->classes[i].name, name) == 0) return i;
    }
    if (cd->nclasses >= MMD_MAX_CLASSES) return -1;
    i = cd->nclasses++;
    memset(&cd->classes[i], 0, sizeof(ClassBox));
    strncpy_s(cd->classes[i].name, sizeof(cd->classes[i].name), name, _TRUNCATE);
    return i;
}

static void cd_add_member(ClassBox *cb, const char *member)
{
    if (!cb || !member || !member[0]) return;
    if (strchr(member, '(') != NULL) {
        if (cb->nmethods < MMD_MAX_MEMBERS) {
            strncpy_s(cb->methods[cb->nmethods++], 96, member, _TRUNCATE);
        }
    } else {
        if (cb->nfields < MMD_MAX_MEMBERS) {
            strncpy_s(cb->fields[cb->nfields++], 96, member, _TRUNCATE);
        }
    }
}

static MermaidDiagram *parse_and_layout_class(Arena *a, const char *body, const char *end,
                                              float maxWidth, float baseSize,
                                              const MermaidTheme *th)
{
    ClassDiag *cd = (ClassDiag *)calloc(1, sizeof(ClassDiag));
    char line[1024];
    int curClass = -1;
    float fontSize = baseSize * 0.84f;
    float memSize = baseSize * 0.78f;
    float lineH = memSize * 1.4f;
    int i, l, maxLayer = 0;
    int *layerIdx = NULL;
    int layerCnt[MMD_MAX_CLASSES] = {0};
    float layerH[MMD_MAX_CLASSES] = {0};
    float layerW[MMD_MAX_CLASSES] = {0};
    float maxRowW = 0.0f, totalH = 0.0f;
    float pad = 24.0f, gapX = 32.0f, gapY = 44.0f;
    MermaidDiagram *d;

    if (!cd) return NULL;

    while (next_line(&body, end, line, sizeof(line))) {
        strip_comment(line);
        if (!line[0]) continue;

        if (curClass >= 0) {
            if (line[0] == '}') {
                curClass = -1;
            } else {
                cd_add_member(&cd->classes[curClass], line);
            }
            continue;
        }

        if (!ascii_nicmp(line, "class ", 6)) {
            char name[64] = {0};
            const char *rest = skip_ws(line + 6);
            const char *brace = strchr(rest, '{');
            int len = brace ? (int)(brace - rest) : (int)strlen(rest);
            clean_label(rest, len, name, sizeof(name));
            {
                int idx = cd_find_or_add(cd, name);
                if (brace && idx >= 0 && !strchr(brace + 1, '}')) {
                    curClass = idx;
                }
            }
            continue;
        }

        /* Relationship line */
        {
            static const char *rops[] = {"<|--", "--|>", "<|..", "..|>", "*--", "--*", "o--", "--o", "-->", "<--", "..>", "<..", "--", ".."};
            int oi;
            const char *hit = NULL;
            int hitIdx = -1;
            for (oi = 0; oi < (int)(sizeof(rops) / sizeof(rops[0])); oi++) {
                const char *f = strstr(line, rops[oi]);
                if (f && (!hit || f < hit)) {
                    hit = f;
                    hitIdx = oi;
                }
            }
            if (hit && cd->nedges < MMD_MAX_EDGES) {
                char lhs[64] = {0}, rhs[64] = {0}, elbl[128] = {0};
                const char *after = hit + strlen(rops[hitIdx]);
                const char *colon = strchr(after, ':');
                int u, v;
                clean_label(line, (int)(hit - line), lhs, sizeof(lhs));
                if (colon) {
                    clean_label(after, (int)(colon - after), rhs, sizeof(rhs));
                    clean_label(colon + 1, (int)strlen(colon + 1), elbl, sizeof(elbl));
                } else {
                    clean_label(after, (int)strlen(after), rhs, sizeof(rhs));
                }
                u = cd_find_or_add(cd, lhs);
                v = cd_find_or_add(cd, rhs);
                if (u >= 0 && v >= 0) {
                    FlowEdge *e = &cd->edges[cd->nedges++];
                    e->from = u;
                    e->to = v;
                    e->style = (rops[hitIdx][0] == '.' || rops[hitIdx][2] == '.') ? ES_DOTTED : ES_SOLID;
                    e->arrowStart = (rops[hitIdx][0] == '<' || rops[hitIdx][0] == '*' || rops[hitIdx][0] == 'o');
                    e->arrowEnd = (rops[hitIdx][strlen(rops[hitIdx]) - 1] == '>' ||
                                   rops[hitIdx][strlen(rops[hitIdx]) - 1] == '*' ||
                                   rops[hitIdx][strlen(rops[hitIdx]) - 1] == 'o');
                    strncpy_s(e->label, sizeof(e->label), elbl, _TRUNCATE);
                }
                continue;
            }
        }

        /* ClassName : member */
        {
            const char *colon = strchr(line, ':');
            if (colon) {
                char name[64], mem[96];
                int idx;
                clean_label(line, (int)(colon - line), name, sizeof(name));
                clean_label(colon + 1, (int)strlen(colon + 1), mem, sizeof(mem));
                idx = cd_find_or_add(cd, name);
                if (idx >= 0) cd_add_member(&cd->classes[idx], mem);
            }
        }
    }

    if (cd->nclasses == 0) {
        free(cd);
        return NULL;
    }

    /* Measure class boxes */
    for (i = 0; i < cd->nclasses; i++) {
        ClassBox *cb = &cd->classes[i];
        float w = 0;
        int m;
        mmd_measure_text(cb->name, fontSize, 1, 0, &w, NULL, NULL, NULL);
        w += 28.0f;
        for (m = 0; m < cb->nfields; m++) {
            float mw = 0;
            mmd_measure_text(cb->fields[m], memSize, 0, 0, &mw, NULL, NULL, NULL);
            if (mw + 24.0f > w) w = mw + 24.0f;
        }
        for (m = 0; m < cb->nmethods; m++) {
            float mw = 0;
            mmd_measure_text(cb->methods[m], memSize, 0, 0, &mw, NULL, NULL, NULL);
            if (mw + 24.0f > w) w = mw + 24.0f;
        }
        if (w < 110.0f) w = 110.0f;
        cb->w = w;
        cb->hdrH = 28.0f;
        cb->fldH = cb->nfields > 0 ? ((float)cb->nfields * lineH + 10.0f) : 0.0f;
        cb->mthH = cb->nmethods > 0 ? ((float)cb->nmethods * lineH + 10.0f) : 0.0f;
        cb->h = cb->hdrH + cb->fldH + cb->mthH;
    }

    /* Simple layering by edges */
    layerIdx = (int *)calloc((size_t)MMD_MAX_CLASSES * (size_t)MMD_MAX_CLASSES, sizeof(int));
    if (!layerIdx) { free(cd); return NULL; }
    for (i = 0; i < cd->nedges; i++) {
        int u = cd->edges[i].from, v = cd->edges[i].to;
        if (u != v && cd->classes[v].layer <= cd->classes[u].layer && cd->classes[u].layer + 1 < MMD_MAX_CLASSES) {
            cd->classes[v].layer = cd->classes[u].layer + 1;
        }
    }
    for (i = 0; i < cd->nclasses; i++) {
        int ly = cd->classes[i].layer;
        if (ly > maxLayer) maxLayer = ly;
        layerIdx[ly * MMD_MAX_CLASSES + layerCnt[ly]++] = i;
    }

    for (l = 0; l <= maxLayer; l++) {
        float rw = 0, rh = 0;
        for (i = 0; i < layerCnt[l]; i++) {
            ClassBox *cb = &cd->classes[layerIdx[l * MMD_MAX_CLASSES + i]];
            rw += cb->w + (i > 0 ? gapX : 0.0f);
            if (cb->h > rh) rh = cb->h;
        }
        layerW[l] = rw;
        layerH[l] = rh;
        if (rw > maxRowW) maxRowW = rw;
        totalH += rh + (l > 0 ? gapY : 0.0f);
    }

    {
        float y = pad;
        for (l = 0; l <= maxLayer; l++) {
            float x = pad + (maxRowW - layerW[l]) * 0.5f;
            for (i = 0; i < layerCnt[l]; i++) {
                ClassBox *cb = &cd->classes[layerIdx[l * MMD_MAX_CLASSES + i]];
                cb->x = x;
                cb->y = y;
                x += cb->w + gapX;
            }
            y += layerH[l] + gapY;
        }
    }
    free(layerIdx);

    d = mmd_new(a);
    d->width = max(200.0f, maxRowW + pad * 2.0f);
    d->height = max(80.0f, totalH + pad * 2.0f);

    mmd_fill(a, d, 0, 0, 0, d->width, d->height, 6.0f, th->canvasBg);
    mmd_stroke(a, d, 1, 0, 0, d->width, d->height, 6.0f, 1.0f, th->canvasBorder);

    /* Relationships */
    for (i = 0; i < cd->nedges; i++) {
        const FlowEdge *e = &cd->edges[i];
        const ClassBox *fn = &cd->classes[e->from];
        const ClassBox *tn = &cd->classes[e->to];
        float x1 = fn->x + fn->w * 0.5f, y1 = fn->y + fn->h;
        float x2 = tn->x + tn->w * 0.5f, y2 = tn->y;
        if (tn->layer == fn->layer) {
            if (tn->x > fn->x) { x1 = fn->x + fn->w; y1 = fn->y + fn->h * 0.5f; x2 = tn->x; y2 = tn->y + tn->h * 0.5f; }
            else { x1 = fn->x; y1 = fn->y + fn->h * 0.5f; x2 = tn->x + tn->w; y2 = tn->y + tn->h * 0.5f; }
        }
        if (e->style == ES_DOTTED) mmd_dashed_line(a, d, 1, x1, y1, x2, y2, 1.2f, 4.5f, 3.0f, th->edge);
        else mmd_line(a, d, 1, x1, y1, x2, y2, 1.2f, th->edge);
        if (e->arrowEnd) mmd_arrow_head(a, d, 1, x1, y1, x2, y2, 7.5f, 1.2f, th->edge);
        if (e->arrowStart) mmd_arrow_head(a, d, 1, x2, y2, x1, y1, 7.5f, 1.2f, th->edge);
        if (e->label[0]) {
            float ltw = 0, lth = 0;
            float mx = (x1 + x2) * 0.5f, my = (y1 + y2) * 0.5f;
            mmd_measure_text(e->label, memSize, 0, 0, &ltw, &lth, NULL, NULL);
            mmd_fill(a, d, 1, mx - ltw * 0.5f - 4.0f, my - lth * 0.5f - 2.0f, ltw + 8.0f, lth + 4.0f, 3.0f, th->labelBg);
            mmd_text_centered(a, d, e->label, mx, my - lth * 0.5f, lth, memSize, 0, 0, th->mutedText);
        }
    }

    /* Class boxes */
    for (i = 0; i < cd->nclasses; i++) {
        const ClassBox *cb = &cd->classes[i];
        float y = cb->y;
        int m;
        mmd_fill(a, d, 1, cb->x, cb->y, cb->w, cb->h, 3.0f, th->nodeBg);
        mmd_fill(a, d, 1, cb->x, cb->y, cb->w, cb->hdrH, 3.0f, th->nodeAltBg);
        mmd_stroke(a, d, 1, cb->x, cb->y, cb->w, cb->h, 3.0f, 1.3f, th->nodeBorder);
        mmd_text_centered(a, d, cb->name, cb->x + cb->w * 0.5f, cb->y, cb->hdrH, fontSize, 1, 0, th->text);
        y += cb->hdrH;

        if (cb->nfields > 0) {
            mmd_line(a, d, 1, cb->x, y, cb->x + cb->w, y, 1.0f, th->subtleLine);
            for (m = 0; m < cb->nfields; m++) {
                mmd_text_left(a, d, cb->fields[m], cb->x + 10.0f, y + 5.0f + (float)m * lineH + memSize * 0.85f,
                              memSize, 0, 0, th->text);
            }
            y += cb->fldH;
        }
        if (cb->nmethods > 0) {
            mmd_line(a, d, 1, cb->x, y, cb->x + cb->w, y, 1.0f, th->subtleLine);
            for (m = 0; m < cb->nmethods; m++) {
                mmd_text_left(a, d, cb->methods[m], cb->x + 10.0f, y + 5.0f + (float)m * lineH + memSize * 0.85f,
                              memSize, 0, 0, th->text);
            }
        }
    }

    free(cd);
    if (maxWidth >= 200.0f && d->width > maxWidth) {
        mmd_scale(d, maxWidth / d->width);
    }
    return d;
}

/* ========================================================================= */
/* 7. Pie Chart (Monochrome Stacked Proportion Bar + Itemized Breakdown)     */
/* ========================================================================= */

typedef struct PieItem {
    char   label[128];
    double value;
} PieItem;

static MermaidDiagram *parse_and_layout_pie(Arena *a, const char *headerRest,
                                            const char *body, const char *end,
                                            float maxWidth, float baseSize,
                                            const MermaidTheme *th)
{
    PieItem items[MMD_MAX_PIE_ITEMS];
    int nitems = 0, i;
    char title[128] = {0};
    char line[512];
    double total = 0.0;
    float w = min(maxWidth > 260.0f ? maxWidth : 520.0f, 560.0f);
    float pad = 20.0f;
    float fontSize = baseSize * 0.84f;
    float smallSize = baseSize * 0.78f;
    float barH = 22.0f;
    float rowH = 24.0f;
    float curY = pad;
    float barX = pad, barW = w - pad * 2.0f;
    MermaidDiagram *d;

    if (headerRest && headerRest[0]) {
        const char *tp = strstr(headerRest, "title ");
        if (tp) clean_label(tp + 6, (int)strlen(tp + 6), title, sizeof(title));
    }

    while (next_line(&body, end, line, sizeof(line))) {
        strip_comment(line);
        if (!line[0]) continue;
        if (!ascii_nicmp(line, "title ", 6)) {
            clean_label(line + 6, (int)strlen(line + 6), title, sizeof(title));
            continue;
        }
        if (line[0] == '"' && nitems < MMD_MAX_PIE_ITEMS) {
            const char *q2 = strchr(line + 1, '"');
            if (q2) {
                const char *colon = strchr(q2 + 1, ':');
                if (colon) {
                    double v = strtod(colon + 1, NULL);
                    if (isfinite(v) && v > 0.0 && v <= 1e15) {
                        clean_label(line + 1, (int)(q2 - (line + 1)), items[nitems].label, sizeof(items[nitems].label));
                        items[nitems].value = v;
                        total += v;
                        nitems++;
                    }
                }
            }
        }
    }

    if (nitems == 0 || total <= 0.0) return NULL;

    d = mmd_new(a);
    d->width = w;
    d->height = pad * 2.0f + (title[0] ? 26.0f : 0.0f) + barH + 16.0f + (float)nitems * rowH;

    mmd_fill(a, d, 0, 0, 0, d->width, d->height, 6.0f, th->canvasBg);
    mmd_stroke(a, d, 1, 0, 0, d->width, d->height, 6.0f, 1.0f, th->canvasBorder);

    if (title[0]) {
        mmd_text_centered(a, d, title, d->width * 0.5f, curY, 20.0f, baseSize * 0.94f, 1, 0, th->text);
        curY += 26.0f;
    }

    /* Stacked monochrome bar */
    {
        float sx = barX;
        for (i = 0; i < nitems; i++) {
            float segW = (float)((items[i].value / total) * (double)barW);
            if (i == nitems - 1) segW = (barX + barW) - sx;
            if (segW > 0.5f) {
                mmd_fill(a, d, 1, sx, curY, segW, barH, 0.0f, th->ramp[i % 6]);
            }
            sx += segW;
        }
        mmd_stroke(a, d, 1, barX, curY, barW, barH, 0.0f, 1.0f, th->nodeBorder);
    }
    curY += barH + 16.0f;

    /* Itemized rows */
    for (i = 0; i < nitems; i++) {
        double pct = (items[i].value / total) * 100.0;
        char statBuf[64];
        float statW = 0;
        _snprintf_s(statBuf, sizeof(statBuf), _TRUNCATE, "%.1f%% (%.4g)", pct, items[i].value);
        mmd_measure_text(statBuf, smallSize, 0, 0, &statW, NULL, NULL, NULL);

        mmd_fill(a, d, 1, barX, curY + 4.0f, 12.0f, 12.0f, 2.0f, th->ramp[i % 6]);
        mmd_stroke(a, d, 1, barX, curY + 4.0f, 12.0f, 12.0f, 2.0f, 0.8f, th->nodeBorder);
        mmd_text_left(a, d, items[i].label, barX + 18.0f, curY + 14.0f, fontSize, 0, 0, th->text);
        mmd_text_left(a, d, statBuf, barX + barW - statW, curY + 14.0f, smallSize, 0, 0, th->mutedText);
        curY += rowH;
    }

    return d;
}

/* ========================================================================= */
/* 7b. Entity-Relationship Diagram (erDiagram)                               */
/* ========================================================================= */

typedef enum ErCard {
    ER_ONE = 0,     /* || */
    ER_ZERO_ONE,    /* |o or o| */
    ER_ONE_MANY,    /* }| or |{ */
    ER_ZERO_MANY    /* }o or o{ */
} ErCard;

typedef struct ErAttr {
    char type[40];
    char name[64];
    char key[24];
} ErAttr;

typedef struct ErEntity {
    char   name[64];
    ErAttr attrs[MMD_MAX_MEMBERS];
    int    nattrs;
    int    layer;
    float  x, y, w, h, hdrH, typeColW, nameColW, keyColW;
} ErEntity;

typedef struct ErRel {
    int  from;
    int  to;
    int  leftCard;
    int  rightCard;
    int  dotted;
    char label[128];
} ErRel;

typedef struct ErDiag {
    int      dir;
    ErEntity ents[MMD_MAX_CLASSES];
    int      nents;
    ErRel    rels[MMD_MAX_EDGES];
    int      nrels;
} ErDiag;

static int er_find_or_add(ErDiag *er, const char *name)
{
    int i;
    if (!name || !name[0]) return -1;
    for (i = 0; i < er->nents; i++) {
        if (strcmp(er->ents[i].name, name) == 0) return i;
    }
    if (er->nents >= MMD_MAX_CLASSES) return -1;
    i = er->nents++;
    memset(&er->ents[i], 0, sizeof(ErEntity));
    strncpy_s(er->ents[i].name, sizeof(er->ents[i].name), name, _TRUNCATE);
    return i;
}

static int parse_er_card_token(const char *s, int isRight)
{
    if (!isRight) {
        if (s[0] == '|' && s[1] == '|') return ER_ONE;
        if ((s[0] == '|' && s[1] == 'o') || (s[0] == 'o' && s[1] == '|')) return ER_ZERO_ONE;
        if (s[0] == '}' && s[1] == '|') return ER_ONE_MANY;
        if (s[0] == '}' && s[1] == 'o') return ER_ZERO_MANY;
    } else {
        if (s[0] == '|' && s[1] == '|') return ER_ONE;
        if ((s[0] == 'o' && s[1] == '|') || (s[0] == '|' && s[1] == 'o')) return ER_ZERO_ONE;
        if (s[0] == '|' && s[1] == '{') return ER_ONE_MANY;
        if (s[0] == 'o' && s[1] == '{') return ER_ZERO_MANY;
    }
    return -1;
}

static void draw_er_card(Arena *a, MermaidDiagram *d,
                         float xFrom, float yFrom, float xAt, float yAt,
                         int card, const MermaidTheme *th)
{
    float dx = xAt - xFrom, dy = yAt - yFrom;
    float dist = sqrtf(dx * dx + dy * dy);
    float ux, uy, px, py;
    float lw = 1.2f;
    if (dist < 1.0f) return;
    ux = dx / dist;
    uy = dy / dist;
    px = -uy;
    py = ux;

    if (card == ER_ONE) {
        float bx1 = xAt - ux * 5.5f, by1 = yAt - uy * 5.5f;
        float bx2 = xAt - ux * 10.0f, by2 = yAt - uy * 10.0f;
        mmd_line(a, d, 1, bx1 + px * 4.5f, by1 + py * 4.5f, bx1 - px * 4.5f, by1 - py * 4.5f, lw, th->edge);
        mmd_line(a, d, 1, bx2 + px * 4.5f, by2 + py * 4.5f, bx2 - px * 4.5f, by2 - py * 4.5f, lw, th->edge);
    } else if (card == ER_ZERO_ONE) {
        float bx1 = xAt - ux * 5.5f, by1 = yAt - uy * 5.5f;
        float cx = xAt - ux * 13.5f, cy = yAt - uy * 13.5f;
        mmd_line(a, d, 1, bx1 + px * 4.5f, by1 + py * 4.5f, bx1 - px * 4.5f, by1 - py * 4.5f, lw, th->edge);
        mmd_disc(a, d, 1, cx - 3.3f, cy - 3.3f, 6.6f, 6.6f, th->canvasBg);
        mmd_circle(a, d, 1, cx - 3.3f, cy - 3.3f, 6.6f, 6.6f, lw, th->edge);
    } else if (card == ER_ONE_MANY) {
        float fx = xAt - ux * 9.5f, fy = yAt - uy * 9.5f;
        float tx = xAt - ux * 12.0f, ty = yAt - uy * 12.0f;
        mmd_line(a, d, 1, fx, fy, xAt + px * 5.5f, yAt + py * 5.5f, lw, th->edge);
        mmd_line(a, d, 1, fx, fy, xAt - px * 5.5f, yAt - py * 5.5f, lw, th->edge);
        mmd_line(a, d, 1, tx + px * 4.5f, ty + py * 4.5f, tx - px * 4.5f, ty - py * 4.5f, lw, th->edge);
    } else if (card == ER_ZERO_MANY) {
        float fx = xAt - ux * 9.5f, fy = yAt - uy * 9.5f;
        float cx = xAt - ux * 16.0f, cy = yAt - uy * 16.0f;
        mmd_line(a, d, 1, fx, fy, xAt + px * 5.5f, yAt + py * 5.5f, lw, th->edge);
        mmd_line(a, d, 1, fx, fy, xAt - px * 5.5f, yAt - py * 5.5f, lw, th->edge);
        mmd_disc(a, d, 1, cx - 3.3f, cy - 3.3f, 6.6f, 6.6f, th->canvasBg);
        mmd_circle(a, d, 1, cx - 3.3f, cy - 3.3f, 6.6f, 6.6f, lw, th->edge);
    }
}

static MermaidDiagram *parse_and_layout_er(Arena *a, const char *body, const char *end,
                                           float maxWidth, float baseSize,
                                           const MermaidTheme *th)
{
    ErDiag *er = (ErDiag *)calloc(1, sizeof(ErDiag));
    char line[1024];
    int curEnt = -1;
    float fontSize = mmd_snap_font(baseSize * 0.87f);
    float attrSize = mmd_snap_font(baseSize * 0.80f);
    float badgeSize = mmd_snap_font(baseSize * 0.68f);
    float rowH = 24.0f;
    int i, l, maxLayer = 0;
    int *layerIdx = NULL;
    int layerCnt[MMD_MAX_CLASSES] = {0};
    float layerMain[MMD_MAX_CLASSES] = {0};
    float layerCross[MMD_MAX_CLASSES] = {0};
    float maxCross = 0.0f, totalMain = 0.0f;
    float pad = 28.0f, gapMain = 80.0f, gapCross = 44.0f;
    int isHoriz;
    MermaidDiagram *d;

    if (!er) return NULL;
    er->dir = FD_TD;

    while (next_line(&body, end, line, sizeof(line))) {
        strip_comment(line);
        if (!line[0]) continue;

        if (curEnt >= 0) {
            if (line[0] == '}') {
                curEnt = -1;
            } else if (er->ents[curEnt].nattrs < MMD_MAX_MEMBERS) {
                /* Format: type name [PK|FK|UK] ["comment"] */
                ErAttr *at = &er->ents[curEnt].attrs[er->ents[curEnt].nattrs];
                const char *p = skip_ws(line);
                const char *s1, *s2;
                memset(at, 0, sizeof(*at));
                s1 = p;
                while (*p && *p != ' ' && *p != '\t') p++;
                clean_label(s1, (int)(p - s1), at->type, sizeof(at->type));
                p = skip_ws(p);
                s2 = p;
                while (*p && *p != ' ' && *p != '\t') p++;
                clean_label(s2, (int)(p - s2), at->name, sizeof(at->name));
                p = skip_ws(p);
                if (*p && *p != '"') {
                    const char *s3 = p;
                    while (*p && *p != ' ' && *p != '\t' && *p != '"') p++;
                    clean_label(s3, (int)(p - s3), at->key, sizeof(at->key));
                }
                if (at->type[0] || at->name[0]) er->ents[curEnt].nattrs++;
            }
            continue;
        }

        if (!ascii_nicmp(line, "direction ", 10)) {
            const char *dv = skip_ws(line + 10);
            if (!ascii_nicmp(dv, "LR", 2)) er->dir = FD_LR;
            else er->dir = FD_TD;
            continue;
        }

        /* Entity block: ENTITY { */
        {
            const char *brace = strchr(line, '{');
            /* Make sure '{' is not part of a relationship operator like --o{ or --|{ */
            if (brace && (brace == line || (brace[-1] != 'o' && brace[-1] != '|'))) {
                char ename[64] = {0};
                int idx;
                clean_label(line, (int)(brace - line), ename, sizeof(ename));
                idx = er_find_or_add(er, ename);
                if (idx >= 0 && !strchr(brace + 1, '}')) {
                    curEnt = idx;
                }
                continue;
            }
        }

        /* Relationship: ENT1 <lcard><-- or ..><rcard> ENT2 : label */
        {
            const char *mid = strstr(line, "--");
            int dotted = 0;
            if (!mid) {
                mid = strstr(line, "..");
                dotted = 1;
            }
            if (mid && mid >= line + 2 && mid[2] && mid[3] && er->nrels < MMD_MAX_EDGES) {
                int lc = parse_er_card_token(mid - 2, 0);
                int rc = parse_er_card_token(mid + 2, 1);
                if (lc >= 0 && rc >= 0) {
                    char lhs[64] = {0}, rhs[64] = {0}, rlbl[128] = {0};
                    const char *after = mid + 4;
                    const char *colon = strchr(after, ':');
                    int u, v;
                    clean_label(line, (int)((mid - 2) - line), lhs, sizeof(lhs));
                    if (colon) {
                        clean_label(after, (int)(colon - after), rhs, sizeof(rhs));
                        clean_label(colon + 1, (int)strlen(colon + 1), rlbl, sizeof(rlbl));
                    } else {
                        clean_label(after, (int)strlen(after), rhs, sizeof(rhs));
                    }
                    u = er_find_or_add(er, lhs);
                    v = er_find_or_add(er, rhs);
                    if (u >= 0 && v >= 0) {
                        ErRel *r = &er->rels[er->nrels++];
                        r->from = u;
                        r->to = v;
                        r->leftCard = lc;
                        r->rightCard = rc;
                        r->dotted = dotted;
                        strncpy_s(r->label, sizeof(r->label), rlbl, _TRUNCATE);
                    }
                }
            }
        }
    }

    if (er->nents == 0) {
        free(er);
        return NULL;
    }

    isHoriz = (er->dir == FD_LR);

    /* Measure entity boxes */
    for (i = 0; i < er->nents; i++) {
        ErEntity *en = &er->ents[i];
        float hw = 0, twMax = 0, nwMax = 0, kwMax = 0, rowW;
        int m;
        mmd_measure_text(en->name, fontSize, 1, 0, &hw, NULL, NULL, NULL);
        for (m = 0; m < en->nattrs; m++) {
            float tw = 0, nw = 0, kw = 0;
            mmd_measure_text(en->attrs[m].type, attrSize, 0, 0, &tw, NULL, NULL, NULL);
            mmd_measure_text(en->attrs[m].name, attrSize, 0, 0, &nw, NULL, NULL, NULL);
            if (en->attrs[m].key[0]) {
                mmd_measure_text(en->attrs[m].key, badgeSize, 1, 0, &kw, NULL, NULL, NULL);
                kw += 10.0f; /* badge horizontal padding */
            }
            if (tw > twMax) twMax = tw;
            if (nw > nwMax) nwMax = nw;
            if (kw > kwMax) kwMax = kw;
        }
        en->typeColW = twMax;
        en->nameColW = nwMax;
        en->keyColW = kwMax;
        rowW = (en->nattrs > 0)
            ? (28.0f + twMax + 16.0f + nwMax + (kwMax > 0.0f ? (16.0f + kwMax) : 0.0f))
            : 0.0f;
        en->w = max(144.0f, max(hw + 36.0f, rowW));
        en->hdrH = 32.0f;
        en->h = en->hdrH + (en->nattrs > 0 ? ((float)en->nattrs * rowH + 6.0f) : 2.0f);
    }

    /* Layering */
    layerIdx = (int *)calloc((size_t)MMD_MAX_CLASSES * (size_t)MMD_MAX_CLASSES, sizeof(int));
    if (!layerIdx) { free(er); return NULL; }
    for (i = 0; i < er->nrels; i++) {
        int u = er->rels[i].from, v = er->rels[i].to;
        if (u != v && er->ents[v].layer <= er->ents[u].layer && er->ents[u].layer + 1 < MMD_MAX_CLASSES) {
            er->ents[v].layer = er->ents[u].layer + 1;
        }
    }
    for (i = 0; i < er->nents; i++) {
        int ly = er->ents[i].layer;
        if (ly > maxLayer) maxLayer = ly;
        layerIdx[ly * MMD_MAX_CLASSES + layerCnt[ly]++] = i;
    }

    for (l = 0; l <= maxLayer; l++) {
        float mMax = 0, cSum = 0;
        for (i = 0; i < layerCnt[l]; i++) {
            ErEntity *en = &er->ents[layerIdx[l * MMD_MAX_CLASSES + i]];
            float ms = isHoriz ? en->w : en->h;
            float cs = isHoriz ? en->h : en->w;
            if (ms > mMax) mMax = ms;
            cSum += cs + (i > 0 ? gapCross : 0.0f);
        }
        layerMain[l] = mMax;
        layerCross[l] = cSum;
        if (cSum > maxCross) maxCross = cSum;
        totalMain += mMax + (l > 0 ? gapMain : 0.0f);
    }

    {
        float mCur = pad;
        for (l = 0; l <= maxLayer; l++) {
            float cCur = pad + (maxCross - layerCross[l]) * 0.5f;
            for (i = 0; i < layerCnt[l]; i++) {
                ErEntity *en = &er->ents[layerIdx[l * MMD_MAX_CLASSES + i]];
                if (isHoriz) {
                    en->x = mCur + (layerMain[l] - en->w) * 0.5f;
                    en->y = cCur;
                    cCur += en->h + gapCross;
                } else {
                    en->x = cCur;
                    en->y = mCur + (layerMain[l] - en->h) * 0.5f;
                    cCur += en->w + gapCross;
                }
            }
            mCur += layerMain[l] + gapMain;
        }
    }
    free(layerIdx);

    d = mmd_new(a);
    d->width = max(200.0f, (isHoriz ? totalMain : maxCross) + pad * 2.0f);
    d->height = max(80.0f, (isHoriz ? maxCross : totalMain) + pad * 2.0f);

    mmd_fill(a, d, 0, 0, 0, d->width, d->height, 6.0f, th->canvasBg);
    mmd_stroke(a, d, 1, 0, 0, d->width, d->height, 6.0f, 1.0f, th->canvasBorder);

    /* Relationships with Crow's Foot markers */
    for (i = 0; i < er->nrels; i++) {
        const ErRel *r = &er->rels[i];
        const ErEntity *fn = &er->ents[r->from];
        const ErEntity *tn = &er->ents[r->to];
        float x1, y1, x2, y2, mx, my;

        if (isHoriz || tn->layer == fn->layer) {
            if (tn->x >= fn->x) {
                x1 = fn->x + fn->w; y1 = fn->y + fn->h * 0.5f;
                x2 = tn->x;         y2 = tn->y + tn->h * 0.5f;
            } else {
                x1 = fn->x;         y1 = fn->y + fn->h * 0.5f;
                x2 = tn->x + tn->w; y2 = tn->y + tn->h * 0.5f;
            }
        } else if (tn->y >= fn->y) {
            x1 = fn->x + fn->w * 0.5f; y1 = fn->y + fn->h;
            x2 = tn->x + tn->w * 0.5f; y2 = tn->y;
        } else {
            x1 = fn->x + fn->w * 0.5f; y1 = fn->y;
            x2 = tn->x + tn->w * 0.5f; y2 = tn->y + tn->h;
        }

        if (r->dotted) mmd_dashed_line(a, d, 1, x1, y1, x2, y2, 1.25f, 4.5f, 3.0f, th->edge);
        else mmd_line(a, d, 1, x1, y1, x2, y2, 1.25f, th->edge);

        draw_er_card(a, d, x2, y2, x1, y1, r->leftCard, th);
        draw_er_card(a, d, x1, y1, x2, y2, r->rightCard, th);

        if (r->label[0]) {
            float ltw = 0, lth = 0;
            mx = (x1 + x2) * 0.5f;
            my = (y1 + y2) * 0.5f;
            mmd_measure_text(r->label, attrSize, 0, 0, &ltw, &lth, NULL, NULL);
            mmd_fill(a, d, 1, mx - ltw * 0.5f - 4.0f, my - lth * 0.5f - 2.0f,
                     ltw + 8.0f, lth + 4.0f, 3.0f, th->labelBg);
            mmd_text_centered(a, d, r->label, mx, my - lth * 0.5f, lth, attrSize, 0, 0, th->mutedText);
        }
    }

    /* Entity boxes */
    for (i = 0; i < er->nents; i++) {
        const ErEntity *en = &er->ents[i];
        int m;
        mmd_fill(a, d, 1, en->x, en->y, en->w, en->h, 5.0f, th->nodeBg);
        mmd_fill(a, d, 1, en->x, en->y, en->w, en->hdrH, 5.0f, th->nodeAltBg);
        if (en->nattrs > 0) {
            /* Square off bottom corners of header band */
            mmd_fill(a, d, 1, en->x, en->y + en->hdrH - 5.0f, en->w, 5.0f, 0.0f, th->nodeAltBg);
        }
        mmd_text_centered(a, d, en->name, en->x + en->w * 0.5f, en->y, en->hdrH, fontSize, 1, 0, th->text);

        if (en->nattrs > 0) {
            float ay = en->y + en->hdrH;
            mmd_line(a, d, 1, en->x, ay, en->x + en->w, ay, 1.0f, th->canvasBorder);
            for (m = 0; m < en->nattrs; m++) {
                float ry = ay + 3.0f + (float)m * rowH;
                float by = ry + (rowH - attrSize) * 0.5f + attrSize * 0.82f;
                if (m > 0) {
                    mmd_line(a, d, 1, en->x + 10.0f, ry, en->x + en->w - 10.0f, ry, 0.7f, th->canvasBorder);
                }
                mmd_text_left(a, d, en->attrs[m].type, en->x + 14.0f, by, attrSize, 0, 0, th->mutedText);
                mmd_text_left(a, d, en->attrs[m].name, en->x + 14.0f + en->typeColW + 16.0f, by, attrSize, 0, 0, th->text);
                if (en->attrs[m].key[0]) {
                    float kw = 0;
                    float bw, bh = 16.0f, bx, btop;
                    mmd_measure_text(en->attrs[m].key, badgeSize, 1, 0, &kw, NULL, NULL, NULL);
                    bw = kw + 10.0f;
                    bx = en->x + en->w - 12.0f - bw;
                    btop = ry + (rowH - bh) * 0.5f;
                    mmd_fill(a, d, 1, bx, btop, bw, bh, 3.0f, th->nodeAltBg);
                    mmd_stroke(a, d, 1, bx, btop, bw, bh, 3.0f, 0.8f, th->canvasBorder);
                    mmd_text_centered(a, d, en->attrs[m].key, bx + bw * 0.5f, btop, bh, badgeSize, 1, 0, th->mutedText);
                }
            }
        }
        mmd_stroke(a, d, 1, en->x, en->y, en->w, en->h, 5.0f, 1.25f, th->nodeBorder);
    }

    free(er);
    if (maxWidth >= 200.0f && d->width > maxWidth) {
        mmd_scale(d, maxWidth / d->width);
    }
    return d;
}

/* ========================================================================= */
/* 8. Public Entry Points                                                    */
/* ========================================================================= */

MermaidDiagram *mermaid_layout(Arena *arena, const char *src, int len,
                               float maxWidth, float baseSize, const MermaidTheme *th)
{
    const char *p, *end;
    char firstLine[256];
    MermaidTheme fallbackTh;

    if (!arena || !src || len <= 0) return NULL;
    if (!th) {
        mermaid_theme_init(&fallbackTh, 0);
        th = &fallbackTh;
    }
    if (baseSize < 8.0f) baseSize = 14.0f;

    p = src;
    end = src + len;

    /* Find first non-empty, non-comment header line */
    firstLine[0] = 0;
    while (next_line(&p, end, firstLine, sizeof(firstLine))) {
        strip_comment(firstLine);
        if (firstLine[0]) break;
    }
    if (!firstLine[0]) return NULL;

    /* Flowchart / Graph */
    if (!ascii_nicmp(firstLine, "graph", 5) && (firstLine[5] == ' ' || firstLine[5] == '\t' || firstLine[5] == 0)) {
        const char *dv = skip_ws(firstLine + 5);
        int dir = FD_TD;
        if (!ascii_nicmp(dv, "LR", 2)) dir = FD_LR;
        else if (!ascii_nicmp(dv, "RL", 2)) dir = FD_RL;
        else if (!ascii_nicmp(dv, "BT", 2)) dir = FD_BT;
        return parse_and_layout_flowchart(arena, p, end, dir, maxWidth, baseSize, th);
    }
    if (!ascii_nicmp(firstLine, "flowchart", 9) && (firstLine[9] == ' ' || firstLine[9] == '\t' || firstLine[9] == 0)) {
        const char *dv = skip_ws(firstLine + 9);
        int dir = FD_TD;
        if (!ascii_nicmp(dv, "LR", 2)) dir = FD_LR;
        else if (!ascii_nicmp(dv, "RL", 2)) dir = FD_RL;
        else if (!ascii_nicmp(dv, "BT", 2)) dir = FD_BT;
        return parse_and_layout_flowchart(arena, p, end, dir, maxWidth, baseSize, th);
    }

    /* Sequence Diagram */
    if (!ascii_nicmp(firstLine, "sequenceDiagram", 15)) {
        return parse_and_layout_sequence(arena, p, end, maxWidth, baseSize, th);
    }

    /* State Diagram */
    if (!ascii_nicmp(firstLine, "stateDiagram", 12)) {
        return parse_and_layout_state(arena, p, end, maxWidth, baseSize, th);
    }

    /* Class Diagram */
    if (!ascii_nicmp(firstLine, "classDiagram", 12)) {
        return parse_and_layout_class(arena, p, end, maxWidth, baseSize, th);
    }

    /* ER Diagram */
    if (!ascii_nicmp(firstLine, "erDiagram", 9)) {
        return parse_and_layout_er(arena, p, end, maxWidth, baseSize, th);
    }

    /* Pie Chart */
    if (!ascii_nicmp(firstLine, "pie", 3) && (firstLine[3] == ' ' || firstLine[3] == '\t' || firstLine[3] == 0)) {
        return parse_and_layout_pie(arena, firstLine + 3, p, end, maxWidth, baseSize, th);
    }

    return NULL;
}

static Item *mmd_layout_push_item(Layout *L, int type, int layer, int page)
{
    Item *it;
    if (L->nitems == L->capitems) {
        int nc = L->capitems ? L->capitems * 2 : 256;
        Item *ni = (Item *)arena_alloc(&L->arena, (size_t)nc * sizeof(Item));
        if (L->nitems) memcpy(ni, L->items, (size_t)L->nitems * sizeof(Item));
        L->items = ni;
        L->capitems = nc;
    }
    it = &L->items[L->nitems++];
    memset(it, 0, sizeof *it);
    it->type = (uint8_t)type;
    it->layer = (uint8_t)layer;
    it->page = page;
    return it;
}

static int mmd_layout_append_cp(Layout *L, uint32_t cp)
{
    char u8[4];
    int n = utf8_encode(cp, u8);
    int off = L->textlen;
    if (L->textlen + n + 2 > L->textcap) {
        int nc = L->textcap ? L->textcap * 2 : 512;
        char *nt;
        while (nc < L->textlen + n + 2) {
            if (nc > INT_MAX / 2) { nc = L->textlen + n + 2; break; }
            nc *= 2;
        }
        nt = (char *)realloc(L->text, (size_t)nc);
        if (!nt) return off;
        L->text = nt;
        L->textcap = nc;
    }
    memcpy(L->text + L->textlen, u8, (size_t)n);
    L->textlen += n;
    L->text[L->textlen] = 0;
    return off;
}

static void mmd_emit_text(Layout *L, int page, float x, float baselineY,
                          float size, int bold, int italic, int centered, float maxW,
                          uint32_t color, const char *text)
{
    int len = text ? (int)strlen(text) : 0;
    int pos = 0;
    float sz = (size < 5.5f) ? 5.5f : size;
    float actualW;
    float curX;

    if (len <= 0) return;
    actualW = mmd_measure_line_exact(text, len, sz, bold, italic, NULL, NULL);
    if (maxW > 0.0f && actualW > maxW) {
        sz = sz * (maxW / actualW);
        if (sz < 4.5f) sz = 4.5f;
        actualW = mmd_measure_line_exact(text, len, sz, bold, italic, NULL, NULL);
    }
    curX = centered ? (x - actualW * 0.5f) : x;

    while (pos < len) {
        uint16_t gids[256];
        float dxs[256];
        int toffs[256];
        int n = 0;
        Font *runFont = NULL;
        float runStartX = curX;

        while (pos < len && n < 256) {
            int savePos = pos;
            uint32_t cp = utf8_next(text, len, &pos);
            int gid = 0;
            Font *f = font_resolve(FAM_BODY, bold, italic, cp, &gid);
            float adv;
            if (!f) {
                curX += sz * 0.5f;
                continue;
            }
            if (!runFont) {
                runFont = f;
            } else if (f != runFont) {
                pos = savePos;
                break;
            }
            adv = mmd_glyph_adv(f, gid, cp, sz);
            gids[n] = (uint16_t)gid;
            dxs[n] = curX - runStartX;
            toffs[n] = mmd_layout_append_cp(L, cp);
            curX += adv;
            n++;
        }

        if (n > 0 && runFont) {
            Item *it = mmd_layout_push_item(L, IT_GLYPHS, 1, page);
            it->x = runStartX;
            it->y = baselineY;
            it->w = curX - runStartX;
            it->h = sz * 1.25f;
            it->size = sz;
            it->font = runFont;
            it->color = color;
            it->link = -1;
            it->n = n;
            it->gids = (uint16_t *)arena_alloc(&L->arena, (size_t)n * sizeof(uint16_t));
            it->dx   = (float *)arena_alloc(&L->arena, (size_t)n * sizeof(float));
            it->toff = (int *)arena_alloc(&L->arena, (size_t)n * sizeof(int));
            memcpy(it->gids, gids, (size_t)n * sizeof(uint16_t));
            memcpy(it->dx, dxs, (size_t)n * sizeof(float));
            memcpy(it->toff, toffs, (size_t)n * sizeof(int));
            it->tend = L->textlen;
        }
    }
    if (len > 0) mmd_layout_append_cp(L, ' ');
}

void mermaid_emit(const MermaidDiagram *diag, Layout *L, int page, float x, float y)
{
    const MmdPrim *p;
    if (!diag || !L) return;

    for (p = (const MmdPrim *)diag->primHead; p; p = p->next) {
        switch (p->type) {
        case MMP_FILL: {
            Item *it = mmd_layout_push_item(L, IT_FILL, p->layer, page);
            it->x = x + p->x; it->y = y + p->y; it->w = p->w; it->h = p->h;
            it->radius = p->radius; it->color = p->color;
            break;
        }
        case MMP_STROKE: {
            Item *it = mmd_layout_push_item(L, IT_STROKE, p->layer, page);
            it->x = x + p->x; it->y = y + p->y; it->w = p->w; it->h = p->h;
            it->radius = p->radius; it->lw = p->lw; it->color = p->color;
            break;
        }
        case MMP_LINE: {
            Item *it = mmd_layout_push_item(L, IT_LINE, p->layer, page);
            it->x = x + p->x; it->y = y + p->y; it->w = p->w; it->h = p->h;
            it->lw = p->lw; it->color = p->color;
            break;
        }
        case MMP_DISC: {
            Item *it = mmd_layout_push_item(L, IT_DISC, p->layer, page);
            it->x = x + p->x; it->y = y + p->y; it->w = p->w; it->h = p->h;
            it->color = p->color;
            break;
        }
        case MMP_CIRCLE: {
            Item *it = mmd_layout_push_item(L, IT_CIRCLE, p->layer, page);
            it->x = x + p->x; it->y = y + p->y; it->w = p->w; it->h = p->h;
            it->lw = p->lw; it->color = p->color;
            break;
        }
        case MMP_POLY_FILL:
        case MMP_POLY_STROKE: {
            if (p->pts && p->npts >= 3) {
                Item *it = mmd_layout_push_item(L, IT_POLY, p->layer, page);
                float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
                int k;
                it->pts = (float *)arena_alloc(&L->arena, (size_t)p->npts * 2u * sizeof(float));
                it->npts = p->npts;
                for (k = 0; k < p->npts; k++) {
                    float px = x + p->pts[k * 2];
                    float py = y + p->pts[k * 2 + 1];
                    it->pts[k * 2] = px;
                    it->pts[k * 2 + 1] = py;
                    if (px < minX) minX = px;
                    if (py < minY) minY = py;
                    if (px > maxX) maxX = px;
                    if (py > maxY) maxY = py;
                }
                it->x = minX;
                it->y = minY;
                it->w = maxX - minX;
                it->h = maxY - minY;
                it->lw = p->lw;
                it->color = p->color;
                if (p->type == MMP_POLY_STROKE) it->flags |= IF_POLY_STROKE;
            }
            break;
        }
        case MMP_TEXT:
            mmd_emit_text(L, page, x + p->x, y + p->y, p->size, p->bold, p->italic, p->centered, p->maxW, p->color, p->text);
            break;
        }
    }
}

static void append_svg_font_name(Buf *b, const char *face)
{
    const char *p;
    char clean[128];
    int o = 0;
    if (!face || !face[0]) return;
    for (p = face; *p && o < 127; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c == '\'' || c == '"' || c == ';' || c == '\\' || c == '<' || c == '>' || c == '&') {
            continue;
        }
        clean[o++] = (char)c;
    }
    clean[o] = 0;
    if (o > 0) {
        buf_putc(b, '\'');
        buf_put(b, clean, (size_t)o);
        buf_puts(b, "', ");
    }
}

void mermaid_write_svg(const MermaidDiagram *diag, Buf *svg)
{
    int layer;
    const MmdPrim *p;
    const char *bodyFace = font_get_family_face(FAM_BODY);
    int tmpGid = 0;
    Font *eaFnt = font_resolve(FAM_BODY, 0, 0, 0xAC00, &tmpGid);
    const char *eaFace = (eaFnt && eaFnt->face[0]) ? eaFnt->face : "Malgun Gothic";
    Buf famBuf = {0};

    if (!diag || !svg || diag->width <= 0.0f || diag->height <= 0.0f) return;

    append_svg_font_name(&famBuf, bodyFace);
    if (eaFace && eaFace[0] && (!bodyFace || _stricmp(bodyFace, eaFace) != 0)) {
        append_svg_font_name(&famBuf, eaFace);
    }
    buf_puts(&famBuf, "'Malgun Gothic', 'Segoe UI', sans-serif");

    buf_printf(svg,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.2f\" height=\"%.2f\" viewBox=\"0 0 %.2f %.2f\">\n",
        diag->width, diag->height, diag->width, diag->height);

    for (layer = 0; layer < 2; layer++) {
        for (p = (const MmdPrim *)diag->primHead; p; p = p->next) {
            if (p->layer != layer) continue;
            switch (p->type) {
            case MMP_FILL:
                if (p->radius > 0.5f) {
                    buf_printf(svg, "  <rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" rx=\"%.2f\" ry=\"%.2f\" fill=\"#%06X\"/>\n",
                               p->x, p->y, p->w, p->h, p->radius, p->radius, p->color & 0xFFFFFFu);
                } else {
                    buf_printf(svg, "  <rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" fill=\"#%06X\"/>\n",
                               p->x, p->y, p->w, p->h, p->color & 0xFFFFFFu);
                }
                break;
            case MMP_STROKE: {
                float lw = p->lw > 0.5f ? p->lw : 1.0f;
                if (p->radius > 0.5f) {
                    buf_printf(svg, "  <rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" rx=\"%.2f\" ry=\"%.2f\" fill=\"none\" stroke=\"#%06X\" stroke-width=\"%.2f\" stroke-linejoin=\"round\"/>\n",
                               p->x, p->y, p->w, p->h, p->radius, p->radius, p->color & 0xFFFFFFu, lw);
                } else {
                    buf_printf(svg, "  <rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\" fill=\"none\" stroke=\"#%06X\" stroke-width=\"%.2f\" stroke-linejoin=\"round\"/>\n",
                               p->x, p->y, p->w, p->h, p->color & 0xFFFFFFu, lw);
                }
                break;
            }
            case MMP_LINE: {
                float lw = p->lw > 0.5f ? p->lw : 1.0f;
                buf_printf(svg, "  <line x1=\"%.2f\" y1=\"%.2f\" x2=\"%.2f\" y2=\"%.2f\" stroke=\"#%06X\" stroke-width=\"%.2f\" stroke-linecap=\"round\"/>\n",
                           p->x, p->y, p->x + p->w, p->y + p->h, p->color & 0xFFFFFFu, lw);
                break;
            }
            case MMP_DISC:
                buf_printf(svg, "  <ellipse cx=\"%.2f\" cy=\"%.2f\" rx=\"%.2f\" ry=\"%.2f\" fill=\"#%06X\"/>\n",
                           p->x + p->w * 0.5f, p->y + p->h * 0.5f, p->w * 0.5f, p->h * 0.5f, p->color & 0xFFFFFFu);
                break;
            case MMP_CIRCLE: {
                float lw = p->lw > 0.5f ? p->lw : 1.0f;
                buf_printf(svg, "  <ellipse cx=\"%.2f\" cy=\"%.2f\" rx=\"%.2f\" ry=\"%.2f\" fill=\"none\" stroke=\"#%06X\" stroke-width=\"%.2f\"/>\n",
                           p->x + p->w * 0.5f, p->y + p->h * 0.5f, p->w * 0.5f, p->h * 0.5f, p->color & 0xFFFFFFu, lw);
                break;
            }
            case MMP_POLY_FILL:
            case MMP_POLY_STROKE:
                if (p->pts && p->npts >= 3) {
                    int k;
                    buf_puts(svg, "  <polygon points=\"");
                    for (k = 0; k < p->npts; k++) {
                        if (k > 0) buf_putc(svg, ' ');
                        buf_printf(svg, "%.2f,%.2f", p->pts[k * 2], p->pts[k * 2 + 1]);
                    }
                    if (p->type == MMP_POLY_STROKE) {
                        float lw = p->lw > 0.5f ? p->lw : 1.0f;
                        buf_printf(svg, "\" fill=\"none\" stroke=\"#%06X\" stroke-width=\"%.2f\" stroke-linejoin=\"round\"/>\n",
                                   p->color & 0xFFFFFFu, lw);
                    } else {
                        buf_printf(svg, "\" fill=\"#%06X\"/>\n", p->color & 0xFFFFFFu);
                    }
                }
                break;
            case MMP_TEXT:
                if (p->text && p->text[0]) {
                    float sz = (p->size < 5.5f) ? 5.5f : p->size;
                    float actualW = mmd_measure_line_exact(p->text, (int)strlen(p->text), sz, p->bold, p->italic, NULL, NULL);
                    if (p->maxW > 0.0f && actualW > p->maxW) {
                        sz = sz * (p->maxW / actualW);
                    }
                    /* Slightly conservative SVG font-size so Word's DirectWrite SVG metrics stay strictly inside boxes */
                    sz *= 0.93f;
                    buf_printf(svg,
                        "  <text x=\"%.2f\" y=\"%.2f\"%s font-family=\"%s\" "
                        "font-size=\"%.2f\"%s%s fill=\"#%06X\">",
                        p->x, p->y,
                        p->centered ? " text-anchor=\"middle\"" : "",
                        famBuf.p ? famBuf.p : "sans-serif",
                        sz,
                        p->bold ? " font-weight=\"bold\"" : "",
                        p->italic ? " font-style=\"italic\"" : "",
                        p->color & 0xFFFFFFu);
                    buf_put_xml(svg, p->text, -1);
                    buf_puts(svg, "</text>\n");
                }
                break;
            }
        }
    }
    buf_puts(svg, "</svg>\n");
    buf_free(&famBuf);
}
