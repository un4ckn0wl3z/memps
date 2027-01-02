#pragma once

#include <stddef.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/types.h>
#include "menu.h"

#ifndef APP_VERSION /* the Makefile takes it from ../VERSION */
#define APP_VERSION "dev"
#endif
/* 1 when this is built as a trainer, see trainer.c. It keeps nothing on the disk but its log. */
#ifndef TRAINER
#define TRAINER 0
#endif
#define APP_PORT (TRAINER ? 9780 : 9778)
#define APP_NAME (TRAINER ? "trainer" : "memps")

/* ---- log.c ---- */
void   log_open(const char *path);
void   app_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
size_t log_tail(char *out, size_t cap);

/* ---- sys_ps5.c / sys_host.c: everything that is only true on one system ---- */
typedef struct {
    int      pid;
    char     name[64];
    char     title_id[12]; /* "" when it isn't a game */
    uint64_t resident;     /* bytes */
    int      system;       /* part of the console's own software: never written to */
} proc_t;

enum { MAP_R = 1, MAP_W = 2, MAP_X = 4 };
typedef struct {
    uint64_t start, end;
    int      prot;
} map_t;

extern const char *const SYS_DATA_DIR;
extern const size_t      SYS_PAGE;
void   sys_boot(void);
void   sys_notify(const char *text);
int    sys_lan_ip(char *out, size_t cap);
proc_t *sys_procs(int *n);                 /* free it; NULL on failure */
int    sys_alive(int pid);
map_t *sys_maps(int pid, int *n);          /* sorted by address; free it; NULL on failure */
size_t sys_read(int pid, uint64_t addr, void *buf, size_t len);        /* bytes read before the first page that isn't there */
size_t sys_write(int pid, uint64_t addr, const void *buf, size_t len);
typedef struct { uint64_t to; const void *from; uint32_t len; } part_of_t;
int    sys_write_parts(int pid, const part_of_t *p, int n); /* the same for a lot of plain data at once, in order of address. 0, or -1 */
size_t sys_write_fixed(int pid, uint64_t addr, const void *buf, size_t len); /* code and constants */
/* How it is written: see settings.c. */
enum { W_AUTO, W_DMAP, W_PTRACE, W_MDBG, W_COUNT };
typedef struct { const char *id, *name, *about; } way_t;
extern const way_t WRITE_WAYS[W_COUNT];
int    sys_write_auto(void);               /* which one "automatic" is here */
void   sys_write_way(int way);
/* One way has to stop the game. Between on and off it is stopped at most once. */
void   sys_write_together(int on);
/* Before memps ends: lets the game go and allows no more writing. */
void   sys_write_end(void);
typedef struct { char name[40]; uint64_t base, size; int system; } mod_t;
mod_t *sys_mods(int pid, int *n);          /* what is loaded, the game itself as eboot.bin; free it */
void   sys_version(const char *title_id, char out[17]);     /* "01.05", or "" */
int    sys_pause(int pid, int on);         /* 0, or -1 */
long long sys_free_bytes(const char *path);
extern const int SYS_MAP_ANON;             /* the flag of the game's own mmap */
uint64_t sys_symbol(int pid, const char *name); /* a function of the system's libraries in the game, or 0 */
int      sys_symbols(int pid, const char *name, uint64_t *out, int max); /* all of that name, as two libraries may have one each */
int    sys_runnable(int pid, uint64_t a, size_t len); /* memory that the game was given may also be run. 0, -1, or 1: the game can ask for it itself */

/* ---- settings.c: kept in /data/memps/settings.txt ---- */
void   settings_load(void);
int    settings_depth(void);               /* pointers in a row, at most */
int    settings_reach(void);               /* bytes from where a pointer leads */
int    settings_json(char *out, size_t cap);
int    settings_set(const char *key, const char *value); /* 0, or -1 when there is no such thing */

/* ---- mem.c: what may be touched ---- */
/* Data only: readable, writable, not code. Neighbours are joined. */
map_t *mem_data(int pid, int *n);
/* May [addr, addr+len) be written to? Or only be read: then what the game can only read itself counts, too.
 * The list of areas is at most 2 s old. */
int    mem_ok(int pid, uint64_t addr, size_t len, int write);
/* Fills buf; ok[i] says whether page i of it (counted from addr) was there. Missing pages are zero. Returns pages read. */
size_t mem_read(int pid, uint64_t addr, uint8_t *buf, size_t len, uint8_t *ok);
/* Whether the game's own code can be read, or is execute-only. Reads a few bytes, writes nothing. */
enum { CODE_UNKNOWN, CODE_READABLE, CODE_LOCKED };
int    mem_code(int pid);
int    mem_system_page(uint64_t start, uint64_t end); /* never to be touched */
/* For payloads, which the system knows no image of: the practice target carries a mark. */
int    mem_marked(int pid, uint64_t *base, uint64_t *size);

/* ---- value.c ---- */
enum { T_I8, T_I16, T_I32, T_I64, T_F32, T_F64, T_TEXT, T_BYTES, T_COUNT, T_ALL /* for scans: every number type at once */ };
#define VAL_MAX 64
typedef struct {
    int     type;
    int     len;           /* bytes in memory */
    uint8_t b[VAL_MAX];
    uint8_t mask[VAL_MAX]; /* T_BYTES: 0 = any byte ("??") */
    int     decimals;      /* as typed, for comparing floats the way people read them */
} val_t;
int  type_of(const char *name);                    /* -1: unknown */
extern const char *const TYPE_NAMES[T_COUNT];
int  type_size(int type);                          /* 0 for text and bytes */
int  val_parse(int type, const char *s, val_t *out); /* 0, or -1 */
void val_print(int type, const uint8_t *b, int len, char *out, size_t cap);

/* ---- scan.c ---- */
enum { OP_EXACT, OP_BETWEEN, OP_GREATER, OP_LESS, OP_UNKNOWN,          /* first or next (unknown: first only) */
       OP_CHANGED, OP_SAME, OP_UP, OP_DOWN, OP_UP_BY, OP_DOWN_BY, OP_COUNT }; /* next only */
extern const char *const OP_NAMES[OP_COUNT];
int    scan_start(int pid, int type, int op, const char *v, const char *v2, int aligned, int pause, char *err, size_t cap);
int    scan_next(int op, const char *v, const char *v2, int vs_first, int pause, char *err, size_t cap);
void   scan_cancel(void);
int    scan_undo(void);
void   scan_reset(void);                             /* waits for a running one to stop */
size_t scan_state(char *out, size_t cap);            /* JSON object */
char  *scan_results(uint64_t from, int n, uint64_t lo, uint64_t hi, size_t *len); /* JSON; free it. Only those from lo to before hi, if hi isn't 0 */

/* ---- mod.c ---- */
#define PATH_MAX_STEPS 7
#define PATHS          256 /* that vote; the others wait in a file */
typedef struct { char mod[40]; uint64_t base; int n; int32_t off[PATH_MAX_STEPS]; int seen; } path_t; /* seen: 0 unknown, else 1 + how many of its n + 1 links the game's code has, see refs.c */ /* a place in a module; then n times: follow, and add */
mod_t *mod_list(int pid, int *n);                    /* sorted by address; free it */
const mod_t *mod_in(const mod_t *m, int n, uint64_t addr);
uint64_t mod_base(int pid, const char *name);        /* 0: not loaded */
size_t mod_text(int pid, uint64_t addr, char *out, size_t cap); /* "eboot.bin+1A2B30", or "" when it isn't static */
void   path_text(const path_t *p, char *out, size_t cap);
int    addr_parse(const char *text, uint64_t *addr, path_t *p);

/* ---- code.c: the game's code, only to look at ---- */
char  *code_json(int pid, uint64_t a, int rows, int before, size_t *len, const char **err); /* free it; NULL: *err says why */

/* ---- find.c: searching the code ---- */
int    find_bytes(int pid, const char *pattern, const char **err);   /* 0, or -1 */
int    find_field(int pid, const char *off, int access, int size, const char *with, int within, int same, int both, const char **err); /* access: 0 any, 1 writes, 2 reads, 3 reads and then writes, 4 the same with less; both: the second offset, too */
int    find_refs(int pid, uint64_t a, int span, const char **err);    /* what uses this address */
char  *find_json(int from, int n, size_t *len);
void   find_cancel(void);
void   find_stop(void);                              /* waits for it, and forgets what was found */

/* ---- watch.c: who writes to a value ---- */
int    watch_start(int pid, uint64_t addr, int len, const char **err);
int    watch_spent(int pid); /* has this very run of the game been stopped by it? */
int    watch_busy(void);
char  *watch_json(size_t *len);
void   watch_cancel(void);
void   watch_stop(void);

/* ---- patch.c: changes to code and to tables of functions, which can be undone ---- */
void   patch_open(int pid, const char *title_id, const char *name); /* those from last time, all off */
void   patch_close(void);                            /* undoes all that are on */
int    patch_code(uint64_t a, const char *how, const char *bytes, const char *name, int on, char *err, size_t cap); /* its id, or -1 */
int    patch_pointer(uint64_t at, uint64_t to, const char *how, const char *name, char *err, size_t cap);
int    patch_hook(uint64_t a, const char *how, const char *bytes, const char *code, int keep, int raw, const char *name, int on, char *plan, size_t room, char *err, size_t cap); /* plan: only say what would be done */
int    patch_import(int pointer, const char *at, const char *was, const char *now, const char *parts, const char *name, char *err, size_t cap); /* off; 0: there already */
int    patch_on(int id, int on, char *err, size_t cap);
int    patch_name(int id, const char *name, char *err, size_t cap);
int    patch_edit(int id, const char *bytes, char *err, size_t cap); /* other bytes in its place; stays on or off */
int    patch_del(int id, char *err, size_t cap);
char  *patch_json(size_t *len);
int    patch_items(menu_item_t *out, int max);       /* what the menu over the game shows of them */
char  *functions_json(uint64_t a, size_t *len, const char **err); /* the functions of an object, or of a table */

int    patch_taken(uint64_t from, uint64_t to);      /* has the list something there, on or off? */

/* ---- calls.c: who calls a place in the code, without stopping the game ---- */
int    calls_start(int pid, uint64_t a, const char *place, const char *when, const char *also, int secs, const char *name, int start, char *err, size_t cap);
int    calls_busy(void);
int    calls_asked(void);                            /* does an AI ask for one? */
int    calls_at(uint64_t a, uint64_t end);           /* is its jump between these? */
void   calls_no(void);                               /* what was asked for isn't wanted */
void   calls_stop(void);
void   calls_end(void);                              /* waits for it, takes the jump back, and forgets everything */
char  *calls_json(int n, uint64_t only, size_t *len);
int    calls_told(uint64_t f, int arg, uint64_t *out, int max); /* the last numbers in one argument (0, 1 xmm; 4 to 9 rdi to r9), when f is what was looked at */

uint64_t calls_box(int pid, uint64_t a, size_t size, const char mark[16], char *err, size_t cap); /* free memory next to the game's variables */

/* ---- overlay.c: code of our own that lives in the game ---- */
int    overlay_start(int pid, const char *title, char *err, size_t cap);
void   overlay_stop(void);                           /* only says so */
void   overlay_end(void);                            /* and waits for it */
char  *overlay_json(size_t *len);
int    overlay_is(int *screens, int *menu);          /* 0 out, 1 on its way in, 2 in, 3 on its way out. screens: pictures come by; menu: 0 none, 1 ready, 2 open, 3 failed */
void   overlay_said(char *out, size_t cap); /* the last thing it had to say */
/* Code on the game's own thread, when it asks for the controller: rdi has where the n2 bytes b are, rsi is from. It is
 * tried again for a while until it answers 1. */
int    overlay_run(const uint8_t *code, int n, const void *b, int n2, uint64_t from, char *err, size_t cap);

/* places.c */
#define PLACE_MAX  256
#define PLACE_CODE 768
void   places_open(int pid, const char *title_id, const char *name, const char *version);
void   places_close(void);
int    places_recipe(const char *way, int size, const char *code, int raw, int xyz, int grid, int cell, const char *name, const char *version, int asked, const char *spots, char *err, size_t cap);
int    places_use(void);
void   places_no(void);                           /* not what is proposed */
void   places_forget(void);
int    places_save(const char *name, const char *bytes, char *err, size_t cap);
int    places_go(int id, char *err, size_t cap); /* 0: back */
int    places_name(int id, const char *name);
int    places_del(int id);
char  *places_json(size_t *len);
int    places_items(menu_item_t *out, int max);
int    places_press(int id, char *err, size_t cap);
char  *overlay_picture(int deep, size_t *len);      /* a BMP of what the game shows; free it; NULL: nothing to see */
int    overlay_box(int on, char *err, size_t cap);   /* a coloured box over the game */
int    overlay_menu(const char *what, char *err, size_t cap); /* ready, open, close, off */

/* ---- buddy_game.c: which code changes a kept value ---- */
int    buddy_start(int pid, int id, char *err, size_t cap);
void   buddy_cancel(void);
void   buddy_end(void);                              /* waits for it, and forgets what was found */
char  *buddy_json(size_t *len);
int    buddy_hook(int i, uint64_t f, int what, char *code, size_t room, uint64_t *at, char *label, size_t lroom, char *err, size_t cap);
int    buddy_watch(int i, uint64_t f, char *when, size_t cap);

/* ---- cheats.c: cheat files of other tools ---- */
void   cheats_open(int pid, const char *title_id, const char *name, const char *version); /* those from last time, all off */
void   cheats_close(void);                           /* switches them off and forgets them */
int    cheats_add(const char *const v[8], const char *lines, int last, char *err, size_t cap); /* file, version, title ID, module, name, note, needs, button. The id, 0: there already, -1 */
int    cheats_on(int id, int on, char *err, size_t cap);
int    cheats_proven(void);                          /* the game's code is what they expect, whatever version it says */
int    cheats_del(const char *file, char *err, size_t cap);
char  *cheats_json(int all, size_t *len);
int    cheats_items(menu_item_t *out, int max);
int    cheats_press(int id, char *err, size_t cap);   /* the other way round, with the one it needs */
char  *cheats_files(size_t *len);                    /* for this game, in the folders of other tools */
size_t cheats_sources(char out[4096]);               /* repositories on GitHub, a line each; the browser asks them */
int    cheats_sources_set(const char *list);         /* NULL: the usual ones */
char  *cheats_file(int dir, const char *name, size_t *len);

/* ---- record.c: values over time ---- */
int    record_start(int pid, const char *what, int rate, int secs, char *err, size_t cap);
int    record_mark(const char *text);
int    record_busy(void);
void   record_stop(void);
void   record_end(void);
char  *record_json(int most, size_t *len);
char  *record_once(int pid, const char *what, size_t *len, char *err, size_t cap);

/* ---- ptr.c ---- */
uint64_t ptr_walk(int pid, const path_t *p);           /* where it leads, or 0 */
/* Looks for ways to addr, or, with a file `in` of an earlier search, keeps those of it that lead
 * there now (and looks anew when none does). All of them go to the file `out` if there are more than
 * PATHS; p has the best n of `all`. `before` is how many `in` had, 0 for a new search. */
typedef struct { const char *err; const path_t *p; int n, all, before, full; } ptr_done_t; /* full: of the n, all links are in the code; -1: not looked */
/* Only looks which of these ways the code uses. */
int    ptr_check(int pid, uint64_t addr, const path_t *p, int n, int id, void (*then)(int id, const ptr_done_t *r));
/* Something else for the same thread, with the same progress; one at a time. It frees arg. */
int    ptr_run(void (*fn)(void *arg, atomic_int *stop, atomic_ullong *done, atomic_ullong *total), void *arg);
int    ptr_start(int pid, uint64_t addr, int pause, const char *in, const char *out, int id, void (*then)(int id, const ptr_done_t *r));
void   ptr_cancel(void);
void   ptr_stop(void);                               /* and waits for it */
size_t ptr_state(char *out, size_t cap);

/* ---- table.c: the addresses kept, held at a value, and saved for next time ---- */
void   table_run(void);
const char *table_version(void);                     /* of the game that is open */
void   table_open(int pid, const char *title_id, const char *name, const char *version); /* with what was saved for it */
int    table_add_path(int pid, const path_t *p, int type, int len, const char *label); /* saved at once */
/* For others who play the same game: the saved rows with their ways, as JSON; free it. */
char  *table_export(const char *title_id, size_t *len);
/* One value of such a file. `like`: a row it lies beside, or 0; `shift` bytes further than the first of
 * them. Nothing is written to the game. Its id, 0 when it is there already, or -1 when the list is full. */
int    table_import(int pid, const path_t *p, int n, int type, int len, const char *label, const char *value, const char *version, int like, int shift);
int    table_near(int id, int d, int type, int len, const char *label);   /* the same ways, d bytes further */
int    table_where(int id, uint64_t *addr, path_t *way, int *saved);       /* 0, or -1 */
int    table_save(int id, int pause, char *err, size_t cap);
int    table_same(int id, int now, int pause, char *err, size_t cap);
int    table_trim(int id, int pause, char *err, size_t cap);              /* it is right now: drops the ways that lead elsewhere */
int    table_check(int id, char *err, size_t cap);     /* which of its ways does the code use? */
int    table_seen(int id, char *err, size_t cap);      /* keeps only those that it uses from end to end */
int    table_anew(int id, char *err, size_t cap);      /* finds the static places by signatures; 0: of all rows from another version */
char  *table_ways(int id, size_t *len);
int    table_paths(int id, path_t *out, int max, int *type, uint64_t *addr, char label[64]); /* the best that lead to it now; how many, or -1 */
int    table_hold_saved(void);
int    table_add(int pid, uint64_t addr, int type, int len, const char *label);  /* its id, or -1 */
int    table_set(int id, const char *v, char *err, size_t cap);
int    table_hold(int id, int on);
int    table_keep(int id, int on, const char *v, char *err, size_t cap);  /* the number it is held at: v, or if empty the last one. Doesn't have to be there yet */
int    table_label(int id, const char *label);
int    table_del(int id);
void   table_clear(void);
char  *table_json(size_t *len);
int    table_items(menu_item_t *out, int max);

/* ---- main.c ---- */
size_t json_str(char *out, size_t cap, const char *s);
void   text_cut(char *out, size_t cap, const char *s); /* no half letters at the end */

/* ---- page.S ---- */
extern const char page_start[], page_end[], trainer_page[], trainer_page_end[], trainer_elf[], trainer_elf_end[], inside_elf[], inside_elf_end[], gate_code[], gate_code_end[], gate_fill[], menu_font[], menu_font_end[];
