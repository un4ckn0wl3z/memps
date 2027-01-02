/* What makes trainer.elf out of memps. The page of memps fills in the place `trainer_blob` in a finished
 * file: lines, each a kind and then a form as the API takes it.
 *
 *     info title_id=...&name=...&module=...&version=...&game=...&note=...&menu=1
 *     sig / value / patch / cheat   what is sent to /api/table/sig, /api/table/import, /api/patch/import and
 *                                   /api/cheats/add
 *
 *     places / place              /api/places/recipe and /api/places/save: how to save places, and some to begin with
 *
 * Here they are sent when the game has started. All of it is off then, and nothing is kept on the disk. */
#include "app.h"
#include "trainer.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if TRAINER
extern const unsigned char trainer_blob[]; /* a mark of 20 bytes, the length in 4, and the text */
#define ROOM  (256 * 1024)
#define ITEMS 512
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char *text, title[12], module[40] = "eboot.bin", name[64], version[17], game[340], note[1300];
static struct { const char *line; int id; char v[200]; } item[ITEMS]; /* values: which row it is now, and the user's own number */
static int   items;
static trainer_ask ask;
static int   menu;            /* with the menu in the game, which is put there without being asked for */
static atomic_int no_menu;

static int hexed(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
static void field(const char *form, const char *key, char *out, size_t cap) {
    size_t n = strlen(key), o = 0;
    *out = 0;
    for (const char *s = form; s && *s; s = strchr(s, '&') ? strchr(s, '&') + 1 : NULL) {
        if (strncmp(s, key, n) || s[n] != '=') continue;
        for (s += n + 1; *s && *s != '&' && o + 1 < cap; s++) {
            if (*s == '%' && hexed(s[1]) >= 0 && hexed(s[2]) >= 0) { out[o++] = (char)(hexed(s[1]) << 4 | hexed(s[2])); s += 2; }
            else out[o++] = *s == '+' ? ' ' : *s;
        }
        break;
    }
    out[o] = 0;
}

static char *send_form(const char *path, const char *form, int *status) { char *b = ask(NULL, 1, path, form, status); if (b && *status != 200) app_log("trainer: %s: %s", path, b); return b; }
static int send_line(const char *path, const char *form) { int s = 0; char *b = send_form(path, form, &s); int id = b && s == 200 ? atoi(b) : -1; free(b); return id; }

/* The game that this is for, once its code is there. */
static int wanted(void) {
    int n = 0, pid = 0;
    proc_t *p = sys_procs(&n);
    for (int i = 0; p && i < n && !pid; i++) if (*title ? !strcmp(p[i].title_id, title) : !strcmp(p[i].name, name)) if (mod_base(p[i].pid, module)) pid = p[i].pid;
    free(p);
    return pid;
}

static void fill(int pid) {
    char f[64], is[17];
    snprintf(f, sizeof f, "pid=%d&all=1", pid);
    int s = 0;
    free(send_form("/api/attach", f, &s));
    if (s != 200) return;
    int n = 0, got = 0, had = 0;
    for (const char *l = text; *l; l += strlen(l) + 1) {
        const char *form = strchr(l, ' ');
        if (!form) continue;
        form++;
        if (!strncmp(l, "sig ", 4)) send_line("/api/table/sig", form);
        if (!strncmp(l, "places ", 7)) { size_t n2; char *b = places_json(&n2); had = b && !strstr(b, "\"places\":[]"); free(b); got += send_line("/api/places/recipe", form) >= 0; }
        if (!strncmp(l, "place ", 6) && !had) send_line("/api/places/save", form); /* the user's own ones come first */
        if (!strncmp(l, "cheat ", 6)) got += send_line("/api/cheats/add", form) > 0;
        if (!strncmp(l, "patch ", 6)) got += send_line("/api/patch/import", form) > 0;
        if (strncmp(l, "value ", 6) || n == ITEMS) continue;
        int id = send_line("/api/table/import", form);
        got += id > 0;
        pthread_mutex_lock(&lock);
        item[n].id = id;
        char v[200];
        snprintf(v, sizeof v, "%s", item[n++].v);
        items = n;
        pthread_mutex_unlock(&lock);
        char err[200];
        if (id > 0 && *v) table_keep(id, 0, v, err, sizeof err);
    }
    snprintf(is, sizeof is, "%s", table_version());
    app_log("trainer: %d things ready, game version %s, made for %s", got, *is ? is : "unknown", *version ? version : "unknown");
    if (*is && *version && strcmp(is, version)) free(send_form("/api/table/anew", "id=0", &s)); /* looks for the places by signatures */
}

/* No page tells how it goes, so the console does. */
static void tell(const char *what, const char *more) {
    char b[300];
    snprintf(b, sizeof b, "%s\n%s", what, more);
    sys_notify(b);
}

/* Once a second. A game that has just started neither asks for the controller nor has any screens yet, so it is
 * tried again. Whoever made this has seen that the picture is right, but only for his version of the game;
 * the code tells which one it is where the number doesn't. */
static void menu_round(int fresh) {
    static int wait, in, tries, done, told;
    int see, m, s;
    char said[200], t[120];
    if (fresh) {
        wait = 10;
        in = tries = done = told = 0;
        atomic_store(&no_menu, 0);
        if (!menu) return;
        const char *is = table_version();
        int same = is && *is && !strcmp(is, version);
        if (!same && cheats_proven()) { same = 1; app_log("trainer: the code is that of version %s", *version ? version : "?"); }
        if (!same) {
            done = 1;
            snprintf(t, sizeof t, "It was made for version %s of the game, this is %s", *version ? version : "?", is && *is ? is : "?");
            app_log("trainer: no menu: %s", t);
            tell("No menu", t);
        } else {
            snprintf(t, sizeof t, "Trainer: %.70s", trainer_game());
            tell(t, "Loading the menu, please wait...");
        }
        return;
    }
    if (!menu || done || atomic_load(&no_menu)) return;
    int is = overlay_is(&see, &m);
    if (is == 2) {
        if (m == 3) {
            done = 1;
            overlay_said(said, sizeof said);
            app_log("trainer: the menu can't be used here");
            tell("No menu in this game", said);
        } else if (m) done = 1; /* ready; that has been said */
        else if (see) free(send_form("/api/overlay/menu", "do=ready", &s));
        else if (++in > 8) { in = 0; wait = 10; free(send_form("/api/overlay/stop", "", &s)); } /* no screens yet: looks for them anew */
    } else if (is == 0) {
        overlay_said(said, sizeof said);
        if (!told && tries && strstr(said, "already")) { told = 1; tell("The menu has to wait", said); }
        if (--wait > 0) return;
        in = 0;
        wait = 10;
        if (++tries <= 30) { free(send_form("/api/overlay/start", "", &s)); return; }
        done = 1;
        app_log("trainer: no menu: this game shows its pictures in another way");
        tell("No menu in this game", "It shows its pictures in another way, or never asked for the controller");
    }
}

static void *follow(void *arg) {
    (void)arg;
    int first = 1;
    for (int pid = 0;; sleep(1)) {
        if (pid && sys_alive(pid)) { menu_round(0); continue; }
        int s;
        if (pid) { app_log("trainer: the game has ended"); free(send_form("/api/attach", "pid=0", &s)); }
        if ((pid = wanted())) { sleep(1); fill(pid); menu_round(1); }
        else if (first && menu) { char t[120]; snprintf(t, sizeof t, "Trainer: %.70s", trainer_game()); tell(t, "Start the game. The menu comes by itself"); }
        first = 0;
    }
    return NULL;
}

static void *leave(void *a) { int s; (void)a; free(send_form("/api/quit", "", &s)); return NULL; }
void trainer_leave(void) { pthread_t t; if (pthread_create(&t, NULL, leave, NULL) == 0) pthread_detach(t); }
int trainer_menu_only(void) {
#ifdef __linux__
    if (getenv("TRAINER_PAGE")) return 0; /* the tests look in by it */
#endif
    uint32_t n;
    memcpy(&n, trainer_blob + 20, 4);
    if (!n || n >= ROOM) return 0;
    char info[4096], m[4];
    const char *t = (const char *)trainer_blob + 24, *end = memchr(t, '\n', n);
    size_t k = end ? (size_t)(end - t) : n;
    snprintf(info, sizeof info, "%.*s", (int)(k < sizeof info ? k : sizeof info - 1), t);
    if (strncmp(info, "info ", 5)) return 0;
    field(info + 5, "menu", m, sizeof m);
    return *m == '1';
}

int trainer_run(trainer_ask how) {
    uint32_t n;
    pthread_t t;
    ask = how;
    memcpy(&n, trainer_blob + 20, 4);
    if (!n || n >= ROOM || !(text = calloc(1, n + 2))) return -1;
    memcpy(text, trainer_blob + 24, n);
    if (!strncmp(text, "info ", 5)) {
        char *end = strchr(text, '\n');
        if (end) *end = 0;
        field(text + 5, "title_id", title, sizeof title);
        field(text + 5, "name", name, sizeof name);
        field(text + 5, "module", module, sizeof module);
        if (!*module) strcpy(module, "eboot.bin");
        field(text + 5, "version", version, sizeof version);
        field(text + 5, "game", game, sizeof game);
        field(text + 5, "note", note, sizeof note);
        char m[4];
        field(text + 5, "menu", m, sizeof m);
        menu = *m == '1';
        if (end) *end = '\n';
    }
    if (!*title && !*name) return -1;
    for (char *c = text; *c; c++) if (*c == '\n') *c = c[1] == '\n' ? ' ' : 0;
    if (pthread_create(&t, NULL, follow, NULL) != 0) return -1;
    pthread_detach(t);
    return 0;
}

void trainer_number(int id, const char *v) {
    pthread_mutex_lock(&lock);
    for (int i = 0; i < items; i++) if (item[i].id == id) snprintf(item[i].v, sizeof item[i].v, "%s", v);
    pthread_mutex_unlock(&lock);
}

void trainer_no_menu(void) { atomic_store(&no_menu, 1); }
const char *trainer_game(void) { return *game ? game : *title ? title : name; }
size_t trainer_json(char *out, size_t cap) {
    char g[700], w[200], o[2700];
    json_str(g, sizeof g, trainer_game());
    json_str(w, sizeof w, *title ? title : name);
    json_str(o, sizeof o, note);
    return (size_t)snprintf(out, cap, "{\"trainer\":true,\"menu\":%s,\"game\":\"%s\",\"wants\":\"%s\",\"made_for\":\"%s\",\"note\":\"%s\",\"version\":\"" APP_VERSION "\"}", menu ? "true" : "false", g, w, version, o);
}
#else
int  trainer_run(trainer_ask how) { (void)how; return 0; }
void trainer_number(int id, const char *v) { (void)id; (void)v; }
void trainer_no_menu(void) {}
void trainer_leave(void) {}
int  trainer_menu_only(void) { return 0; }
const char *trainer_game(void) { return ""; }
size_t trainer_json(char *out, size_t cap) { return (size_t)snprintf(out, cap, "{\"trainer\":false,\"menu\":true,\"version\":\"" APP_VERSION "\"}"); }
#endif
