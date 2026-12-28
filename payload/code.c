/* The game's code, as instructions. Only read, and only with the system's debug call: when the
 * hypervisor guards the code, that answers with an error and nothing else happens. The decoding is
 * done by Zydis. */
#include "app.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <Zydis/Zydis.h>

#define ROWS_MAX 200

/* The parts of the game's own modules that can run, sorted by address. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static map_t *areas;
static int    count, of;
static time_t when;

/* With the lock held. */
static void look(int pid) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (areas && of == pid && now.tv_sec - when < 5) return;
    int all = 0, nmods = 0;
    map_t *m = sys_maps(pid, &all);
    mod_t *mods = mod_list(pid, &nmods);
    free(areas);
    areas = calloc((size_t)all + 1, sizeof *areas);
    count = 0;
    of = pid;
    when = now.tv_sec;
    for (int i = 0; m && mods && areas && i < all; i++) {
        const mod_t *in = m[i].prot & MAP_X ? mod_in(mods, nmods, m[i].start) : NULL;
        if (!in || in->system || mem_system_page(m[i].start, m[i].end)) continue;
        if (count && areas[count - 1].end == m[i].start) areas[count - 1].end = m[i].end;
        else areas[count++] = m[i];
    }
    free(m);
    free(mods);
}

/* The area a is in; a == 0: the first one of eboot.bin. */
static int area_of(int pid, uint64_t a, map_t *out) {
    uint64_t base = a ? 0 : mod_base(pid, "eboot.bin");
    int found = 0;
    pthread_mutex_lock(&lock);
    look(pid);
    for (int i = 0; i < count && !found; i++) if (a ? a >= areas[i].start && a < areas[i].end : areas[i].end > base) { *out = areas[i]; found = 1; }
    pthread_mutex_unlock(&lock);
    return found;
}

static ZydisDecoder   decoder;
static ZydisFormatter formatter;
static void once(void) {
    ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
    ZydisFormatterInit(&formatter, ZYDIS_FORMATTER_STYLE_INTEL);
    ZydisFormatterSetProperty(&formatter, ZYDIS_FORMATTER_PROP_HEX_PREFIX, (ZyanUPointer)"");
    ZydisFormatterSetProperty(&formatter, ZYDIS_FORMATTER_PROP_ADDR_PADDING_ABSOLUTE, ZYDIS_PADDING_DISABLED);
    ZydisFormatterSetProperty(&formatter, ZYDIS_FORMATTER_PROP_DISP_PADDING, ZYDIS_PADDING_DISABLED);
    ZydisFormatterSetProperty(&formatter, ZYDIS_FORMATTER_PROP_IMM_PADDING, ZYDIS_PADDING_DISABLED);
}

static int length_at(const uint8_t *b, size_t n) {
    ZydisDecodedInstruction in;
    return ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, NULL, b, n, &in)) ? in.length : 1;
}

/* Instructions have no marks where they begin. So decoding starts some way before and is taken when it
 * arrives at `end` exactly; it falls into step by itself after a few. Returns where the last `rows` begin. */
static size_t step_back(const uint8_t *b, size_t end, int rows) {
    for (size_t from = 0; from < 32 && from < end; from++) {
        size_t last[ROWS_MAX], at = from;
        int n = 0;
        while (at < end) { last[n++ % rows] = at; at += (size_t)length_at(b + at, end + 15 - at); }
        if (at == end) return n > rows ? last[n % rows] : last[0];
    }
    return end > (size_t)rows ? end - (size_t)rows : 0;
}

/* `rows` instructions from a on, or those before it. a == 0: where the code of eboot.bin begins. */
char *code_json(int pid, uint64_t a, int rows, int before, size_t *len, const char **err) {
    static pthread_once_t ready = PTHREAD_ONCE_INIT;
    pthread_once(&ready, once);
    map_t in;
    if (rows < 1 || rows > ROWS_MAX) rows = 40;
    if (!area_of(pid, a, &in)) { *err = a ? "there is no code of the game at this address" : "the game's code wasn't found yet"; return NULL; }
    if (!a) a = in.start;
    size_t back = before ? (size_t)rows * 15 + 64 : 0;
    if (a - in.start < back) back = a - in.start;
    size_t want = back + (before ? 16 : (size_t)rows * 15);
    if (in.end - (a - back) < want) want = in.end - (a - back);
    uint8_t *b = calloc(1, want + 32);
    char *out = malloc((size_t)rows * 420 + 300);
    size_t got = b ? sys_read(pid, a - back, b, want) : 0, at = 0;
    if (!out || got <= back) { free(b); free(out); *err = got || !b || !out ? "this can't be read just now" : "the code can't be read: the console guards it"; return NULL; }
    size_t p = back ? step_back(b, back, rows) : 0, end = before ? back : got;
    char s[72], to[72];
    mod_text(pid, a, s, sizeof s);
    at += (size_t)sprintf(out, "{\"start\":\"%llx\",\"end\":\"%llx\",\"rows\":[", (unsigned long long)in.start, (unsigned long long)in.end);
    for (int i = 0; i < rows && p < end; i++) {
        ZydisDecodedInstruction ins;
        ZydisDecodedOperand op[ZYDIS_MAX_OPERAND_COUNT];
        uint64_t here = a - back + p, target = 0;
        char text[160], hex[32];
        const char *kind = "";
        int n = 1, data = 0;
        if (ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, b + p, got - p, &ins, op)) && ZYAN_SUCCESS(ZydisFormatterFormatInstruction(&formatter, &ins, op, ins.operand_count_visible, text, sizeof text, here, NULL))) {
            n = ins.length;
            kind = ins.meta.category == ZYDIS_CATEGORY_CALL ? "call" : ins.meta.category == ZYDIS_CATEGORY_UNCOND_BR ? "jmp" : ins.meta.category == ZYDIS_CATEGORY_COND_BR ? "jcc" : ins.meta.category == ZYDIS_CATEGORY_RET ? "ret" : "";
            for (int k = 0; k < ins.operand_count_visible && !target; k++) {
                ZyanU64 t;
                int rel = op[k].type == ZYDIS_OPERAND_TYPE_IMMEDIATE && op[k].imm.is_relative, rip = op[k].type == ZYDIS_OPERAND_TYPE_MEMORY && op[k].mem.base == ZYDIS_REGISTER_RIP;
                if ((rel || rip) && ZYAN_SUCCESS(ZydisCalcAbsoluteAddress(&ins, &op[k], here, &t))) { target = t; data = rip; }
            }
        } else {
            if (got - p < 15 && got < want) break; /* cut off, not wrong */
            snprintf(text, sizeof text, "db %02X", b[p]);
            kind = "bad";
        }
        for (int k = 0; k < n; k++) sprintf(hex + k * 2, "%02x", b[p + (size_t)k]);
        mod_text(pid, here, s, sizeof s);
        *to = 0;
        if (target) mod_text(pid, target, to, sizeof to);
        at += (size_t)sprintf(out + at, "%s{\"a\":\"%llx\",\"s\":\"%s\",\"b\":\"%s\",\"t\":\"%s\",\"k\":\"%s\"", i ? "," : "", (unsigned long long)here, s, hex, text, kind);
        if (target) at += (size_t)sprintf(out + at, ",\"to\":\"%llx\",\"ts\":\"%s\",\"d\":%s", (unsigned long long)target, to, !data ? "\"code\"" : mem_ok(pid, target, 8, 0) ? "\"data\"" : "\"\"");
        out[at++] = '}';
        p += (size_t)n;
    }
    at += (size_t)sprintf(out + at, "],\"next\":\"%llx\"}", (unsigned long long)(a - back + p));
    free(b);
    *len = at;
    return out;
}
