#include "led_layout.h"

#include <stdio.h>
#include <string.h>

static int bottom_center_idx(int bottomCount)
{
    return bottomCount / 2;
}

typedef struct build_ctx {
    wa_led_layout *out;
    const wa_config *cfg;
    float ml, mt, mr, mb;
    float scan_u, scan_v;
    int idx;
    int bottom_bl, bottom_br, top_tl, top_tr, left_lt, left_lb, right_rt, right_rb;
    int bottom_asym, top_asym, left_asym, right_asym;
} build_ctx;

static float u_mid(const build_ctx *c)
{
    return (c->ml + c->mr) * 0.5f;
}

static float v_mid(const build_ctx *c)
{
    return (c->mt + c->mb) * 0.5f;
}

static void resolve_half_counts(const wa_config *cfg, const char *center, int whole, int ha, int hb,
                                int *out_a, int *out_b, int *asym)
{
    if (strcmp(cfg->led_start_corner, center)) {
        *asym = 0;
        *out_a = whole;
        *out_b = 0;
        return;
    }
    if (ha >= 0 && hb >= 0) {
        *asym = 1;
        *out_a = ha;
        *out_b = hb;
        return;
    }
    *asym = 0;
    int center_i = whole / 2;
    *out_a = center_i + 1;
    *out_b = whole - center_i - 1;
}

static void add_norm_rect(build_ctx *c, float u0, float v0, float u1, float v1)
{
    if (c->idx >= WA_MAX_LEDS)
        return;
    int i = c->idx++;
    c->out->u0[i] = u0;
    c->out->v0[i] = v0;
    c->out->u1[i] = u1;
    c->out->v1[i] = v1;
}

static void bottom_seg(build_ctx *c, int segmentIdx, int bottomCount)
{
    if (bottomCount <= 0)
        return;
    float step = (c->mr - c->ml) / (float)bottomCount;
    float u0 = c->ml + (float)segmentIdx * step;
    float u1 = c->ml + (float)(segmentIdx + 1) * step;
    float v1 = c->mb;
    float v0 = v1 - c->scan_v;
    if (v0 < c->mt)
        v0 = c->mt;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void bottom_bl_half(build_ctx *c, int i_from_center, int bl)
{
    if (bl <= 0)
        return;
    float mid = u_mid(c);
    float step = (mid - c->ml) / (float)bl;
    float u1 = mid - (float)i_from_center * step;
    float u0 = u1 - step;
    float v1 = c->mb;
    float v0 = v1 - c->scan_v;
    if (v0 < c->mt)
        v0 = c->mt;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void bottom_br_half(build_ctx *c, int i_from_center, int br)
{
    if (br <= 0)
        return;
    float mid = u_mid(c);
    float step = (c->mr - mid) / (float)br;
    float u0 = mid + (float)i_from_center * step;
    float u1 = u0 + step;
    float v1 = c->mb;
    float v0 = v1 - c->scan_v;
    if (v0 < c->mt)
        v0 = c->mt;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void top_tl_half(build_ctx *c, int i_from_center, int tl)
{
    if (tl <= 0)
        return;
    float mid = u_mid(c);
    float step = (mid - c->ml) / (float)tl;
    float u1 = mid - (float)i_from_center * step;
    float u0 = u1 - step;
    float v0 = c->mt;
    float v1 = v0 + c->scan_v;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void top_tr_half(build_ctx *c, int i_from_center, int tr)
{
    if (tr <= 0)
        return;
    float mid = u_mid(c);
    float step = (c->mr - mid) / (float)tr;
    float u0 = mid + (float)i_from_center * step;
    float u1 = u0 + step;
    float v0 = c->mt;
    float v1 = v0 + c->scan_v;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void left_lt_half(build_ctx *c, int i_from_center, int lt)
{
    if (lt <= 0)
        return;
    float mid = v_mid(c);
    float step = (mid - c->mt) / (float)lt;
    float v1 = mid - (float)i_from_center * step;
    float v0 = v1 - step;
    float u0 = c->ml;
    float u1 = u0 + c->scan_u;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void left_lb_half(build_ctx *c, int i_from_center, int lb)
{
    if (lb <= 0)
        return;
    float mid = v_mid(c);
    float step = (c->mb - mid) / (float)lb;
    float v0 = mid + (float)i_from_center * step;
    float v1 = v0 + step;
    float u0 = c->ml;
    float u1 = u0 + c->scan_u;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void right_rb_half(build_ctx *c, int i_from_center, int rb)
{
    if (rb <= 0)
        return;
    float mid = v_mid(c);
    float step = (c->mb - mid) / (float)rb;
    float v0 = mid + (float)i_from_center * step;
    float v1 = v0 + step;
    float u1 = c->mr;
    float u0 = u1 - c->scan_u;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void right_rt_half(build_ctx *c, int i_from_center, int rt)
{
    if (rt <= 0)
        return;
    float mid = v_mid(c);
    float step = (mid - c->mt) / (float)rt;
    float v1 = mid - (float)i_from_center * step;
    float v0 = v1 - step;
    float u1 = c->mr;
    float u0 = u1 - c->scan_u;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void top_lr(build_ctx *c, int i, int topCount)
{
    if (topCount <= 0)
        return;
    float step = (c->mr - c->ml) / (float)topCount;
    float u0 = c->ml + (float)i * step;
    float u1 = u0 + step;
    float v0 = c->mt;
    float v1 = v0 + c->scan_v;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void top_rl(build_ctx *c, int i, int topCount)
{
    top_lr(c, topCount - 1 - i, topCount);
}

static void right_tb(build_ctx *c, int i, int rightCount)
{
    if (rightCount <= 0)
        return;
    float step = (c->mb - c->mt) / (float)rightCount;
    float v0 = c->mt + (float)i * step;
    float v1 = v0 + step;
    float u1 = c->mr;
    float u0 = u1 - c->scan_u;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void right_bt(build_ctx *c, int i, int rightCount)
{
    right_tb(c, rightCount - 1 - i, rightCount);
}

static void left_tb(build_ctx *c, int i, int leftCount)
{
    if (leftCount <= 0)
        return;
    float step = (c->mb - c->mt) / (float)leftCount;
    float v0 = c->mt + (float)i * step;
    float v1 = v0 + step;
    float u0 = c->ml;
    float u1 = u0 + c->scan_u;
    add_norm_rect(c, u0, v0, u1, v1);
}

static void left_bt(build_ctx *c, int i, int leftCount)
{
    left_tb(c, leftCount - 1 - i, leftCount);
}

static void walk_edge(build_ctx *c, const char *edge)
{
    const wa_config *cfg = c->cfg;
    int top = cfg->led_count_top;
    int right = cfg->led_count_right;
    int bottom = cfg->led_count_bottom;
    int left = cfg->led_count_left;
    int center = bottom_center_idx(bottom);

    if (!strcmp(edge, "top_lr")) {
        for (int i = 0; i < top; i++)
            top_lr(c, i, top);
    } else if (!strcmp(edge, "top_rl")) {
        for (int i = 0; i < top; i++)
            top_rl(c, i, top);
    } else if (!strcmp(edge, "right_tb")) {
        for (int i = 0; i < right; i++)
            right_tb(c, i, right);
    } else if (!strcmp(edge, "right_bt")) {
        for (int i = 0; i < right; i++)
            right_bt(c, i, right);
    } else if (!strcmp(edge, "bottom_lr")) {
        for (int i = 0; i < bottom; i++)
            bottom_seg(c, i, bottom);
    } else if (!strcmp(edge, "bottom_rl")) {
        for (int i = 0; i < bottom; i++)
            bottom_seg(c, bottom - 1 - i, bottom);
    } else if (!strcmp(edge, "bottom_center_to_left")) {
        if (c->bottom_asym) {
            for (int i = 0; i < c->bottom_bl; i++)
                bottom_bl_half(c, i, c->bottom_bl);
        } else {
            for (int pos = 0; pos <= center; pos++)
                bottom_seg(c, center - pos, bottom);
        }
    } else if (!strcmp(edge, "bottom_right_to_center")) {
        if (c->bottom_asym) {
            for (int i = 0; i < c->bottom_br; i++)
                bottom_br_half(c, c->bottom_br - 1 - i, c->bottom_br);
        } else {
            for (int seg = bottom - 1; seg >= center + 1; seg--)
                bottom_seg(c, seg, bottom);
        }
    } else if (!strcmp(edge, "bottom_center_to_right")) {
        if (c->bottom_asym) {
            for (int i = 0; i < c->bottom_br; i++)
                bottom_br_half(c, i, c->bottom_br);
        } else {
            for (int seg = center; seg < bottom; seg++)
                bottom_seg(c, seg, bottom);
        }
    } else if (!strcmp(edge, "bottom_left_to_center")) {
        if (c->bottom_asym) {
            for (int i = 0; i < c->bottom_bl; i++)
                bottom_bl_half(c, c->bottom_bl - 1 - i, c->bottom_bl);
        } else {
            for (int seg = 0; seg < center; seg++)
                bottom_seg(c, seg, bottom);
        }
    } else if (!strcmp(edge, "top_center_to_left")) {
        if (c->top_asym) {
            for (int i = 0; i < c->top_tl; i++)
                top_tl_half(c, i, c->top_tl);
        } else {
            int tc = bottom_center_idx(top);
            for (int pos = 0; pos <= tc; pos++)
                top_rl(c, tc - pos, top);
        }
    } else if (!strcmp(edge, "top_right_to_center")) {
        if (c->top_asym) {
            for (int i = 0; i < c->top_tr; i++)
                top_tr_half(c, c->top_tr - 1 - i, c->top_tr);
        } else {
            int tc = bottom_center_idx(top);
            for (int i = top - 1; i > tc; i--)
                top_lr(c, i, top);
        }
    } else if (!strcmp(edge, "top_center_to_right")) {
        if (c->top_asym) {
            for (int i = 0; i < c->top_tr; i++)
                top_tr_half(c, i, c->top_tr);
        } else {
            int tc = bottom_center_idx(top);
            for (int i = tc; i < top; i++)
                top_lr(c, i, top);
        }
    } else if (!strcmp(edge, "top_left_to_center")) {
        if (c->top_asym) {
            for (int i = 0; i < c->top_tl; i++)
                top_tl_half(c, c->top_tl - 1 - i, c->top_tl);
        } else {
            int tc = bottom_center_idx(top);
            for (int i = 0; i < tc; i++)
                top_lr(c, i, top);
        }
    } else if (!strcmp(edge, "left_center_to_top")) {
        if (c->left_asym) {
            for (int i = 0; i < c->left_lt; i++)
                left_lt_half(c, i, c->left_lt);
        } else {
            int lc = bottom_center_idx(left);
            for (int pos = 0; pos <= lc; pos++)
                left_bt(c, lc - pos, left);
        }
    } else if (!strcmp(edge, "left_corner_to_center")) {
        if (c->left_asym) {
            for (int i = 0; i < c->left_lb; i++)
                left_lb_half(c, c->left_lb - 1 - i, c->left_lb);
        } else {
            int lc = bottom_center_idx(left);
            for (int i = left - 1; i > lc; i--)
                left_tb(c, i, left);
        }
    } else if (!strcmp(edge, "left_center_to_bottom")) {
        if (c->left_asym) {
            for (int i = 0; i < c->left_lb; i++)
                left_lb_half(c, i, c->left_lb);
        } else {
            int lc = bottom_center_idx(left);
            for (int i = lc; i < left; i++)
                left_tb(c, i, left);
        }
    } else if (!strcmp(edge, "left_top_to_center")) {
        if (c->left_asym) {
            for (int i = 0; i < c->left_lt; i++)
                left_lt_half(c, c->left_lt - 1 - i, c->left_lt);
        } else {
            int lc = bottom_center_idx(left);
            for (int i = 0; i < lc; i++)
                left_bt(c, i, left);
        }
    } else if (!strcmp(edge, "right_center_to_bottom")) {
        if (c->right_asym) {
            for (int i = 0; i < c->right_rb; i++)
                right_rb_half(c, i, c->right_rb);
        } else {
            int rc = bottom_center_idx(right);
            for (int i = rc; i < right; i++)
                right_tb(c, i, right);
        }
    } else if (!strcmp(edge, "right_top_to_center")) {
        if (c->right_asym) {
            for (int i = 0; i < c->right_rt; i++)
                right_rt_half(c, c->right_rt - 1 - i, c->right_rt);
        } else {
            int rc = bottom_center_idx(right);
            for (int i = 0; i < rc; i++)
                right_bt(c, i, right);
        }
    } else if (!strcmp(edge, "right_center_to_top")) {
        if (c->right_asym) {
            for (int i = 0; i < c->right_rt; i++)
                right_rt_half(c, i, c->right_rt);
        } else {
            int rc = bottom_center_idx(right);
            for (int pos = 0; pos <= rc; pos++)
                right_bt(c, rc - pos, right);
        }
    } else if (!strcmp(edge, "right_corner_to_center")) {
        if (c->right_asym) {
            for (int i = 0; i < c->right_rb; i++)
                right_rb_half(c, c->right_rb - 1 - i, c->right_rb);
        } else {
            int rc = bottom_center_idx(right);
            for (int i = right - 1; i > rc; i--)
                right_tb(c, i, right);
        }
    } else if (!strcmp(edge, "left_bt")) {
        for (int i = 0; i < left; i++)
            left_bt(c, i, left);
    } else if (!strcmp(edge, "left_tb")) {
        for (int i = 0; i < left; i++)
            left_tb(c, i, left);
    }
}

/* Edge order ported from Universal Ambient Light LedDataExtractor.getEdgeOrder */
static void edge_order(const char *startCorner, const char *direction, const char **edges, int *count)
{
    int cw = !strcmp(direction, "clockwise") || !strcmp(direction, "cw");
    int ccw = !strcmp(direction, "counterclockwise") || !strcmp(direction, "ccw");
    if (!cw && !ccw)
        cw = 1;

    *count = 0;
#define PUSH(e) edges[(*count)++] = (e)

    if (!strcmp(startCorner, "top_left")) {
        if (cw) {
            PUSH("top_lr");
            PUSH("right_tb");
            PUSH("bottom_rl");
            PUSH("left_bt");
        } else {
            PUSH("left_tb");
            PUSH("bottom_lr");
            PUSH("right_bt");
            PUSH("top_rl");
        }
    } else if (!strcmp(startCorner, "top_right")) {
        if (cw) {
            PUSH("right_tb");
            PUSH("bottom_rl");
            PUSH("left_bt");
            PUSH("top_lr");
        } else {
            PUSH("top_rl");
            PUSH("left_tb");
            PUSH("bottom_lr");
            PUSH("right_bt");
        }
    } else if (!strcmp(startCorner, "bottom_right")) {
        if (cw) {
            PUSH("bottom_rl");
            PUSH("left_bt");
            PUSH("top_lr");
            PUSH("right_tb");
        } else {
            PUSH("right_bt");
            PUSH("top_rl");
            PUSH("left_tb");
            PUSH("bottom_lr");
        }
    } else if (!strcmp(startCorner, "bottom_left")) {
        if (cw) {
            PUSH("left_bt");
            PUSH("top_lr");
            PUSH("right_tb");
            PUSH("bottom_rl");
        } else {
            PUSH("bottom_lr");
            PUSH("right_bt");
            PUSH("top_rl");
            PUSH("left_tb");
        }
    } else if (!strcmp(startCorner, "bottom_center")) {
        if (cw) {
            PUSH("bottom_center_to_left");
            PUSH("left_bt");
            PUSH("top_lr");
            PUSH("right_tb");
            PUSH("bottom_right_to_center");
        } else {
            PUSH("bottom_center_to_right");
            PUSH("right_bt");
            PUSH("top_rl");
            PUSH("left_bt");
            PUSH("bottom_left_to_center");
        }
    } else if (!strcmp(startCorner, "top_center")) {
        if (cw) {
            PUSH("top_center_to_left");
            PUSH("left_bt");
            PUSH("bottom_rl");
            PUSH("right_tb");
            PUSH("top_right_to_center");
        } else {
            PUSH("top_center_to_right");
            PUSH("right_bt");
            PUSH("bottom_lr");
            PUSH("left_tb");
            PUSH("top_left_to_center");
        }
    } else if (!strcmp(startCorner, "left_center")) {
        if (cw) {
            PUSH("left_center_to_top");
            PUSH("top_lr");
            PUSH("right_tb");
            PUSH("bottom_rl");
            PUSH("left_corner_to_center");
        } else {
            PUSH("left_center_to_bottom");
            PUSH("bottom_lr");
            PUSH("right_bt");
            PUSH("top_rl");
            PUSH("left_top_to_center");
        }
    } else if (!strcmp(startCorner, "right_center")) {
        if (cw) {
            PUSH("right_center_to_bottom");
            PUSH("bottom_rl");
            PUSH("left_bt");
            PUSH("top_lr");
            PUSH("right_top_to_center");
        } else {
            PUSH("right_center_to_top");
            PUSH("top_rl");
            PUSH("left_tb");
            PUSH("bottom_lr");
            PUSH("right_corner_to_center");
        }
    } else {
        /* default: top_left clockwise */
        PUSH("top_lr");
        PUSH("right_tb");
        PUSH("bottom_rl");
        PUSH("left_bt");
    }
#undef PUSH
}

int led_layout_build(const wa_config *cfg, wa_led_layout *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    int expect = config_total_leds(cfg);
    if (expect <= 0 || expect > WA_MAX_LEDS) {
        snprintf(err, errlen, "invalid LED total");
        return -1;
    }

    float margin = 0.02f;
    build_ctx ctx = {
        .out = out,
        .cfg = cfg,
        .ml = margin,
        .mt = margin,
        .mr = 1.0f - margin,
        .mb = 1.0f - margin,
        .scan_u = (float)cfg->scan_depth / (float)config_capture_width(cfg),
        .scan_v = (float)cfg->scan_depth / (float)cfg->capture_height,
        .idx = 0,
    };
    if (ctx.scan_u < 0.001f)
        ctx.scan_u = 0.001f;
    if (ctx.scan_v < 0.001f)
        ctx.scan_v = 0.001f;

    resolve_half_counts(cfg, "bottom_center", cfg->led_count_bottom, cfg->led_count_bottom_left,
                        cfg->led_count_bottom_right, &ctx.bottom_bl, &ctx.bottom_br, &ctx.bottom_asym);
    resolve_half_counts(cfg, "top_center", cfg->led_count_top, cfg->led_count_top_left,
                        cfg->led_count_top_right, &ctx.top_tl, &ctx.top_tr, &ctx.top_asym);
    resolve_half_counts(cfg, "left_center", cfg->led_count_left, cfg->led_count_left_top,
                        cfg->led_count_left_bottom, &ctx.left_lt, &ctx.left_lb, &ctx.left_asym);
    resolve_half_counts(cfg, "right_center", cfg->led_count_right, cfg->led_count_right_top,
                        cfg->led_count_right_bottom, &ctx.right_rt, &ctx.right_rb, &ctx.right_asym);

    const char *edges[16];
    int edge_count = 0;
    edge_order(cfg->led_start_corner, cfg->led_direction, edges, &edge_count);

    for (int e = 0; e < edge_count; e++)
        walk_edge(&ctx, edges[e]);

    if (ctx.idx != expect) {
        snprintf(err, errlen,
                 "layout built %d LEDs, expected %d (check per-side counts and start corner)",
                 ctx.idx, expect);
        return -1;
    }

    if (cfg->led_offset != 0) {
        int n = ctx.idx;
        int off = cfg->led_offset % n;
        if (off < 0)
            off += n;
        float tu0[WA_MAX_LEDS], tv0[WA_MAX_LEDS], tu1[WA_MAX_LEDS], tv1[WA_MAX_LEDS];
        for (int i = 0; i < n; i++) {
            int j = (i + off) % n;
            tu0[i] = out->u0[j];
            tv0[i] = out->v0[j];
            tu1[i] = out->u1[j];
            tv1[i] = out->v1[j];
        }
        memcpy(out->u0, tu0, sizeof(tu0));
        memcpy(out->v0, tv0, sizeof(tv0));
        memcpy(out->u1, tu1, sizeof(tu1));
        memcpy(out->v1, tv1, sizeof(tv1));
    }

    out->count = ctx.idx;
    return 0;
}