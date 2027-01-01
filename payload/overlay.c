/* Code of our own that lives in the game: the ground for a menu drawn over it. Without a debugger, without a file
 * the game would have to load, and without a HEN. On Windows this is called manual mapping.
 *
 *  1. A game asks for its controller all the time, through a pointer in its data that the system filled in when
 *     it started. That pointer is led to a few bytes behind the game's last function (gate.S).
 *  2. Through them memps can have the game's own thread do an errand, as the system only gives memory to who
 *     asks for it himself: call this function, with these arguments, and tell what it said. So the game asks
 *     for some memory.
 *  3. memps puts the module (inside/) into it as a loader would: its pieces to their places, the addresses in
 *     it set right, the system's functions looked up in the game's own libraries. Then the memory may be run.
 *  4. The game's thread calls the module once, which starts a thread of its own and from then on sees the
 *     controller before the game does.
 *
 * What tells memps and the game's code of each other is the box, next to the game's variables. When it ends, the
 * pointers are put back, the thread ends, and the memory stays with the game for the next time. */
#include "app.h"
#include "code.h"
#include "hook.h"
#include "inside/inside.h"

#include <elf.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* FreeBSD and Linux don't call them the same. */
enum { PLAIN = 1, GLOB_DAT = 6, JUMP_SLOT = 7, RELATIVE = 8 };
#define SLOTS 4
#define SHARED 0x1000 /* bytes at the start of our memory for inside_t, before the module */
static const char MARK[16] = "memps:inside:1";

typedef struct {
    char     mark[16];
    uint32_t state, count;           /* gate.S: 0 nothing, 1 an errand, 2 on it, 3 done; how often it came by */
    uint64_t next;                   /* where the game goes on */
    uint64_t fn, arg[6], result;
    uint64_t gate, real, slot[SLOTS];
    uint64_t mem, size;              /* what the game was given */
    uint64_t scrap, end;
} box_t;
_Static_assert(offsetof(box_t, next) == 0x18 && offsetof(box_t, arg) == 0x28 && offsetof(box_t, result) == 0x58, "gate.S counts on it");

enum { OFF, STARTING, ON, STOPPING };
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, one = PTHREAD_MUTEX_INITIALIZER; /* one: starting and ending */
static pthread_t  worker;
static int        started, pid;
static atomic_int stop, is, beats, pads, buttons; /* the two in the middle: in a second */
static char       said[300], through[40];
static uint64_t   box_at, memory;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    va_list v;
    va_start(v, fmt);
    pthread_mutex_lock(&lock);
    vsnprintf(said, sizeof said, fmt, v);
    app_log("overlay: %s", said);
    pthread_mutex_unlock(&lock);
    va_end(v);
}
static int64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
/* A page that the game has not written to yet may not be writable yet either. */
static int put(uint64_t a, const void *b, size_t n) { return sys_write(pid, a, b, n) == n || sys_write_fixed(pid, a, b, n) == n ? 0 : -1; }
static int get(uint64_t a, void *b, size_t n) { return sys_read(pid, a, b, n) == n ? 0 : -1; }
static int put4(uint64_t a, uint32_t v) { return put(a, &v, 4); }
#define BOX(field)    (box_at + offsetof(box_t, field))
#define INSIDE(field) (memory + offsetof(inside_t, field))

/* ---------- where the game asks for its controller ---------- */

static int find_slots(uint64_t fn, uint64_t *out) {
    enum { STEP = 1 << 20 };
    int n = 0, nm = 0, na = 0;
    mod_t *mods = mod_list(pid, &nm);
    map_t *m = sys_maps(pid, &na);
    uint8_t *b = malloc(STEP), *ok = malloc(STEP / SYS_PAGE + 1);
    for (int i = 0; mods && m && b && ok && i < nm; i++) {
        if (mods[i].system) continue;
        for (int k = 0; k < na; k++) {
            uint64_t lo = m[k].start > mods[i].base ? m[k].start : mods[i].base, hi = m[k].end < mods[i].base + mods[i].size ? m[k].end : mods[i].base + mods[i].size;
            if (m[k].prot & MAP_X) continue;
            for (uint64_t a = lo & ~(uint64_t)(SYS_PAGE - 1); lo < hi && a < hi && n < SLOTS && !atomic_load(&stop); a += STEP) {
                size_t len = hi - a < STEP ? (size_t)(hi - a) : STEP;
                mem_read(pid, a, b, len, ok);
                for (size_t q = 0; q + 8 <= len && n < SLOTS; q += 8) {
                    uint64_t v;
                    memcpy(&v, b + q, 8);
                    if (v == fn && a + q >= lo && (a + q < box_at || a + q >= box_at + sizeof(box_t))) out[n++] = a + q; /* not our own note of it */
                }
            }
        }
    }
    free(ok);
    free(b);
    free(m);
    free(mods);
    return n;
}

/* ---------- errands ---------- */

/* 0 when the game's thread has done it. It doesn't come by while the game is stopped or in the background. */
static int call(const char *what, uint64_t fn, const uint64_t arg[6], int secs, uint64_t *result) {
    uint32_t s = 0;
    if (put(BOX(arg), arg, 48) || put(BOX(fn), &fn, 8) || put4(BOX(state), 1)) { say("the game's memory can't be written to (%s)", what); return -1; }
    for (int64_t until = now_ms() + secs * 1000; now_ms() < until && sys_alive(pid);) {
        if (get(BOX(state), &s, 4)) break;
        if (s == 3) { get(BOX(result), result, 8); put4(BOX(state), 0); return 0; }
        if (s == 1 && atomic_load(&stop)) break;
        usleep(2000);
    }
    if (s == 1) { /* taken back, unless the thread has come by after all */
        put4(BOX(state), 0);
        usleep(50 * 1000);
    }
    say(s == 2 ? "the game didn't come back from %s. Close it and start it anew" : "the game didn't come by to do it (%s). Is it running in the foreground?", what);
    return -1;
}

/* ---------- the module ---------- */

/* Makes the module ready to run at `to`. NULL, or what is wrong. Everything in the file is our own. */
static const char *map_module(uint64_t to, uint8_t **image, size_t *size, uint64_t *entry, char *name, size_t cap) {
    const uint8_t *f = (const uint8_t *)inside_elf;
    size_t len = (size_t)(inside_elf_end - inside_elf);
    const Elf64_Ehdr *e = (const void *)f;
    *image = NULL;
    *size = 0;
    if (len < sizeof *e || memcmp(e->e_ident, ELFMAG, 4)) return "this memps carries no module";
    const Elf64_Phdr *p = (const void *)(f + e->e_phoff);
    const Elf64_Dyn *d = NULL;
    for (int i = 0; i < e->e_phnum; i++) if (p[i].p_type == PT_LOAD && p[i].p_vaddr + p[i].p_memsz > *size) *size = p[i].p_vaddr + p[i].p_memsz;
    uint8_t *b = *image = calloc(1, *size + 16);
    if (!b) return "no memory";
    for (int i = 0; i < e->e_phnum; i++) {
        if (p[i].p_type == PT_LOAD) memcpy(b + p[i].p_vaddr, f + p[i].p_offset, p[i].p_filesz);
        if (p[i].p_type == PT_DYNAMIC) d = (const void *)(f + p[i].p_offset);
    }
    uint64_t v[32] = { 0 };
    for (; d && d->d_tag; d++) if (d->d_tag < 32) v[d->d_tag] = d->d_un.d_val;
    const Elf64_Sym *sym = (const void *)(b + v[DT_SYMTAB]);
    const struct { uint64_t at, n; } lists[] = { { v[DT_RELA], v[DT_RELASZ] }, { v[DT_JMPREL], v[DT_PLTRELSZ] } };
    for (int l = 0; l < 2; l++) for (uint64_t i = 0; i < lists[l].n / sizeof(Elf64_Rela); i++) {
        Elf64_Rela r;
        memcpy(&r, b + lists[l].at + i * sizeof r, sizeof r);
        uint64_t value = 0, type = ELF64_R_TYPE(r.r_info);
        if (type == RELATIVE) value = to + (uint64_t)r.r_addend;
        else if (type == GLOB_DAT || type == JUMP_SLOT || type == PLAIN) {
            const Elf64_Sym *s = &sym[ELF64_R_SYM(r.r_info)];
            snprintf(name, cap, "%s", (const char *)b + v[DT_STRTAB] + s->st_name);
            value = s->st_shndx ? to + s->st_value : sys_symbol(pid, name);
            if (!value && ELF64_ST_BIND(s->st_info) != STB_WEAK) return "a function of the system isn't there in this game";
            if (type == PLAIN) value += (uint64_t)r.r_addend;
        } else return "the module needs something that isn't known here";
        if (r.r_offset + 8 > *size) return "the module is damaged";
        memcpy(b + r.r_offset, &value, 8);
    }
    *entry = to + e->e_entry;
    return NULL;
}

static void put_gate(uint8_t *b, size_t n) {
    static const uint64_t hole = 0x1122334455667788ull;
    memcpy(b, gate_code, n);
    for (size_t i = 0; i + 8 <= n; i++) if (!memcmp(b + i, &hole, 8)) memcpy(b + i, &box_at, 8);
}

/* ---------- from beginning to end ---------- */

/* Everything back, as far as it got. 1: a thread of the game may still be in our code. */
static int undo(box_t *x) {
    uint32_t s = INSIDE_NEW;
    int stuck = 0;
    if (!box_at || !x->real || !sys_alive(pid)) return 0;
    put(BOX(next), &x->real, 8);
    for (int i = 0; i < SLOTS; i++) {
        uint64_t v = 0;
        if (x->slot[i] && !get(x->slot[i], &v, 8) && v == x->gate && sys_write_fixed(pid, x->slot[i], &x->real, 8) != 8) say("the pointer at %llx couldn't be put back", (unsigned long long)x->slot[i]);
    }
    if (memory && !get(INSIDE(state), &s, 4) && s == INSIDE_RUNS) {
        put4(INSIDE(stop), 1);
        for (int i = 0; i < 100 && sys_alive(pid) && !get(INSIDE(state), &s, 4) && s == INSIDE_RUNS; i++) usleep(20 * 1000);
        stuck = s == INSIDE_RUNS;
    }
    usleep(100 * 1000);
    return stuck;
}

static int begin(box_t *x) {
    static const char *const asks[] = { "scePadReadState", "scePadRead", "scePadReadStateExt", "scePadReadExt" };
    char err[200], name[80] = "";
    uint64_t slot[SLOTS] = { 0 }, real = 0, game, v, entry;
    int n = 0;
    say("looking for where the game asks for the controller");
    game = mod_base(pid, "eboot.bin");
    if (!game) { say("the game isn't there yet"); return -1; }

    if (!code_readable(pid)) { say("the console guards this game's code, so nothing can be put there"); return -1; }

    /* Has memps been here before, in this very run of the game? */
    if (!(box_at = calls_box(pid, game, sizeof *x, MARK, err, sizeof err))) { say("%s", err); return -1; }
    if (get(box_at, x, sizeof *x)) { say("the game's memory can't be read"); return -1; }
    if (!memcmp(x->mark, MARK, 16)) {
        for (size_t i = 0; i < sizeof asks / sizeof *asks && !real; i++) if (sys_symbol(pid, asks[i]) == x->real) real = x->real;
        if (!real) { box_at = 0; say("what an earlier memps left in the game can't be read. Close the game and start it anew"); return -1; }
        memory = x->mem;
        if (undo(x)) { x->mem = 0; say("what an earlier memps left in the game doesn't end; taking new memory"); }
    } else memset(x, 0, sizeof *x);
    memory = 0;

    for (size_t i = 0; i < sizeof asks / sizeof *asks && !n && !atomic_load(&stop); i++) {
        if (!(real = sys_symbol(pid, asks[i]))) continue;
        n = find_slots(real, slot);
        snprintf(name, sizeof name, "%s", asks[i]);
    }
    if (atomic_load(&stop)) return -1;
    if (!n) { say("the game has no pointer to the system's controller functions yet. Play for a moment, then try again"); return -1; }
    pthread_mutex_lock(&lock);
    snprintf(through, sizeof through, "%s", name);
    pthread_mutex_unlock(&lock);

    const size_t len = (size_t)(gate_code_end - gate_code);
    uint8_t code[400], there[400];
    if (len > sizeof code) { say("the gate is too long"); return -1; }
    put_gate(code, len);
    if (!x->gate || get(x->gate, there, len) || memcmp(code, there, len)) {
        if (!(x->gate = hook_room(pid, (int)len, patch_taken))) { say("there is no room behind the game's last function"); return -1; }
        if (sys_write_fixed(pid, x->gate, code, len) != len || get(x->gate, there, len) || memcmp(code, there, len)) { say("the code behind the game's last function couldn't be written"); return -1; }
    }
    memcpy(x->mark, MARK, 16);
    memcpy(x->slot, slot, sizeof slot);
    x->state = x->count = 0;
    x->next = x->real = real;
    x->end = 1;
    if (put(box_at, x, sizeof *x)) { say("the box couldn't be written"); return -1; }
    app_log("overlay: %s at %llx, %d pointers, the first at %llx; gate %llx, box %llx", name, (unsigned long long)real, n, (unsigned long long)slot[0], (unsigned long long)x->gate, (unsigned long long)box_at);
    for (int i = 0; i < n; i++) if (sys_write_fixed(pid, slot[i], &x->gate, 8) != 8) { say("the pointer to %s couldn't be led to memps", name); return -1; }

    say("waiting for the game to ask for the controller");
    uint32_t count = 0;
    for (int i = 0; i < 1000 && count < 2 && !atomic_load(&stop) && sys_alive(pid); i++) { usleep(20 * 1000); if (get(BOX(count), &count, 4)) break; }
    if (atomic_load(&stop)) return -1;
    if (count < 2) { say("the game didn't ask for the controller within 20 seconds. Bring it to the foreground, then try again"); return -1; }

    uint8_t *image;
    size_t size, whole;
    const char *bad = map_module(0, &image, &size, &entry, name, sizeof name); /* how big it is, and whether all is there */
    free(image);
    if (bad) { say("%s (%s)", bad, name); return -1; }
    whole = (SHARED + size + 0xffff) & ~(size_t)0xffff;
    if (!x->mem || x->size < whole) {
        uint64_t ask = sys_symbol(pid, "mmap");
        say("asking for %zu KB of memory in the game's name", whole >> 10);
        if (!ask) { say("the game's mmap wasn't found"); return -1; }
        if (call("asking for memory", ask, (const uint64_t[6]){ 0, whole, 3, 2 | (uint64_t)SYS_MAP_ANON, (uint64_t)-1, 0 }, 10, &v)) return -1;
        if (v < 0x10000 || v >> 47 || v % SYS_PAGE) { say("the system gave the game no memory (%llx)", (unsigned long long)v); return -1; }
        memory = v;
        if (call("filling it", x->gate + (uint64_t)(gate_fill - gate_code), (const uint64_t[6]){ memory, whole }, 10, &v)) return -1;
        int rc = sys_runnable(pid, memory, whole);
        if (rc > 0) { uint64_t p = sys_symbol(pid, "mprotect"); rc = p && !call("making it run", p, (const uint64_t[6]){ memory, whole, 7 }, 10, &v) && !v ? 0 : -1; }
        if (rc) { memory = 0; say("the system doesn't let the new memory run"); return -1; }
        x->mem = memory;
        x->size = whole;
        put(BOX(mem), &x->mem, 16);
    }
    memory = x->mem;

    inside_t shared = { .magic = INSIDE_MAGIC, .pad_real = real };
    bad = map_module(memory + SHARED, &image, &size, &entry, name, sizeof name);
    if (!bad && (put(memory, &shared, sizeof shared) || put(memory + SHARED, image, size))) bad = "the module couldn't be written into the game";
    uint8_t *check = malloc(size + 1);
    if (!bad && (!check || get(memory + SHARED, check, size) || memcmp(check, image, size))) bad = "the module isn't in the game as it was written";
    free(check);
    free(image);
    if (bad) { say("%s", bad); return -1; }
    if (call("starting the module", entry, (const uint64_t[6]){ memory }, 10, &v)) return -1;
    if ((int)v) { say("the module couldn't start its thread (%d)", (int)v); return -1; }
    for (int i = 0; i < 100 && !get(memory, &shared, sizeof shared) && !shared.beats; i++) usleep(20 * 1000);
    if (!shared.beats || !shared.pad) { say("the module's thread doesn't run"); return -1; }
    if (put(BOX(next), &shared.pad, 8)) { say("the controller couldn't be led through the module"); return -1; }
    return 0;
}

static void *run(void *a) {
    box_t x;
    (void)a;
    memset(&x, 0, sizeof x);
    if (begin(&x) == 0) {
        atomic_store(&is, ON);
        say("our code runs in the game");
        sys_notify("memps is in the game");
        inside_t s, was;
        int64_t t = now_ms();
        int ok = !get(memory, &was, sizeof was);
        while (ok && !atomic_load(&stop) && sys_alive(pid)) {
            usleep(50 * 1000);
            if (get(memory, &s, sizeof s)) break;
            atomic_store(&buttons, (int)s.buttons);
            int64_t n = now_ms();
            if (n - t < 1000) continue;
            atomic_store(&beats, (int)((int64_t)(s.beats - was.beats) * 1000 / (n - t)));
            atomic_store(&pads, (int)((int64_t)(s.pads - was.pads) * 1000 / (n - t)));
            was = s;
            t = n;
        }
        atomic_store(&is, STOPPING);
        int alive = sys_alive(pid);
        say(undo(&x) ? "the pointers are put back, but our thread in the game doesn't end. Close the game and start it anew" : alive ? "taken out again" : "the game has ended");
    } else { /* what went wrong has been said */
        atomic_store(&is, STOPPING);
        undo(&x);
        if (atomic_load(&stop)) say("stopped");
    }
    atomic_store(&beats, 0);
    atomic_store(&pads, 0);
    atomic_store(&buttons, 0);
    atomic_store(&is, OFF);
    return NULL;
}

int overlay_start(int p, char *err, size_t cap) {
    int rc = -1;
    pthread_mutex_lock(&one);
    if (!p || !sys_alive(p)) snprintf(err, cap, "choose a game first");
    else if (watch_busy()) snprintf(err, cap, "wait until memps has found out who writes to the value");
    else if (atomic_load(&is) != OFF) snprintf(err, cap, "it is in the game already");
    else {
        if (started) pthread_join(worker, NULL);
        pid = p;
        box_at = memory = 0;
        atomic_store(&stop, 0);
        atomic_store(&is, STARTING);
        started = pthread_create(&worker, NULL, run, NULL) == 0;
        if (started) rc = 0; else { atomic_store(&is, OFF); snprintf(err, cap, "no thread could be started"); }
    }
    pthread_mutex_unlock(&one);
    return rc;
}
void overlay_stop(void) { atomic_store(&stop, 1); }
void overlay_end(void) {
    pthread_mutex_lock(&one);
    atomic_store(&stop, 1);
    if (started) pthread_join(worker, NULL);
    started = 0;
    pthread_mutex_lock(&lock);
    *said = *through = 0;
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&one);
}

char *overlay_json(size_t *len) {
    static const char *const words[] = { "off", "starting", "on", "stopping" };
    static const struct { uint32_t bit; const char *name; } B[] = { { 2, "L3" }, { 4, "R3" }, { 8, "Options" }, { 0x10, "Up" }, { 0x20, "Right" }, { 0x40, "Down" }, { 0x80, "Left" }, { 0x100, "L2" }, { 0x200, "R2" }, { 0x400, "L1" }, { 0x800, "R1" }, { 0x1000, "Triangle" }, { 0x2000, "Circle" }, { 0x4000, "Cross" }, { 0x8000, "Square" }, { 0x100000, "Touchpad" } };
    char *out = malloc(2048), s[700];
    if (!out) return NULL;
    uint32_t b = (uint32_t)atomic_load(&buttons);
    pthread_mutex_lock(&lock);
    json_str(s, sizeof s, said);
    int n = snprintf(out, 2048, "{\"state\":\"%s\",\"said\":\"%s\",\"through\":\"%s\",\"beats\":%d,\"pads\":%d,\"memory\":\"%llx\",\"buttons\":[", words[atomic_load(&is)], s, through, atomic_load(&beats), atomic_load(&pads), (unsigned long long)memory), k = 0;
    pthread_mutex_unlock(&lock);
    for (size_t i = 0; i < sizeof B / sizeof *B; i++) if (b & B[i].bit) n += snprintf(out + n, 2048 - (size_t)n, "%s\"%s\"", k++ ? "," : "", B[i].name);
    n += snprintf(out + n, 2048 - (size_t)n, "]}");
    *len = (size_t)n;
    return out;
}
