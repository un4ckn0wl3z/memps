/* Values as people type them, and as they are in memory. */
#include "app.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const TYPE_NAMES[T_COUNT] = { "i8", "i16", "i32", "i64", "f32", "f64", "text", "bytes", "hidden" };

int type_of(const char *name) {
    for (int i = 0; i < T_HIDDEN; i++) if (!strcmp(name, TYPE_NAMES[i])) return i;
    return -1;
}

int type_size(int t) {
    static const int s[T_COUNT] = { 1, 2, 4, 8, 4, 8, 0, 0, 8 };
    return s[t];
}

static int nib(int c) { return isdigit(c) ? c - '0' : isxdigit(c) ? tolower(c) - 'a' + 10 : -1; }

int val_parse(int type, const char *s, val_t *v) {
    memset(v, 0, sizeof *v);
    v->type = type;
    v->len = type_size(type);
    if (type == T_TEXT) {
        size_t n = strlen(s);
        if (!n || n > VAL_MAX) return -1;
        memcpy(v->b, s, n);
        v->len = (int)n;
        return 0;
    }
    if (type == T_BYTES) { /* "48 8b ?? 05", spaces are optional */
        int real = 0;
        while (*s) {
            if (isspace((unsigned char)*s)) { s++; continue; }
            if (v->len == VAL_MAX) return -1;
            if (*s == '?') { s += s[1] == '?' ? 2 : 1; v->len++; continue; }
            int a = nib((unsigned char)s[0]), b = a < 0 ? -1 : nib((unsigned char)s[1]);
            if (b < 0) return -1;
            v->b[v->len] = (uint8_t)(a << 4 | b);
            v->mask[v->len++] = 0xff;
            real++;
            s += 2;
        }
        return real ? 0 : -1;
    }
    if (type == T_HIDDEN) { /* 4 bytes in the end, but 8 where it is */
        int bad = val_parse(T_I32, s, v);
        v->type = type;
        v->len = 8;
        return bad;
    }
    while (isspace((unsigned char)*s)) s++;
    char *end;
    errno = 0;
    if (type == T_F32 || type == T_F64) {
        double d = strtod(s, &end);
        if (end == s || !__builtin_isfinite(d)) return -1;
        const char *dot = memchr(s, '.', (size_t)(end - s));
        if (dot) for (const char *p = dot + 1; p < end && isdigit((unsigned char)*p); p++) v->decimals++;
        if (type == T_F32) {
            float f = (float)d;
            if (!__builtin_isfinite(f)) return -1;
            memcpy(v->b, &f, 4);
        } else memcpy(v->b, &d, 8);
    } else {
        /* -1 and 4294967295 are the same 32 bits; both are taken. */
        int hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X'), bits = v->len * 8;
        int64_t x;
        if (*s == '-') {
            x = strtoll(s, &end, 10);
            if (bits < 64 && x < -(1ll << (bits - 1))) return -1;
        } else {
            uint64_t u = strtoull(s, &end, hex ? 16 : 10);
            if (bits < 64 && u >> bits) return -1;
            x = (int64_t)u;
        }
        if (end == s || errno) return -1;
        memcpy(v->b, &x, (size_t)v->len);
    }
    while (isspace((unsigned char)*end)) end++;
    return *end ? -1 : 0;
}

void val_print(int type, const uint8_t *b, int len, char *out, size_t cap) {
    int8_t a; int16_t s; int32_t i; int64_t l; float f; double d;
    switch (type) {
    case T_I8:  memcpy(&a, b, 1); snprintf(out, cap, "%d", a); return;
    case T_I16: memcpy(&s, b, 2); snprintf(out, cap, "%d", s); return;
    case T_I32: memcpy(&i, b, 4); snprintf(out, cap, "%d", i); return;
    case T_I64: memcpy(&l, b, 8); snprintf(out, cap, "%lld", (long long)l); return;
    case T_F32: memcpy(&f, b, 4); snprintf(out, cap, "%.7g", (double)f); return;
    case T_F64: memcpy(&d, b, 8); snprintf(out, cap, "%.10g", d); return;
    case T_TEXT: {
        size_t o = 0;
        for (int k = 0; k < len && o + 1 < cap; k++) out[o++] = b[k] >= 0x20 && b[k] < 0x7f ? (char)b[k] : '.';
        out[o] = 0;
        return;
    }
    default: {
        size_t o = 0;
        *out = 0;
        for (int k = 0; k < len && o + 4 < cap; k++) o += (size_t)snprintf(out + o, cap - o, k ? " %02x" : "%02x", b[k]);
    }
    }
}
