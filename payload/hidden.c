/* Numbers that a game keeps scrambled, see hidden.h. As neither the key nor r and s are known, all are tried: a wrong
 * place fits once in 15 million, so a first scan leaves some hundred of them and the next one hardly any. */
#include "hidden.h"

#include <string.h>

static uint32_t rol(uint32_t v, int n) { n &= 31; return n ? v << n | v >> (32 - n) : v; }
static uint32_t ror(uint32_t v, int n) { return rol(v, 32 - (n & 31)); }

uint32_t hidden_read(const uint8_t *p, how_t h) {
    uint32_t d, k;
    memcpy(&d, p, 4);
    memcpy(&k, p + 4, 4);
    if (h.r == HIDDEN_XOR) return d ^ k;
    k = ror(k, h.r);
    return rol(rol(d ^ k, 16), (int)(k & 15) + h.s);
}
void hidden_write(uint8_t *p, how_t h, uint32_t v) {
    uint32_t k;
    memcpy(&k, p + 4, 4);
    if (h.r == HIDDEN_XOR) v ^= k;
    else { k = ror(k, h.r); v = rol(ror(v, (int)(k & 15) + h.s), 16) ^ k; }
    memcpy(p, &v, 4);
}

int hidden_is(const uint8_t *p, uint32_t v, const uint8_t *old, uint32_t was, how_t *h) {
    uint32_t k;
    memcpy(&k, p + 4, 4);
    if (!k || k == v) return 0; /* without a key it isn't hidden, and memory is full of zeros */
    for (int r = HIDDEN_XOR; r >= 0; r--)
        for (int s = 0; s < (r == HIDDEN_XOR ? 1 : HIDDEN_S); s++) {
            how_t t = { r, s };
            if (hidden_read(p, t) != v || (old && hidden_read(old, t) != was)) continue;
            if (h) *h = t;
            return 1;
        }
    return 0;
}

#if defined(__x86_64__)
#include <immintrin.h>
/* Eight places at a time. Undone up to s, a place has to be one of the HIDDEN_S turned forms of v. */
__attribute__((target("avx2"))) static uint32_t eight(__m256i d, __m256i k, const __m256i *form) { /* form[0] is v itself */
    const __m256i low = _mm256_set1_epi32(15), w = _mm256_set1_epi32(32), half = _mm256_setr_epi8(2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13, 2,3,0,1, 6,7,4,5, 10,11,8,9, 14,15,12,13);
    const __m256i none = _mm256_or_si256(_mm256_cmpeq_epi32(k, _mm256_setzero_si256()), _mm256_cmpeq_epi32(k, form[0]));
    __m256i any = _mm256_cmpeq_epi32(_mm256_xor_si256(d, k), form[0]);
    for (int r = 0; r < 32; r++) {
        __m256i x = _mm256_shuffle_epi8(_mm256_xor_si256(d, k), half), n = _mm256_and_si256(k, low);
        x = _mm256_or_si256(_mm256_sllv_epi32(x, n), _mm256_srlv_epi32(x, _mm256_sub_epi32(w, n)));
        for (int s = 0; s < HIDDEN_S; s++) any = _mm256_or_si256(any, _mm256_cmpeq_epi32(x, form[s]));
        k = _mm256_or_si256(_mm256_srli_epi32(k, 1), _mm256_slli_epi32(k, 31));
    }
    return (uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(_mm256_andnot_si256(none, any)));
}
__attribute__((target("avx2"))) static uint32_t wide(const uint8_t *p, uint32_t step, uint32_t n, uint32_t v, uint8_t *hit) {
    __m256i form[HIDDEN_S];
    uint32_t i = 0;
    for (int s = 0; s < HIDDEN_S; s++) form[s] = _mm256_set1_epi32((int)ror(v, s));
    for (; i + 8 <= n; i += 8) {
        __m256i d, k;
        if (step == 4) { d = _mm256_loadu_si256((const __m256i *)(p + (size_t)i * 4)); k = _mm256_loadu_si256((const __m256i *)(p + (size_t)i * 4 + 4)); }
        else {
            uint32_t a[8], b[8];
            for (int j = 0; j < 8; j++) { memcpy(&a[j], p + (size_t)(i + (uint32_t)j) * step, 4); memcpy(&b[j], p + (size_t)(i + (uint32_t)j) * step + 4, 4); }
            d = _mm256_loadu_si256((const __m256i *)a);
            k = _mm256_loadu_si256((const __m256i *)b);
        }
        uint32_t m = _mm256_testz_si256(k, k) ? 0 : eight(d, k, form);
        for (int j = 0; j < 8; j++) hit[i + (uint32_t)j] &= m >> j & 1;
    }
    return i;
}
#else
static uint32_t wide(const uint8_t *p, uint32_t step, uint32_t n, uint32_t v, uint8_t *hit) { (void)p; (void)step; (void)n; (void)v; (void)hit; return 0; }
#endif

void hidden_find(const uint8_t *p, uint32_t step, uint32_t n, uint32_t v, uint8_t *hit) {
    for (uint32_t i = wide(p, step, n, v, hit); i < n; i++) if (hit[i]) hit[i] = (uint8_t)hidden_is(p + (size_t)i * step, v, NULL, 0, NULL);
}
