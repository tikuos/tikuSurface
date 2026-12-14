/*
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 * calculator.c - Basic and Scientific Calculator application for TikuSurface.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "calculator.h"
#include "tiku_font.h"
#include "tiku_gfx.h"
#include "tiku_ui.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CALC_BASIC_W     324
#define CALC_BASIC_H     416
#define CALC_SCI_W       560
#define CALC_SCI_H       440

#define CALC_PAD         10
#define CALC_BAR_H       28
#define CALC_DISP_H      68
#define CALC_GAP         6
#define CALC_PAD_SPLIT   10

#define CALC_ROWS        5
#define CALC_BASIC_COLS  4
#define CALC_SCI_COLS    8

#define CALC_STACK_MAX   32
#define CALC_ENTRY_MAX   32
#define CALC_EXPR_MAX    96

#define CALC_PI          3.14159265358979323846
#define CALC_E           2.71828182845904523536

enum {
    CMD_MODE_BASIC = 1,
    CMD_MODE_SCI,
    CMD_TOGGLE_ANGLE,
    CMD_COPY,
    CMD_PASTE,
    CMD_CLEAR_ALL,
    CMD_CLOSE
};

typedef enum {
    OP_NONE = 0,
    OP_LPAREN,
    OP_ADD,
    OP_SUB,
    OP_MUL,
    OP_DIV,
    OP_MOD,
    OP_POW,
    OP_YROOT
} calc_op_t;

typedef enum {
    KEY_NONE = 0,
    KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
    KEY_DOT,
    KEY_SIGN,
    KEY_BACK,
    KEY_CLEAR,
    KEY_PERCENT,
    KEY_ADD,
    KEY_SUB,
    KEY_MUL,
    KEY_DIV,
    KEY_EQ,
    KEY_2ND,
    KEY_LPAREN,
    KEY_RPAREN,
    KEY_ANGLE,
    KEY_SIN,
    KEY_COS,
    KEY_TAN,
    KEY_ASIN,
    KEY_ACOS,
    KEY_ATAN,
    KEY_POW,
    KEY_YROOT,
    KEY_LN,
    KEY_EXP,
    KEY_LOG10,
    KEY_POW10,
    KEY_SQRT,
    KEY_CBRT,
    KEY_SQR,
    KEY_CUBE,
    KEY_INV,
    KEY_ABS,
    KEY_FACT,
    KEY_MOD,
    KEY_PI,
    KEY_TWO_PI,
    KEY_E,
    KEY_EE,
    KEY_MC,
    KEY_MR,
    KEY_MPLUS,
    KEY_MMINUS
} calc_key_t;

typedef struct {
    calc_key_t primary;
    calc_key_t shifted;
    const char *label;
    const char *shift_label;
} calc_slot_t;

typedef struct {
    const tiku_app_services_t *services;
    uint32_t                   id;
    int                        w;
    int                        h;
    tiku_surface_t            *frame;

    int                        scientific;
    int                        second_fn;
    int                        deg_mode;

    double                     vals[CALC_STACK_MAX];
    int                        val_top;
    calc_op_t                  ops[CALC_STACK_MAX];
    int                        op_top;

    char                       entry[CALC_ENTRY_MAX];
    char                       expr[CALC_EXPR_MAX];
    char                       entry_tag[32];  /* symbolic label e.g. "sin(30)" */
    int                        fresh;
    int                        has_entry;
    int                        just_eval;
    int                        error;

    calc_op_t                  repeat_op;
    double                     repeat_rhs;

    double                     memory;
    int                        has_memory;

    int                        press_row;
    int                        press_col;
    int                        press_top;      /* 1 basic, 2 sci, 3 copy */
} calc_state_t;

/* 4-column scientific pad (columns 0..3 when scientific mode is enabled). */
static const calc_slot_t sci_slots[CALC_ROWS][4] = {
    {
        { KEY_2ND,   KEY_2ND,    "2nd",   "2nd"   },
        { KEY_LPAREN, KEY_LPAREN, "(",    "("     },
        { KEY_RPAREN, KEY_RPAREN, ")",    ")"     },
        { KEY_ANGLE, KEY_ANGLE,  "DEG",   "DEG"   }
    },
    {
        { KEY_SIN,   KEY_ASIN,   "sin",   "asin"  },
        { KEY_COS,   KEY_ACOS,   "cos",   "acos"  },
        { KEY_TAN,   KEY_ATAN,   "tan",   "atan"  },
        { KEY_POW,   KEY_YROOT,  "x^y",   "y\xE2\x88\x9Ax" }
    },
    {
        { KEY_LN,    KEY_EXP,    "ln",    "e^x"   },
        { KEY_LOG10, KEY_POW10,  "log",   "10^x"  },
        { KEY_SQRT,  KEY_CBRT,   "\xE2\x88\x9Ax", "\xE2\x88\x9Bx" },
        { KEY_SQR,   KEY_CUBE,   "x\xC2\xB2", "x\xC2\xB3" }
    },
    {
        { KEY_INV,   KEY_ABS,    "1/x",   "|x|"   },
        { KEY_FACT,  KEY_MOD,    "n!",    "mod"   },
        { KEY_PI,    KEY_TWO_PI, "\xCF\x80", "2\xCF\x80" },
        { KEY_E,     KEY_EE,     "e",     "EE"    }
    },
    {
        { KEY_MC,    KEY_MC,     "MC",    "MC"    },
        { KEY_MR,    KEY_MR,     "MR",    "MR"    },
        { KEY_MPLUS, KEY_MPLUS,  "M+",    "M+"    },
        { KEY_MMINUS, KEY_MMINUS, "M-",   "M-"    }
    }
};

/* 4-column basic pad (columns 0..3 in Basic mode, columns 4..7 in Scientific). */
static const calc_slot_t basic_slots[CALC_ROWS][4] = {
    {
        { KEY_CLEAR,   KEY_CLEAR,   "AC",          "AC"          },
        { KEY_BACK,    KEY_BACK,    "\xE2\x8C\xAB", "\xE2\x8C\xAB" },
        { KEY_PERCENT, KEY_PERCENT, "%",           "%"           },
        { KEY_DIV,     KEY_DIV,     "\xC3\xB7",    "\xC3\xB7"    }
    },
    {
        { KEY_7, KEY_7, "7", "7" },
        { KEY_8, KEY_8, "8", "8" },
        { KEY_9, KEY_9, "9", "9" },
        { KEY_MUL, KEY_MUL, "\xC3\x97", "\xC3\x97" }
    },
    {
        { KEY_4, KEY_4, "4", "4" },
        { KEY_5, KEY_5, "5", "5" },
        { KEY_6, KEY_6, "6", "6" },
        { KEY_SUB, KEY_SUB, "\xE2\x88\x92", "\xE2\x88\x92" }
    },
    {
        { KEY_1, KEY_1, "1", "1" },
        { KEY_2, KEY_2, "2", "2" },
        { KEY_3, KEY_3, "3", "3" },
        { KEY_ADD, KEY_ADD, "+", "+" }
    },
    {
        { KEY_SIGN, KEY_SIGN, "\xC2\xB1", "\xC2\xB1" },
        { KEY_0,    KEY_0,    "0",        "0"        },
        { KEY_DOT,  KEY_DOT,  ".",        "."        },
        { KEY_EQ,   KEY_EQ,   "=",        "="        }
    }
};

/*---------------------------------------------------------------------------*/
/* HELPERS                                                                   */
/*---------------------------------------------------------------------------*/

/** @brief Blend @p fg over @p bg by alpha @p a in 0..255. */
static tiku_rgb_t mix_rgb(tiku_rgb_t bg, tiku_rgb_t fg, unsigned a)
{
    unsigned r = ((((bg >> 16) & 0xffu) * (255u - a)) +
                  (((fg >> 16) & 0xffu) * a)) / 255u;
    unsigned g = ((((bg >> 8) & 0xffu) * (255u - a)) +
                  (((fg >> 8) & 0xffu) * a)) / 255u;
    unsigned b = (((bg & 0xffu) * (255u - a)) +
                  ((fg & 0xffu) * a)) / 255u;

    return (r << 16) | (g << 8) | b;
}

/** @brief Intersect two rectangles, returning empty when disjoint. */
static tiku_rect_t clip_intersect(tiku_rect_t a, tiku_rect_t b)
{
    int x0 = a.x > b.x ? a.x : b.x;
    int y0 = a.y > b.y ? a.y : b.y;
    int x1 = (a.x + a.w < b.x + b.w) ? a.x + a.w : b.x + b.w;
    int y1 = (a.y + a.h < b.y + b.h) ? a.y + a.h : b.y + b.h;

    return (tiku_rect_t){ x0, y0, x1 > x0 ? x1 - x0 : 0,
                          y1 > y0 ? y1 - y0 : 0 };
}

/** @brief Whether (@p x, @p y) falls inside @p r expanded by @p slop pixels. */
static int pt_in_slop(tiku_rect_t r, int x, int y, int slop)
{
    return r.w > 0 && r.h > 0 &&
           x >= r.x - slop && x < r.x + r.w + slop &&
           y >= r.y - slop && y < r.y + r.h + slop;
}

/** @brief Compact UI font for expression line and status badges. */
static const tiku_font_t *small_font(void)
{
    int px = tiku_font_size() - 2;
    const tiku_font_t *f = tiku_font_at(px < 10 ? 10 : px);

    return f ? f : tiku_font_plain();
}

static void calc_paint(void *app, uint32_t id, tiku_surface_t *s);

/** @brief Schedule a repaint of the calculator window. */
static void request_redraw(calc_state_t *st)
{
    if (!st->services || !st->id) return;
    if (st->services->redraw) {
        st->services->redraw(st->services->ctx, st->id);
        return;
    }
    if (!st->services->frame || st->w <= 0 || st->h <= 0) return;
    if (!st->frame || st->frame->w != st->w || st->frame->h != st->h) {
        tiku_surface_free(st->frame);
        st->frame = tiku_surface_new(st->w, st->h, 0);
        if (!st->frame) return;
    }
    calc_paint(st, st->id, st->frame);
    (void)st->services->frame(st->services->ctx, st->id,
                              st->frame->px, st->frame->w, st->frame->h);
}

/** @brief Append @p text to the expression preview line, truncating safely. */
static void expr_append(calc_state_t *st, const char *text)
{
    size_t len = strlen(st->expr);
    size_t add = strlen(text);

    if (len + add >= sizeof st->expr) {
        /* Keep the most recent tail when expression grows long. */
        size_t keep = sizeof st->expr - 1u - add;
        if (keep > 4u) {
            size_t drop = len - (keep - 3u);
            st->expr[0] = '.';
            st->expr[1] = '.';
            st->expr[2] = '.';
            memmove(st->expr + 3, st->expr + drop, len - drop + 1u);
            len = strlen(st->expr);
        } else {
            st->expr[0] = '\0';
            len = 0u;
        }
    }
    if (len + add < sizeof st->expr) {
        memcpy(st->expr + len, text, add + 1u);
    }
}

/** @brief Return display symbol for binary operator @p op. */
static const char *op_symbol(calc_op_t op)
{
    switch (op) {
    case OP_ADD:   return " + ";
    case OP_SUB:   return " \xE2\x88\x92 ";
    case OP_MUL:   return " \xC3\x97 ";
    case OP_DIV:   return " \xC3\xB7 ";
    case OP_MOD:   return " mod ";
    case OP_POW:   return " ^ ";
    case OP_YROOT: return " y\xE2\x88\x9A ";
    default:       return "";
    }
}

/** @brief Precedence level of binary operator @p op. */
static int op_prec(calc_op_t op)
{
    switch (op) {
    case OP_ADD:
    case OP_SUB:   return 1;
    case OP_MUL:
    case OP_DIV:
    case OP_MOD:   return 2;
    case OP_POW:
    case OP_YROOT: return 3;
    default:       return 0;
    }
}

/** @brief Whether @p op is right-associative (power / y-th root). */
static int op_right_assoc(calc_op_t op)
{
    return op == OP_POW || op == OP_YROOT;
}

/** @brief Count open parentheses currently on the operator stack. */
static int open_paren_count(const calc_state_t *st)
{
    int n = 0;

    for (int i = 0; i < st->op_top; i++) {
        if (st->ops[i] == OP_LPAREN) n++;
    }
    return n;
}

/** @brief Put calculator into Error state. */
static void set_error(calc_state_t *st)
{
    st->error = 1;
    st->fresh = 1;
    st->has_entry = 0;
    st->val_top = 0;
    st->op_top = 0;
    st->repeat_op = OP_NONE;
    st->entry_tag[0] = '\0';
    snprintf(st->entry, sizeof st->entry, "Error");
}

/** @brief Format finite @p v cleanly into @p out, or enter Error state. */
static int format_number(calc_state_t *st, double v, char *out, size_t max)
{
    if (!isfinite(v)) {
        set_error(st);
        return 0;
    }
    if (v == 0.0) v = 0.0; /* eliminate -0 */
    snprintf(out, max, "%.12g", v);
    if (strcmp(out, "-0") == 0) {
        snprintf(out, max, "0");
    }
    return 1;
}

/** @brief Parse the current display entry as a double. */
static double parse_entry(const calc_state_t *st)
{
    char *end = NULL;
    double v;

    if (st->error || st->entry[0] == '\0') return 0.0;
    v = strtod(st->entry, &end);
    if (end == st->entry || !isfinite(v)) return 0.0;
    return v;
}

/** @brief Reset active calculation while preserving mode, angle and memory. */
static void calc_clear_all(calc_state_t *st)
{
    st->val_top = 0;
    st->op_top = 0;
    snprintf(st->entry, sizeof st->entry, "0");
    st->expr[0] = '\0';
    st->entry_tag[0] = '\0';
    st->fresh = 1;
    st->has_entry = 1;
    st->just_eval = 0;
    st->error = 0;
    st->repeat_op = OP_NONE;
    st->repeat_rhs = 0.0;
}

/** @brief Whether Clear button currently acts as Clear Entry ('C') vs 'AC'. */
static int is_clear_entry_mode(const calc_state_t *st)
{
    return !st->error && !st->fresh && strcmp(st->entry, "0") != 0;
}

/** @brief Apply binary operator @p op to (@p a, @p b), setting @p ok = 0 on domain error. */
static double apply_binary(calc_op_t op, double a, double b, int *ok)
{
    double r = 0.0;

    *ok = 1;
    switch (op) {
    case OP_ADD:
        r = a + b;
        break;
    case OP_SUB:
        r = a - b;
        break;
    case OP_MUL:
        r = a * b;
        break;
    case OP_DIV:
        if (b == 0.0) { *ok = 0; return 0.0; }
        r = a / b;
        break;
    case OP_MOD:
        if (b == 0.0) { *ok = 0; return 0.0; }
        r = fmod(a, b);
        break;
    case OP_POW:
        if (a < 0.0 && floor(b) != b) { *ok = 0; return 0.0; }
        if (a == 0.0 && b < 0.0) { *ok = 0; return 0.0; }
        r = pow(a, b);
        break;
    case OP_YROOT:
        if (b == 0.0) { *ok = 0; return 0.0; }
        if (a < 0.0) {
            if (floor(b) == b && fmod(fabs(b), 2.0) == 1.0) {
                r = -pow(-a, 1.0 / b);
            } else {
                *ok = 0;
                return 0.0;
            }
        } else {
            r = pow(a, 1.0 / b);
        }
        break;
    default:
        r = b;
        break;
    }
    if (!isfinite(r)) {
        *ok = 0;
        return 0.0;
    }
    return r;
}

/** @brief Pop and evaluate the top operator on the stack. */
static int reduce_top(calc_state_t *st)
{
    calc_op_t op;
    double a, b, r;
    int ok = 1;

    if (st->op_top <= 0 || st->val_top < 2) return 0;
    op = st->ops[--st->op_top];
    b = st->vals[--st->val_top];
    a = st->vals[--st->val_top];
    r = apply_binary(op, a, b, &ok);
    if (!ok) {
        set_error(st);
        return 0;
    }
    st->vals[st->val_top++] = r;
    return 1;
}

/** @brief Push @p v onto the value stack, setting error on stack overflow. */
static int push_val(calc_state_t *st, double v)
{
    if (st->val_top >= CALC_STACK_MAX) {
        set_error(st);
        return 0;
    }
    st->vals[st->val_top++] = v;
    return 1;
}

/** @brief Push @p op onto the operator stack, setting error on overflow. */
static int push_op(calc_state_t *st, calc_op_t op)
{
    if (st->op_top >= CALC_STACK_MAX) {
        set_error(st);
        return 0;
    }
    st->ops[st->op_top++] = op;
    return 1;
}

/*---------------------------------------------------------------------------*/
/* CALCULATOR INPUT ACTIONS                                                  */
/*---------------------------------------------------------------------------*/

/** @brief Append a digit character @p d ('0'..'9') to the current entry. */
static void input_digit(calc_state_t *st, char d)
{
    size_t len;

    if (st->error) calc_clear_all(st);
    if (st->just_eval) {
        st->expr[0] = '\0';
        st->just_eval = 0;
        st->repeat_op = OP_NONE;
    }
    st->entry_tag[0] = '\0';
    if (st->fresh) {
        st->entry[0] = d;
        st->entry[1] = '\0';
        st->fresh = 0;
        st->has_entry = 1;
        return;
    }
    if (strcmp(st->entry, "0") == 0) {
        st->entry[0] = d;
        st->entry[1] = '\0';
        return;
    }
    if (strcmp(st->entry, "-0") == 0) {
        st->entry[1] = d;
        st->entry[2] = '\0';
        return;
    }
    len = strlen(st->entry);
    /* Limit exponent to 3 digits and total length to 18 characters. */
    {
        const char *ep = strchr(st->entry, 'e');
        if (ep != NULL) {
            const char *digs = ep + 1;
            if (*digs == '-' || *digs == '+') digs++;
            if (strlen(digs) >= 3u) return;
        }
    }
    if (len < 18u && len + 1u < sizeof st->entry) {
        st->entry[len] = d;
        st->entry[len + 1u] = '\0';
    }
}

/** @brief Append a decimal point to the current entry. */
static void input_dot(calc_state_t *st)
{
    size_t len;

    if (st->error) calc_clear_all(st);
    if (st->just_eval) {
        st->expr[0] = '\0';
        st->just_eval = 0;
        st->repeat_op = OP_NONE;
    }
    st->entry_tag[0] = '\0';
    if (st->fresh) {
        snprintf(st->entry, sizeof st->entry, "0.");
        st->fresh = 0;
        st->has_entry = 1;
        return;
    }
    if (strchr(st->entry, '.') != NULL || strchr(st->entry, 'e') != NULL) return;
    len = strlen(st->entry);
    if (len < 18u && len + 1u < sizeof st->entry) {
        st->entry[len] = '.';
        st->entry[len + 1u] = '\0';
    }
}

/** @brief Start scientific exponent entry ('e'). */
static void input_ee(calc_state_t *st)
{
    size_t len;

    if (st->error) calc_clear_all(st);
    if (st->just_eval) {
        st->expr[0] = '\0';
        st->just_eval = 0;
        st->repeat_op = OP_NONE;
    }
    st->entry_tag[0] = '\0';
    if (st->fresh) {
        if (strcmp(st->entry, "0") == 0) {
            snprintf(st->entry, sizeof st->entry, "1e");
        } else if (strchr(st->entry, 'e') == NULL) {
            len = strlen(st->entry);
            if (len + 2u < sizeof st->entry) {
                st->entry[len] = 'e';
                st->entry[len + 1u] = '\0';
            }
        }
        st->fresh = 0;
        st->has_entry = 1;
        return;
    }
    if (strchr(st->entry, 'e') != NULL) return;
    len = strlen(st->entry);
    if (len < 16u && len + 1u < sizeof st->entry) {
        st->entry[len] = 'e';
        st->entry[len + 1u] = '\0';
    }
}

/** @brief Toggle sign of entry (or of its scientific exponent while typing). */
static void input_sign(calc_state_t *st)
{
    char *ep;
    size_t len;

    if (st->error) return;
    st->entry_tag[0] = '\0';
    if (!st->fresh && (ep = strchr(st->entry, 'e')) != NULL) {
        ep++;
        len = strlen(ep);
        if (*ep == '-') {
            memmove(ep, ep + 1, len);
        } else if (*ep == '+') {
            *ep = '-';
        } else if (strlen(st->entry) + 2u < sizeof st->entry) {
            memmove(ep + 1, ep, len + 1u);
            *ep = '-';
        }
        return;
    }
    if (strcmp(st->entry, "0") == 0) return;
    if (st->just_eval) {
        st->expr[0] = '\0';
        st->just_eval = 0;
        st->repeat_op = OP_NONE;
    }
    len = strlen(st->entry);
    if (st->entry[0] == '-') {
        memmove(st->entry, st->entry + 1, len);
    } else if (len + 2u < sizeof st->entry) {
        memmove(st->entry + 1, st->entry, len + 1u);
        st->entry[0] = '-';
    }
    st->has_entry = 1;
}

/** @brief Delete the last typed character from the current entry. */
static void input_backspace(calc_state_t *st)
{
    size_t len;

    if (st->error) {
        calc_clear_all(st);
        return;
    }
    if (st->fresh) return;
    len = strlen(st->entry);
    if (len <= 1u || (len == 2u && st->entry[0] == '-')) {
        snprintf(st->entry, sizeof st->entry, "0");
        st->fresh = 1;
    } else {
        st->entry[len - 1u] = '\0';
        if (strcmp(st->entry, "-") == 0 || strcmp(st->entry, "-0") == 0) {
            snprintf(st->entry, sizeof st->entry, "0");
            st->fresh = 1;
        }
    }
}

/** @brief Replace the last operator suffix in @c st->expr when user changes ops. */
static void replace_expr_op(calc_state_t *st, calc_op_t old_op, calc_op_t new_op)
{
    const char *old_sym = op_symbol(old_op);
    size_t elen = strlen(st->expr);
    size_t olen = strlen(old_sym);

    if (olen > 0u && elen >= olen &&
        strcmp(st->expr + elen - olen, old_sym) == 0) {
        st->expr[elen - olen] = '\0';
    }
    expr_append(st, op_symbol(new_op));
}

/** @brief Apply binary operator @p op with full operator precedence. */
static void input_binary(calc_state_t *st, calc_op_t op)
{
    if (st->error) return;
    if (st->just_eval) {
        st->expr[0] = '\0';
        st->just_eval = 0;
        st->repeat_op = OP_NONE;
        st->has_entry = 1;
    }

    if (!st->has_entry && st->op_top > 0 && st->ops[st->op_top - 1] != OP_LPAREN) {
        calc_op_t prev = st->ops[st->op_top - 1];
        st->ops[st->op_top - 1] = op;
        replace_expr_op(st, prev, op);
        return;
    }

    {
        double v = parse_entry(st);
        const char *tok = st->entry_tag[0] ? st->entry_tag : st->entry;

        if (st->expr[0] == '\0' || st->expr[strlen(st->expr) - 1] != ')') {
            expr_append(st, tok);
        }
        st->entry_tag[0] = '\0';
        expr_append(st, op_symbol(op));

        if (!push_val(st, v)) return;
        while (st->op_top > 0 && st->ops[st->op_top - 1] != OP_LPAREN) {
            calc_op_t top = st->ops[st->op_top - 1];
            int p_top = op_prec(top);
            int p_new = op_prec(op);
            if (p_top > p_new || (p_top == p_new && !op_right_assoc(op))) {
                if (!reduce_top(st)) return;
            } else {
                break;
            }
        }
        if (st->val_top > 0) {
            (void)format_number(st, st->vals[st->val_top - 1],
                                st->entry, sizeof st->entry);
        }
        if (!push_op(st, op)) return;
        st->fresh = 1;
        st->has_entry = 0;
    }
}

/** @brief Push an opening parenthesis (inserting implicit multiply if needed). */
static void input_lparen(calc_state_t *st)
{
    if (st->error) calc_clear_all(st);
    if (st->just_eval) {
        st->expr[0] = '\0';
        st->just_eval = 0;
        st->repeat_op = OP_NONE;
        st->has_entry = 0;
    }
    if (st->has_entry && (!st->fresh || st->entry_tag[0] != '\0' ||
                          (st->expr[0] != '\0' &&
                           st->expr[strlen(st->expr) - 1] == ')'))) {
        input_binary(st, OP_MUL);
        if (st->error) return;
    }
    if (!push_op(st, OP_LPAREN)) return;
    expr_append(st, "(");
    snprintf(st->entry, sizeof st->entry, "0");
    st->entry_tag[0] = '\0';
    st->fresh = 1;
    st->has_entry = 0;
}

/** @brief Close the innermost open parenthesis group. */
static void input_rparen(calc_state_t *st)
{
    double v;

    if (st->error || open_paren_count(st) == 0) return;
    v = parse_entry(st);
    if (st->expr[0] == '\0' || st->expr[strlen(st->expr) - 1] != ')') {
        expr_append(st, st->entry_tag[0] ? st->entry_tag : st->entry);
    }
    st->entry_tag[0] = '\0';
    expr_append(st, ")");

    if (!push_val(st, v)) return;
    while (st->op_top > 0 && st->ops[st->op_top - 1] != OP_LPAREN) {
        if (!reduce_top(st)) return;
    }
    if (st->op_top > 0 && st->ops[st->op_top - 1] == OP_LPAREN) {
        st->op_top--;
    }
    if (st->val_top > 0) {
        double res = st->vals[--st->val_top];
        (void)format_number(st, res, st->entry, sizeof st->entry);
    }
    st->fresh = 1;
    st->has_entry = 1;
}

/** @brief Evaluate the full pending expression (or repeat the last binary op). */
static void input_equals(calc_state_t *st)
{
    if (st->error) return;

    if (st->just_eval && st->repeat_op != OP_NONE) {
        double a = parse_entry(st);
        int ok = 1;
        double r = apply_binary(st->repeat_op, a, st->repeat_rhs, &ok);
        char lhs[CALC_ENTRY_MAX], rhs[CALC_ENTRY_MAX];

        if (!ok) {
            set_error(st);
            return;
        }
        snprintf(lhs, sizeof lhs, "%s", st->entry);
        (void)format_number(st, st->repeat_rhs, rhs, sizeof rhs);
        snprintf(st->expr, sizeof st->expr, "%s%s%s =",
                 lhs, op_symbol(st->repeat_op), rhs);
        (void)format_number(st, r, st->entry, sizeof st->entry);
        st->fresh = 1;
        st->has_entry = 1;
        return;
    }

    if (st->op_top == 0) {
        double v = parse_entry(st);
        if (st->entry_tag[0] != '\0') {
            snprintf(st->expr, sizeof st->expr, "%s =", st->entry_tag);
            st->entry_tag[0] = '\0';
        } else if (st->expr[0] != '\0' &&
                   st->expr[strlen(st->expr) - 1] == ')') {
            expr_append(st, " =");
        }
        (void)format_number(st, v, st->entry, sizeof st->entry);
        st->fresh = 1;
        st->has_entry = 1;
        st->just_eval = 1;
        return;
    }

    {
        double rhs = parse_entry(st);
        int parens = open_paren_count(st);

        if (st->ops[st->op_top - 1] != OP_LPAREN) {
            st->repeat_op = st->ops[st->op_top - 1];
            st->repeat_rhs = rhs;
        } else {
            st->repeat_op = OP_NONE;
        }

        if (st->expr[0] == '\0' || st->expr[strlen(st->expr) - 1] != ')') {
            expr_append(st, st->entry_tag[0] ? st->entry_tag : st->entry);
        }
        st->entry_tag[0] = '\0';
        for (int i = 0; i < parens; i++) expr_append(st, ")");
        expr_append(st, " =");

        if (!push_val(st, rhs)) return;
        while (st->op_top > 0) {
            if (st->ops[st->op_top - 1] == OP_LPAREN) {
                st->op_top--;
                continue;
            }
            if (!reduce_top(st)) return;
        }
        if (st->val_top > 0) {
            double res = st->vals[--st->val_top];
            st->val_top = 0;
            (void)format_number(st, res, st->entry, sizeof st->entry);
        }
        st->fresh = 1;
        st->has_entry = 1;
        st->just_eval = 1;
    }
}

/** @brief Apply percent: contextual (% of base) after +/-, else x / 100. */
static void input_percent(calc_state_t *st)
{
    double cur;

    if (st->error) return;
    cur = parse_entry(st);
    if (st->op_top > 0 && st->val_top > 0 &&
        (st->ops[st->op_top - 1] == OP_ADD ||
         st->ops[st->op_top - 1] == OP_SUB)) {
        cur = st->vals[st->val_top - 1] * cur / 100.0;
    } else {
        cur = cur / 100.0;
    }
    (void)format_number(st, cur, st->entry, sizeof st->entry);
    st->entry_tag[0] = '\0';
    st->fresh = 1;
    st->has_entry = 1;
}

/** @brief Apply a unary scientific function @p k to the current entry. */
static void input_unary(calc_state_t *st, calc_key_t k)
{
    double x, r = 0.0;
    double rad;
    const char *fn = NULL;
    char arg[CALC_ENTRY_MAX];

    if (st->error) return;
    x = parse_entry(st);
    snprintf(arg, sizeof arg, "%s",
             st->entry_tag[0] ? st->entry_tag : st->entry);
    if (st->just_eval) {
        st->expr[0] = '\0';
        st->just_eval = 0;
        st->repeat_op = OP_NONE;
    }

    switch (k) {
    case KEY_SIN:
        fn = "sin";
        rad = st->deg_mode ? x * CALC_PI / 180.0 : x;
        r = sin(rad);
        if (fabs(r) < 1e-12) r = 0.0;
        break;
    case KEY_COS:
        fn = "cos";
        rad = st->deg_mode ? x * CALC_PI / 180.0 : x;
        r = cos(rad);
        if (fabs(r) < 1e-12) r = 0.0;
        break;
    case KEY_TAN:
        fn = "tan";
        rad = st->deg_mode ? x * CALC_PI / 180.0 : x;
        if (fabs(cos(rad)) < 1e-12) { set_error(st); return; }
        r = tan(rad);
        if (fabs(r) < 1e-12) r = 0.0;
        break;
    case KEY_ASIN:
        fn = "asin";
        if (x < -1.0 || x > 1.0) { set_error(st); return; }
        r = asin(x);
        if (st->deg_mode) r = r * 180.0 / CALC_PI;
        break;
    case KEY_ACOS:
        fn = "acos";
        if (x < -1.0 || x > 1.0) { set_error(st); return; }
        r = acos(x);
        if (st->deg_mode) r = r * 180.0 / CALC_PI;
        break;
    case KEY_ATAN:
        fn = "atan";
        r = atan(x);
        if (st->deg_mode) r = r * 180.0 / CALC_PI;
        break;
    case KEY_LN:
        fn = "ln";
        if (x <= 0.0) { set_error(st); return; }
        r = log(x);
        break;
    case KEY_LOG10:
        fn = "log";
        if (x <= 0.0) { set_error(st); return; }
        r = log10(x);
        break;
    case KEY_EXP:
        fn = "exp";
        r = exp(x);
        break;
    case KEY_POW10:
        fn = "10^";
        r = pow(10.0, x);
        break;
    case KEY_SQRT:
        fn = "\xE2\x88\x9A";
        if (x < 0.0) { set_error(st); return; }
        r = sqrt(x);
        break;
    case KEY_CBRT:
        fn = "\xE2\x88\x9B";
        r = cbrt(x);
        break;
    case KEY_SQR:
        fn = "sqr";
        r = x * x;
        break;
    case KEY_CUBE:
        fn = "cube";
        r = x * x * x;
        break;
    case KEY_INV:
        fn = "1/";
        if (x == 0.0) { set_error(st); return; }
        r = 1.0 / x;
        break;
    case KEY_ABS:
        fn = "abs";
        r = fabs(x);
        break;
    case KEY_FACT:
        fn = "fact";
        if (x < 0.0 || x > 170.0 || floor(x) != x) { set_error(st); return; }
        r = 1.0;
        for (int i = 2; i <= (int)x; i++) r *= (double)i;
        break;
    default:
        return;
    }

    if (!format_number(st, r, st->entry, sizeof st->entry)) return;
    if (fn != NULL) {
        snprintf(st->entry_tag, sizeof st->entry_tag, "%s(%.20s)", fn, arg);
    }
    if (st->op_top == 0) {
        snprintf(st->expr, sizeof st->expr, "%s", st->entry_tag);
    }
    st->fresh = 1;
    st->has_entry = 1;
}

/** @brief Load mathematical constant @p val with symbolic @p tag into entry. */
static void input_constant(calc_state_t *st, double val, const char *tag)
{
    if (st->error) calc_clear_all(st);
    if (st->just_eval) {
        st->expr[0] = '\0';
        st->just_eval = 0;
        st->repeat_op = OP_NONE;
    }
    (void)format_number(st, val, st->entry, sizeof st->entry);
    snprintf(st->entry_tag, sizeof st->entry_tag, "%s", tag);
    st->fresh = 1;
    st->has_entry = 1;
}

/** @brief Dispatch a logical calculator key @p k. */
static void calc_press_key(calc_state_t *st, calc_key_t k)
{
    if (k >= KEY_0 && k <= KEY_9) {
        input_digit(st, (char)('0' + (k - KEY_0)));
        return;
    }
    switch (k) {
    case KEY_DOT:     input_dot(st); break;
    case KEY_EE:      input_ee(st); break;
    case KEY_SIGN:    input_sign(st); break;
    case KEY_BACK:    input_backspace(st); break;
    case KEY_CLEAR:
        if (is_clear_entry_mode(st)) {
            snprintf(st->entry, sizeof st->entry, "0");
            st->entry_tag[0] = '\0';
            st->fresh = 1;
            st->has_entry = 1;
        } else {
            calc_clear_all(st);
        }
        break;
    case KEY_PERCENT: input_percent(st); break;
    case KEY_ADD:     input_binary(st, OP_ADD); break;
    case KEY_SUB:     input_binary(st, OP_SUB); break;
    case KEY_MUL:     input_binary(st, OP_MUL); break;
    case KEY_DIV:     input_binary(st, OP_DIV); break;
    case KEY_MOD:     input_binary(st, OP_MOD); break;
    case KEY_POW:     input_binary(st, OP_POW); break;
    case KEY_YROOT:   input_binary(st, OP_YROOT); break;
    case KEY_LPAREN:  input_lparen(st); break;
    case KEY_RPAREN:  input_rparen(st); break;
    case KEY_EQ:      input_equals(st); break;
    case KEY_2ND:     st->second_fn = !st->second_fn; break;
    case KEY_ANGLE:   st->deg_mode = !st->deg_mode; break;
    case KEY_PI:      input_constant(st, CALC_PI, "\xCF\x80"); break;
    case KEY_TWO_PI:  input_constant(st, 2.0 * CALC_PI, "2\xCF\x80"); break;
    case KEY_E:       input_constant(st, CALC_E, "e"); break;
    case KEY_MC:
        st->memory = 0.0;
        st->has_memory = 0;
        break;
    case KEY_MR:
        if (!st->error) {
            if (st->just_eval) {
                st->expr[0] = '\0';
                st->just_eval = 0;
            }
            (void)format_number(st, st->memory, st->entry, sizeof st->entry);
            st->entry_tag[0] = '\0';
            st->fresh = 1;
            st->has_entry = 1;
        }
        break;
    case KEY_MPLUS:
        if (!st->error) {
            st->memory += parse_entry(st);
            st->has_memory = 1;
            st->fresh = 1;
        }
        break;
    case KEY_MMINUS:
        if (!st->error) {
            st->memory -= parse_entry(st);
            st->has_memory = 1;
            st->fresh = 1;
        }
        break;
    case KEY_SIN:
    case KEY_COS:
    case KEY_TAN:
    case KEY_ASIN:
    case KEY_ACOS:
    case KEY_ATAN:
    case KEY_LN:
    case KEY_EXP:
    case KEY_LOG10:
    case KEY_POW10:
    case KEY_SQRT:
    case KEY_CBRT:
    case KEY_SQR:
    case KEY_CUBE:
    case KEY_INV:
    case KEY_ABS:
    case KEY_FACT:
        input_unary(st, k);
        break;
    default:
        break;
    }
}

/*---------------------------------------------------------------------------*/
/* LAYOUT AND DRAWING                                                        */
/*---------------------------------------------------------------------------*/

/** @brief Return the Basic / Scientific mode buttons and Copy button rects. */
static void top_bar_rects(const calc_state_t *st, tiku_rect_t *r_basic,
                          tiku_rect_t *r_sci, tiku_rect_t *r_copy)
{
    int w = st->w > 220 ? st->w : 220;
    int bw = 72;
    int sw = 88;
    int cw = 54;

    *r_basic = (tiku_rect_t){ CALC_PAD, CALC_PAD, bw, CALC_BAR_H };
    *r_sci   = (tiku_rect_t){ CALC_PAD + bw + 4, CALC_PAD, sw, CALC_BAR_H };
    *r_copy  = (tiku_rect_t){ w - CALC_PAD - cw, CALC_PAD, cw, CALC_BAR_H };
}

/** @brief Return the LCD display well rectangle. */
static tiku_rect_t display_rect(const calc_state_t *st)
{
    int w = st->w > 220 ? st->w : 220;

    return (tiku_rect_t){
        CALC_PAD,
        CALC_PAD + CALC_BAR_H + 8,
        w - 2 * CALC_PAD,
        CALC_DISP_H
    };
}

/** @brief Return the rectangle of keypad cell (@p row, @p col). */
static tiku_rect_t key_cell_rect(const calc_state_t *st, int row, int col)
{
    int w = st->w > 220 ? st->w : 220;
    int h = st->h > 260 ? st->h : 260;
    int cols = st->scientific ? CALC_SCI_COLS : CALC_BASIC_COLS;
    int grid_x = CALC_PAD;
    int grid_y = CALC_PAD + CALC_BAR_H + 8 + CALC_DISP_H + 10;
    int grid_w = w - 2 * CALC_PAD;
    int grid_h = h - grid_y - CALC_PAD;
    int split_gap = st->scientific ? CALC_PAD_SPLIT : 0;
    int avail_w = grid_w - split_gap - (cols - 1) * CALC_GAP;
    int avail_h = grid_h - (CALC_ROWS - 1) * CALC_GAP;
    int cw, ch, x, y;

    if (avail_w < cols * 24) avail_w = cols * 24;
    if (avail_h < CALC_ROWS * 24) avail_h = CALC_ROWS * 24;
    cw = avail_w / cols;
    ch = avail_h / CALC_ROWS;

    x = grid_x + col * (cw + CALC_GAP);
    if (st->scientific && col >= 4) {
        x += split_gap;
    }
    /* Absorb rounding remainder cleanly in the rightmost column / bottom row. */
    if (col == cols - 1) {
        cw = (grid_x + grid_w) - x;
    }
    y = grid_y + row * (ch + CALC_GAP);
    if (row == CALC_ROWS - 1) {
        ch = (grid_y + grid_h) - y;
    }
    return (tiku_rect_t){ x, y, cw, ch };
}

/** @brief Look up slot metadata for keypad cell (@p row, @p col). */
static const calc_slot_t *slot_at(const calc_state_t *st, int row, int col)
{
    if (st->scientific) {
        if (col < 4) return &sci_slots[row][col];
        return &basic_slots[row][col - 4];
    }
    return &basic_slots[row][col];
}

/** @brief Active logical key for keypad cell (@p row, @p col). */
static calc_key_t key_at(const calc_state_t *st, int row, int col)
{
    const calc_slot_t *sl = slot_at(st, row, col);

    return st->second_fn ? sl->shifted : sl->primary;
}

/** @brief Whether binary operator @p k is currently pending at top of stack. */
static int key_is_pending_op(const calc_state_t *st, calc_key_t k)
{
    calc_op_t top;

    if (st->has_entry || st->op_top <= 0) return 0;
    top = st->ops[st->op_top - 1];
    return (k == KEY_ADD && top == OP_ADD) ||
           (k == KEY_SUB && top == OP_SUB) ||
           (k == KEY_MUL && top == OP_MUL) ||
           (k == KEY_DIV && top == OP_DIV) ||
           (k == KEY_MOD && top == OP_MOD) ||
           (k == KEY_POW && top == OP_POW) ||
           (k == KEY_YROOT && top == OP_YROOT);
}

/** @brief Choose the largest crisp font that fits @p text inside @p max_w. */
static const tiku_font_t *fit_readout_font(const char *text, int max_w)
{
    static const int sizes[] = { 26, 22, 18, 15, 13 };

    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        const tiku_font_t *f = tiku_font_at(sizes[i]);
        if (f != NULL && tiku_text_width(f, text) <= max_w) {
            return f;
        }
    }
    return small_font();
}

/** @brief Paint a compact status tag inside the display well and return width. */
static int paint_tag(tiku_surface_t *s, const tiku_font_t *f,
                     int x, int y, const char *txt,
                     tiku_rgb_t bg, tiku_rgb_t fg)
{
    int tw = tiku_text_width(f, txt);
    int pw = tw + 8;
    int ph = f->height + 2;

    tiku_fill_round(s, (tiku_rect_t){ x, y, pw, ph }, 3, TIKU_CORNER_ALL, bg);
    tiku_text(s, f, x + 4, y + 1 + f->ascent, txt, fg);
    return pw;
}

/** @brief Paint the two-line calculator LCD readout well. */
static void paint_display(const calc_state_t *st, tiku_surface_t *s,
                          tiku_rect_t well)
{
    tiku_rgb_t lcd_bg = TIKU_RGB(238, 243, 234);
    const tiku_font_t *sf = small_font();
    const tiku_font_t *rf;
    tiku_rect_t saved = s->clip;
    tiku_rect_t inner = tiku_inset(well, 6);
    int tx = inner.x;
    int parens = open_paren_count(st);

    tiku_ui_sunken(s, well, lcd_bg);
    tiku_clip_set(s, clip_intersect(saved, inner));

    /* Top-left status badges (DEG/RAD, 2nd, M, open parens). */
    if (st->scientific) {
        tx += paint_tag(s, sf, tx, inner.y,
                        st->deg_mode ? "DEG" : "RAD",
                        mix_rgb(lcd_bg, TIKU_C_SELECT, 45), TIKU_C_TEXT) + 4;
        if (st->second_fn) {
            tx += paint_tag(s, sf, tx, inner.y, "2nd",
                            mix_rgb(lcd_bg, TIKU_C_TAB, 150), TIKU_C_TEXT) + 4;
        }
        if (st->has_memory) {
            tx += paint_tag(s, sf, tx, inner.y, "M",
                            mix_rgb(lcd_bg, TIKU_C_PANEL, 160), TIKU_C_TEXT) + 4;
        }
        if (parens > 0) {
            char pbuf[12];
            snprintf(pbuf, sizeof pbuf, "(%d", parens);
            tx += paint_tag(s, sf, tx, inner.y, pbuf,
                            mix_rgb(lcd_bg, TIKU_C_PANEL, 160), TIKU_C_TEXT) + 4;
        }
    }

    /* Top-right expression preview line. */
    if (st->expr[0] != '\0') {
        int ew = tiku_text_width(sf, st->expr);
        int ex = inner.x + inner.w - ew;
        tiku_rect_t eclip = { tx + 2, inner.y, inner.x + inner.w - (tx + 2), sf->height + 4 };

        if (eclip.w > 12) {
            tiku_rect_t prev = s->clip;
            tiku_clip_set(s, clip_intersect(prev, eclip));
            tiku_text(s, sf, ex, inner.y + 1 + sf->ascent, st->expr,
                      tiku_dim(TIKU_C_TEXT, lcd_bg));
            tiku_clip_set(s, prev);
        }
    }

    /* Main numeric readout, right-aligned on the lower portion of the well. */
    rf = fit_readout_font(st->entry, inner.w - 4);
    {
        int rw = tiku_text_width(rf, st->entry);
        int rx = inner.x + inner.w - rw - 2;
        int ry = inner.y + inner.h - rf->height + rf->ascent - 1;
        tiku_rgb_t ink = st->error ? 0x9a2618 : TIKU_C_TEXT;

        if (rx < inner.x) rx = inner.x;
        tiku_text(s, rf, rx, ry, st->entry, ink);
    }
    tiku_clip_set(s, saved);
}

/** @brief Paint one tinted keypad button with subtle role shading. */
static void paint_keypad_button(const calc_state_t *st, tiku_surface_t *s,
                                int row, int col, tiku_rect_t r)
{
    const calc_slot_t *sl = slot_at(st, row, col);
    calc_key_t k = st->second_fn ? sl->shifted : sl->primary;
    const char *lbl = st->second_fn ? sl->shift_label : sl->label;
    unsigned flags = 0;

    if (k == KEY_CLEAR) {
        lbl = is_clear_entry_mode(st) ? "C" : "AC";
    } else if (k == KEY_ANGLE) {
        lbl = st->deg_mode ? "DEG" : "RAD";
    }

    if (st->press_row == row && st->press_col == col) flags |= TIKU_S_PRESSED;
    if (k == KEY_2ND && st->second_fn) flags |= TIKU_S_PRESSED;
    if (key_is_pending_op(st, k)) flags |= TIKU_S_PRESSED;
    if (k == KEY_EQ) flags |= TIKU_S_DEFAULT;

    tiku_ui_button(s, r, lbl, flags);

    /* Subtle accent top strip on operator/function keys for fast scanning. */
    if (!(flags & TIKU_S_PRESSED) && r.w > 12 && r.h > 12) {
        if (k == KEY_ADD || k == KEY_SUB || k == KEY_MUL || k == KEY_DIV) {
            tiku_hline(s, r.x + 4, r.y + 3, r.w - 8,
                       mix_rgb(TIKU_C_PANEL, TIKU_C_TAB, 180));
        } else if (k == KEY_EQ) {
            tiku_hline(s, r.x + 4, r.y + 3, r.w - 8, TIKU_C_SELECT);
        } else if (k == KEY_CLEAR) {
            tiku_hline(s, r.x + 4, r.y + 3, r.w - 8, 0xb85240);
        }
    }
}

/** @brief Paint the complete Calculator window. */
static void calc_paint(void *app, uint32_t id, tiku_surface_t *s)
{
    calc_state_t *st = app;
    tiku_rect_t r_basic, r_sci, r_copy, well;
    int cols = st->scientific ? CALC_SCI_COLS : CALC_BASIC_COLS;

    (void)id;
    st->w = s->w;
    st->h = s->h;

    tiku_ui_panel(s, (tiku_rect_t){ 0, 0, s->w, s->h });

    top_bar_rects(st, &r_basic, &r_sci, &r_copy);
    tiku_ui_button(s, r_basic, "Basic",
                   (!st->scientific || st->press_top == 1) ? TIKU_S_PRESSED : 0);
    tiku_ui_button(s, r_sci, "Scientific",
                   (st->scientific || st->press_top == 2) ? TIKU_S_PRESSED : 0);
    tiku_ui_button(s, r_copy, "Copy",
                   (st->press_top == 3) ? TIKU_S_PRESSED : 0);

    well = display_rect(st);
    paint_display(st, s, well);

    /* Subtle vertical separator between scientific and basic pads. */
    if (st->scientific) {
        tiku_rect_t left_end = key_cell_rect(st, 0, 3);
        tiku_rect_t right_beg = key_cell_rect(st, 0, 4);
        tiku_rect_t bot = key_cell_rect(st, CALC_ROWS - 1, 0);
        int sx = (left_end.x + left_end.w + right_beg.x) / 2;

        tiku_vline(s, sx, left_end.y + 2,
                   (bot.y + bot.h) - left_end.y - 4,
                   tiku_tint(TIKU_C_PANEL, 1.35f));
    }

    for (int row = 0; row < CALC_ROWS; row++) {
        for (int col = 0; col < cols; col++) {
            tiku_rect_t kr = key_cell_rect(st, row, col);
            paint_keypad_button(st, s, row, col, kr);
        }
    }
}

/*---------------------------------------------------------------------------*/
/* MENUS, MODE SWITCHING AND EVENTS                                          */
/*---------------------------------------------------------------------------*/

/** @brief Publish the Calculator menu bar using transient heap storage. */
static void publish_menus(calc_state_t *st)
{
    tiku_menuset_t *set;

    if (!st->services || !st->services->menus || !st->id) return;
    set = calloc(1, sizeof *set);
    if (set == NULL) return;

    set->nmenu = 1;
    snprintf(set->menu[0].title, sizeof set->menu[0].title, "Calculator");
    set->menu[0].nitem = 7;

    snprintf(set->menu[0].item[0].label, sizeof set->menu[0].item[0].label,
             "Basic Mode");
    set->menu[0].item[0].command = CMD_MODE_BASIC;
    set->menu[0].item[0].enabled = st->scientific ? 1 : 0;

    snprintf(set->menu[0].item[1].label, sizeof set->menu[0].item[1].label,
             "Scientific Mode");
    set->menu[0].item[1].command = CMD_MODE_SCI;
    set->menu[0].item[1].enabled = st->scientific ? 0 : 1;

    snprintf(set->menu[0].item[2].label, sizeof set->menu[0].item[2].label,
             "%s", st->deg_mode ? "Switch to Radians (RAD)"
                                : "Switch to Degrees (DEG)");
    set->menu[0].item[2].command = CMD_TOGGLE_ANGLE;
    set->menu[0].item[2].enabled = 1;

    snprintf(set->menu[0].item[3].label, sizeof set->menu[0].item[3].label,
             "Copy Result");
    set->menu[0].item[3].command = CMD_COPY;
    set->menu[0].item[3].enabled = 1;

    snprintf(set->menu[0].item[4].label, sizeof set->menu[0].item[4].label,
             "Paste");
    set->menu[0].item[4].command = CMD_PASTE;
    set->menu[0].item[4].enabled = 1;

    snprintf(set->menu[0].item[5].label, sizeof set->menu[0].item[5].label,
             "Clear All");
    set->menu[0].item[5].command = CMD_CLEAR_ALL;
    set->menu[0].item[5].enabled = 1;

    snprintf(set->menu[0].item[6].label, sizeof set->menu[0].item[6].label,
             "Close");
    set->menu[0].item[6].command = CMD_CLOSE;
    set->menu[0].item[6].enabled = 1;

    (void)st->services->menus(st->services->ctx, st->id, set);
    free(set);
}

/** @brief Switch between Basic and Scientific modes and resize window cleanly. */
static void set_mode(calc_state_t *st, int scientific)
{
    int target_w = scientific ? CALC_SCI_W : CALC_BASIC_W;
    int target_h = scientific ? CALC_SCI_H : CALC_BASIC_H;

    if (st->scientific == !!scientific) return;
    st->scientific = !!scientific;
    if (!st->scientific) st->second_fn = 0;
    st->w = target_w;
    st->h = target_h;
    if (st->services && st->id) {
        if (st->services->resize) {
            (void)st->services->resize(st->services->ctx, st->id,
                                       target_w, target_h);
        } else if (st->services->configure) {
            (void)st->services->configure(st->services->ctx, st->id,
                                          "Calculator", target_w, target_h,
                                          1, 1);
        }
    }
    publish_menus(st);
    request_redraw(st);
}

/** @brief Paste a numeric string from the desktop clipboard if present. */
static void paste_clipboard(calc_state_t *st)
{
    const char *clip;
    char *end = NULL;
    double v;

    if (!st->services || !st->services->clip_text) return;
    clip = st->services->clip_text(st->services->ctx, NULL);
    if (clip == NULL || clip[0] == '\0') return;
    v = strtod(clip, &end);
    if (end == clip || !isfinite(v)) return;
    if (st->error) calc_clear_all(st);
    if (st->just_eval) {
        st->expr[0] = '\0';
        st->just_eval = 0;
    }
    (void)format_number(st, v, st->entry, sizeof st->entry);
    st->entry_tag[0] = '\0';
    st->fresh = 1;
    st->has_entry = 1;
}

/** @brief Map a physical/soft keyboard event to a calculator action. */
static int handle_key(calc_state_t *st, const tiku_event_t *ev)
{
    char ch = (ev->text[0] != '\0' && ev->text[1] == '\0') ? ev->text[0] : 0;

    if (ev->key == TIKU_KEY_RETURN) { calc_press_key(st, KEY_EQ); return 1; }
    if (ev->key == TIKU_KEY_BACKSPACE) { calc_press_key(st, KEY_BACK); return 1; }
    if (ev->key == TIKU_KEY_ESCAPE || ev->key == TIKU_KEY_DELETE) {
        calc_clear_all(st);
        return 1;
    }
    if (ch == 0 && ev->key >= 32u && ev->key < 127u) ch = (char)ev->key;
    if (ch >= '0' && ch <= '9') {
        calc_press_key(st, (calc_key_t)(KEY_0 + (ch - '0')));
        return 1;
    }
    switch (ch) {
    case '.': calc_press_key(st, KEY_DOT); return 1;
    case '+': calc_press_key(st, KEY_ADD); return 1;
    case '-': calc_press_key(st, KEY_SUB); return 1;
    case '*':
    case 'x':
    case 'X': calc_press_key(st, KEY_MUL); return 1;
    case '/': calc_press_key(st, KEY_DIV); return 1;
    case '%': calc_press_key(st, KEY_PERCENT); return 1;
    case '=': calc_press_key(st, KEY_EQ); return 1;
    case '^': calc_press_key(st, KEY_POW); return 1;
    case '(': calc_press_key(st, KEY_LPAREN); return 1;
    case ')': calc_press_key(st, KEY_RPAREN); return 1;
    case '!': calc_press_key(st, KEY_FACT); return 1;
    case 'p':
    case 'P': calc_press_key(st, KEY_PI); return 1;
    case 'e': calc_press_key(st, KEY_E); return 1;
    case 'E': calc_press_key(st, KEY_EE); return 1;
    case 's': calc_press_key(st, KEY_SIN); return 1;
    case 'c': calc_press_key(st, KEY_COS); return 1;
    case 't': calc_press_key(st, KEY_TAN); return 1;
    case 'l': calc_press_key(st, KEY_LN); return 1;
    case 'g': calc_press_key(st, KEY_LOG10); return 1;
    case 'r': calc_press_key(st, KEY_SQRT); return 1;
    case 'm':
    case 'M': set_mode(st, !st->scientific); return 1;
    default: break;
    }
    return 0;
}

/** @brief Handle pointer, keyboard and resize events. */
static int calc_event(void *state, const tiku_event_t *ev)
{
    calc_state_t *st = state;
    tiku_rect_t r_basic, r_sci, r_copy;
    int cols = st->scientific ? CALC_SCI_COLS : CALC_BASIC_COLS;

    if (ev->type == TIKU_EVENT_CLOSE ||
        (ev->type == TIKU_EVENT_KEY_DOWN && (ev->modifiers & TIKU_MOD_CMD) &&
         (ev->key == 'w' || ev->key == 'q'))) return 1;
    if (ev->type == TIKU_EVENT_RESIZE) {
        st->w = ev->width;
        st->h = ev->height;
        request_redraw(st);
        return 0;
    }
    if (ev->type == TIKU_EVENT_DEACTIVATED) {
        if (st->press_row >= 0 || st->press_top != 0) {
            st->press_row = -1;
            st->press_col = -1;
            st->press_top = 0;
            request_redraw(st);
        }
        return 0;
    }

    if (ev->type == TIKU_EVENT_KEY_DOWN) {
        if (handle_key(st, ev)) {
            request_redraw(st);
        }
        return 0;
    }

    top_bar_rects(st, &r_basic, &r_sci, &r_copy);

    if (ev->type == TIKU_EVENT_POINTER_DOWN) {
        st->press_row = -1;
        st->press_col = -1;
        st->press_top = 0;

        if (pt_in_slop(r_basic, ev->x, ev->y, 2)) {
            st->press_top = 1;
            request_redraw(st);
            return 0;
        }
        if (pt_in_slop(r_sci, ev->x, ev->y, 2)) {
            st->press_top = 2;
            request_redraw(st);
            return 0;
        }
        if (pt_in_slop(r_copy, ev->x, ev->y, 2)) {
            st->press_top = 3;
            request_redraw(st);
            return 0;
        }
        for (int row = 0; row < CALC_ROWS; row++) {
            for (int col = 0; col < cols; col++) {
                tiku_rect_t kr = key_cell_rect(st, row, col);
                if (pt_in_slop(kr, ev->x, ev->y, 2)) {
                    st->press_row = row;
                    st->press_col = col;
                    request_redraw(st);
                    return 0;
                }
            }
        }
        return 0;
    }

    if (ev->type == TIKU_EVENT_POINTER_UP) {
        int pr = st->press_row;
        int pc = st->press_col;
        int pt = st->press_top;

        st->press_row = -1;
        st->press_col = -1;
        st->press_top = 0;

        if (pt == 1 && pt_in_slop(r_basic, ev->x, ev->y, 8)) {
            set_mode(st, 0);
            return 0;
        }
        if (pt == 2 && pt_in_slop(r_sci, ev->x, ev->y, 8)) {
            set_mode(st, 1);
            return 0;
        }
        if (pt == 3 && pt_in_slop(r_copy, ev->x, ev->y, 8)) {
            if (st->services && st->services->clip_set) {
                (void)st->services->clip_set(st->services->ctx, st->entry);
            }
            request_redraw(st);
            return 0;
        }
        if (pr >= 0 && pr < CALC_ROWS && pc >= 0 && pc < cols) {
            tiku_rect_t kr = key_cell_rect(st, pr, pc);
            if (pt_in_slop(kr, ev->x, ev->y, 8)) {
                calc_key_t k = key_at(st, pr, pc);
                calc_press_key(st, k);
                if (k == KEY_ANGLE) publish_menus(st);
            }
            request_redraw(st);
            return 0;
        }
        if (pt != 0) request_redraw(st);
        return 0;
    }

    return 0;
}

/** @brief Handle Calculator menu commands. */
static int calc_pick(void *state, uint32_t window, int command)
{
    calc_state_t *st = state;

    (void)window;
    switch (command) {
    case CMD_MODE_BASIC:
        set_mode(st, 0);
        break;
    case CMD_MODE_SCI:
        set_mode(st, 1);
        break;
    case CMD_TOGGLE_ANGLE:
        st->deg_mode = !st->deg_mode;
        publish_menus(st);
        request_redraw(st);
        break;
    case CMD_COPY:
        if (st->services && st->services->clip_set) {
            (void)st->services->clip_set(st->services->ctx, st->entry);
        }
        break;
    case CMD_PASTE:
        paste_clipboard(st);
        request_redraw(st);
        break;
    case CMD_CLEAR_ALL:
        calc_clear_all(st);
        request_redraw(st);
        break;
    case CMD_CLOSE:
        return 1;
    default:
        break;
    }
    return 0;
}

/** @brief Open the Calculator window in Basic mode. */
static int calc_start(void **state, const tiku_app_services_t *services)
{
    calc_state_t *st;

    if (!services) return -1;
    if (!(services->open_drawn && services->redraw) &&
        !(services->open && services->frame)) {
        return -1;
    }
    st = calloc(1, sizeof *st);
    if (st == NULL) return -1;

    st->services = services;
    st->w = CALC_BASIC_W;
    st->h = CALC_BASIC_H;
    st->deg_mode = 1;
    st->press_row = -1;
    st->press_col = -1;
    calc_clear_all(st);

    if (services->open_drawn && services->redraw) {
        st->id = services->open_drawn(services->ctx, "Calculator",
                                      st->w, st->h, calc_paint, st);
    } else {
        st->id = services->open(services->ctx, "Calculator", st->w, st->h);
    }
    if (!st->id) {
        free(st);
        return -1;
    }
    if (services->sizeable) services->sizeable(services->ctx, st->id);
    publish_menus(st);
    request_redraw(st);
    *state = st;
    return 0;
}

/** @brief Release Calculator state on window close. */
static void calc_stop(void *state)
{
    calc_state_t *st = state;

    if (st == NULL) return;
    tiku_surface_free(st->frame);
    free(st);
}

const tiku_app_descriptor_t surface_calculator_app = {
    .id = "org.tikuos.calculator",
    .name = "Calculator",
    .start = calc_start,
    .stop = calc_stop,
    .event = calc_event,
    .pick = calc_pick
};

#ifdef SURFACE_APP_MODULE
const tiku_app_export_t tiku_app_v1 = {
    TIKU_APP_ABI, sizeof surface_calculator_app, &surface_calculator_app
};
#endif
