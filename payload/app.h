#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifndef APP_VERSION /* the Makefile takes it from ../VERSION */
#define APP_VERSION "dev"
#endif
#define APP_PORT 9778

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
int    sys_pause(int pid, int on);         /* 0, or -1 */
long long sys_free_bytes(const char *path);

/* ---- mem.c: what may be touched ---- */
/* Data only: readable, writable, not code. Neighbours are joined. */
map_t *mem_data(int pid, int *n);
/* May [addr, addr+len) be read, or written to? The list of areas is at most 2 s old. */
int    mem_ok(int pid, uint64_t addr, size_t len, int write);
/* Fills buf; ok[i] says whether page i of it (counted from addr) was there. Missing pages are zero. Returns pages read. */
size_t mem_read(int pid, uint64_t addr, uint8_t *buf, size_t len, uint8_t *ok);

/* ---- value.c ---- */
enum { T_I8, T_I16, T_I32, T_I64, T_F32, T_F64, T_TEXT, T_BYTES, T_COUNT };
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
int    scan_next(int op, const char *v, const char *v2, int pause, char *err, size_t cap);
void   scan_cancel(void);
int    scan_undo(void);
void   scan_reset(void);                             /* waits for a running one to stop */
size_t scan_state(char *out, size_t cap);            /* JSON object */
char  *scan_results(uint64_t from, int n, size_t *len); /* JSON; free it */

/* ---- table.c: the addresses kept, and those held at a value ---- */
void   table_run(void);
int    table_add(int pid, uint64_t addr, int type, int len, const char *label);  /* its id, or -1 */
int    table_set(int id, const char *v, char *err, size_t cap);
int    table_hold(int id, int on);
int    table_label(int id, const char *label);
int    table_del(int id);
void   table_clear(void);
char  *table_json(size_t *len);

/* ---- main.c ---- */
size_t json_str(char *out, size_t cap, const char *s);

/* ---- page.S ---- */
extern const char page_start[], page_end[];
