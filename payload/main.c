/* memps payload: a web page on the console to look for values in a running game's memory,
 * change them, and hold them. Made for one's own console and for games played alone. */
#include "app.h"
#include "mcp.h"
#include "sig.h"
#include "trainer.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define REQ_CAP   (16 * 1024)
#define MAX_CONNS 24
#define NEAR_MAX  0x800 /* bytes to each side */

static atomic_int conns;

/* The process that is being looked at. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static proc_t          game;
static int             paused;

/* ---------- small helpers ---------- */

typedef struct {
    int  fd;
    char method[8];
    char path[1024];
    char query[512];
    char head[REQ_CAP];
    char body[64 * 1024]; /* a value to import, with all its ways */
    int  inside, status;  /* asked by mcp.c: the answer isn't sent, but kept here */
    char *answer;
} req_t;

static int send_all(int fd, const void *p, size_t n) {
    const char *b = p;
    while (n) {
        ssize_t r = send(fd, b, n, MSG_NOSIGNAL);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        b += r;
        n -= (size_t)r;
    }
    return 0;
}

static void reply(req_t *q, int status, const char *type, const void *body, size_t n) {
    char h[512];
    if (q->inside) {
        if (q->answer || !(q->answer = malloc(n + 1))) return;
        memcpy(q->answer, body, n);
        q->answer[n] = 0;
        q->status = status;
        return;
    }
    int m = snprintf(h, sizeof h,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
                     "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n",
                     status, status < 300 ? "OK" : "Error", type, n);
    if (send_all(q->fd, h, (size_t)m) == 0 && strcmp(q->method, "HEAD") != 0) send_all(q->fd, body, n);
}

static void reply_text(req_t *q, int status, const char *s) {
    reply(q, status, "text/plain; charset=utf-8", s, strlen(s));
}

static int header(const char *head, const char *name, char *out, size_t cap) {
    size_t n = strlen(name);
    for (const char *l = strstr(head, "\r\n"); l; l = strstr(l, "\r\n")) {
        l += 2;
        if (strncasecmp(l, name, n) == 0 && l[n] == ':') {
            l += n + 1;
            while (*l == ' ' || *l == '\t') l++;
            size_t k = strcspn(l, "\r\n");
            if (k >= cap) return -1;
            memcpy(out, l, k);
            out[k] = 0;
            return 1;
        }
    }
    *out = 0;
    return 0;
}

static int hexval(int c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* One value out of a=b&c=d, decoded. 1 found, 0 not there, -1 too long. */
static int form(const char *s, const char *name, char *out, size_t cap) {
    size_t n = strlen(name);
    *out = 0;
    while (*s) {
        size_t len = strcspn(s, "&");
        if (len > n && !strncmp(s, name, n) && s[n] == '=') {
            size_t o = 0;
            for (size_t i = n + 1; i < len; i++) {
                int c = (unsigned char)s[i];
                if (c == '+') c = ' ';
                else if (c == '%' && i + 2 < len && hexval(s[i + 1]) >= 0 && hexval(s[i + 2]) >= 0) {
                    c = hexval(s[i + 1]) << 4 | hexval(s[i + 2]);
                    i += 2;
                }
                if (!c || o + 1 >= cap) return -1;
                out[o++] = (char)c;
            }
            out[o] = 0;
            return 1;
        }
        if (len == n + 1 && !strncmp(s, name, n) && s[n] == '=') return 1;
        s += len;
        if (*s) s++;
    }
    return 0;
}

static int only(const char *s, const char *set) { return *s && s[strspn(s, set)] == 0; }

size_t json_str(char *out, size_t cap, const char *s) {
    size_t o = 0;
    for (; *s && o + 8 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c < 0x20) o += (size_t)snprintf(out + o, cap - o, "\\u%04x", c);
        else out[o++] = (char)c;
    }
    out[o] = 0;
    return o;
}

void text_cut(char *out, size_t cap, const char *s) {
    size_t n = strlen(s);
    if (n >= cap) { n = cap - 1; while (n && ((unsigned char)s[n] & 0xc0) == 0x80) n--; }
    memmove(out, s, n);
    out[n] = 0;
}

/* ---------- the API ---------- */

static int form_int(const char *s, const char *name, int none) {
    char b[16];
    return form(s, name, b, sizeof b) == 1 && *b ? atoi(b) : none;
}

static int current(void) {
    pthread_mutex_lock(&lock);
    int pid = game.pid;
    pthread_mutex_unlock(&lock);
    return pid;
}

/* With the lock held. */
static void let_go(void) {
    if (game.pid) app_log(sys_alive(game.pid) ? "%s is let go" : "%s has ended", *game.title_id ? game.title_id : game.name);
    overlay_end();
    record_end();
    calls_end();
    buddy_end();
    find_stop();
    watch_stop();
    cheats_close();
    places_close();
    patch_close();
    ptr_stop();
    scan_reset();
    table_clear();
    if (paused && game.pid && sys_alive(game.pid)) sys_pause(game.pid, 0);
    paused = 0;
    memset(&game, 0, sizeof game);
}

/* With the lock held. Asked again until there is an answer: right after its start a game has no modules yet. */
static const char *code_state(void) {
    static int of, is, wait;
    static const char *const words[] = { "unknown", "readable", "locked" };
    if (of != game.pid) { of = game.pid; is = CODE_UNKNOWN; wait = 0; }
    if (game.pid && !is && wait-- <= 0) { is = mem_code(game.pid); wait = 5; }
    return words[is];
}

static void state(req_t *q) {
    char out[2048], s[900], name[400];
    scan_state(s, sizeof s);
    const char *c = calls_busy() ? "busy" : calls_asked() ? "asked" : ""; /* not with our lock held: letting go waits for it */
    pthread_mutex_lock(&lock);
    json_str(name, sizeof name, game.name);
    int n = snprintf(out, sizeof out, "{\"version\":\"" APP_VERSION "\",\"pid\":%d,\"name\":\"%s\",\"title_id\":\"%s\",\"alive\":%s,\"paused\":%s,\"code\":\"%s\",\"start_anew\":%s,\"calls\":\"%s\",\"recording\":%s,\"scan\":%s}",
                     game.pid, name, game.title_id, game.pid && sys_alive(game.pid) ? "true" : "false", paused ? "true" : "false", code_state(), *game.title_id && watch_spent(game.pid) ? "true" : "false", c, record_busy() ? "true" : "false", s);
    pthread_mutex_unlock(&lock);
    reply(q, 200, "application/json", out, (size_t)n);
}

static void procs(req_t *q) {
    int n = 0, all = form_int(q->query, "all", 0);
    proc_t *p = sys_procs(&n);
    char *out = p ? malloc((size_t)n * 500 + 16) : NULL;
    if (!out) { free(p); reply_text(q, 500, "the console gave no list of what is running"); return; }
    size_t at = 1;
    out[0] = '[';
    for (int i = 0; i < n; i++) {
        if (p[i].system && !all) continue;
        char name[400];
        json_str(name, sizeof name, p[i].name);
        at += (size_t)sprintf(out + at, "%s{\"pid\":%d,\"name\":\"%s\",\"title_id\":\"%s\",\"system\":%s,\"size\":%llu}", at > 1 ? "," : "", p[i].pid, name, p[i].title_id, p[i].system ? "true" : "false", (unsigned long long)p[i].resident);
    }
    out[at++] = ']';
    reply(q, 200, "application/json", out, at);
    free(out);
    free(p);
}

static void attach(req_t *q) {
    int pid = form_int(q->body, "pid", 0), all = form_int(q->body, "all", 0), n = 0, found = 0;
    proc_t *p = pid > 0 ? sys_procs(&n) : NULL;
    pthread_mutex_lock(&lock);
    if (pid == 0) { let_go(); found = 1; }
    for (int i = 0; i < n; i++) if (p[i].pid == pid && (all || !p[i].system)) {
        let_go();
        char v[17];
        game = p[i];
        found = 1;
        sys_version(game.title_id, v);
        table_open(pid, game.title_id, game.name, v);
        patch_open(pid, game.title_id, game.name);
        cheats_open(pid, game.title_id, game.name, v);
        places_open(pid, game.title_id, game.name, v);
        app_log("looking at %s %s (%d)", game.title_id, game.name, pid);
    }
    pthread_mutex_unlock(&lock);
    free(p);
    if (found) reply_text(q, 200, "ok"); else reply_text(q, 404, "it isn't running any more");
}

static void do_pause(req_t *q) {
    int on = form_int(q->body, "on", 0), rc = -1;
    pthread_mutex_lock(&lock);
    if (game.pid && sys_alive(game.pid) && (rc = sys_pause(game.pid, on)) == 0) paused = on;
    pthread_mutex_unlock(&lock);
    if (rc == 0) reply_text(q, 200, "ok"); else reply_text(q, 409, "the game could not be paused");
}

static void do_scan(req_t *q) {
    char type[8], op[12], v[512], v2[64], err[200] = "bad request";
    int t, o = -1, rc = -1;
    if (form(q->body, "type", type, sizeof type) < 0 || form(q->body, "op", op, sizeof op) != 1 || form(q->body, "v", v, sizeof v) < 0 || form(q->body, "v2", v2, sizeof v2) < 0) { reply_text(q, 400, "that is too long"); return; }
    for (int i = 0; i < OP_COUNT; i++) if (!strcmp(op, OP_NAMES[i])) o = i;
    pthread_mutex_lock(&lock);
    int pid = game.pid, stopped = paused;
    pthread_mutex_unlock(&lock);
    int hold = form_int(q->body, "pause", 0) && !stopped; /* paused by hand stays paused */
    if (!pid) snprintf(err, sizeof err, "choose a game first");
    else if (o >= 0 && form_int(q->body, "first", 0)) { if ((t = strcmp(type, "all") ? type_of(type) : T_ALL) >= 0) rc = scan_start(pid, t, o, v, v2, form_int(q->body, "aligned", 1), hold, err, sizeof err); }
    else if (o >= 0) rc = scan_next(o, v, v2, form_int(q->body, "since", 0), hold, err, sizeof err);
    if (rc == 0) reply_text(q, 200, "ok"); else reply_text(q, 400, err);
}

static int place(const req_t *q, const char *from, const char *name, uint64_t *a);
static void results(req_t *q) {
    char f[24] = "";
    int n = form_int(q->query, "n", 50);
    form(q->query, "from", f, sizeof f);
    size_t len;
    uint64_t lo = 0, hi = 0;
    char t[4];
    if (form(q->query, "hi", t, sizeof t) && (place(q, q->query, "hi", &hi) || (form(q->query, "lo", t, sizeof t) && place(q, q->query, "lo", &lo)))) { reply_text(q, 400, "that isn't an address"); return; }
    char *b = scan_results(strtoull(f, NULL, 10), n < 1 ? 1 : n > 200 ? 200 : n, lo, hi, &len);
    if (b) reply(q, 200, "application/json", b, len); else reply_text(q, 500, "out of memory");
    free(b);
}

/* One signature from another user's file; the values that need it come after it. */
static void import_sig(req_t *q) {
    char at[72] = "", bytes[SIG_LONG * 3] = "";
    sign_t s;
    uint64_t a;
    path_t w;
    memset(&s, 0, sizeof s);
    int disp = form_int(q->body, "disp", 0), end = form_int(q->body, "end", 0), add = form_int(q->body, "add", 0);
    int ok = current() && form(q->body, "at", at, sizeof at) == 1 && form(q->body, "bytes", bytes, sizeof bytes) == 1 && form(q->body, "version", s.ver, sizeof s.ver) >= 0 && addr_parse(at, &a, &w) == 2 && !w.n && disp > 0 && disp < end && end <= SIG_LONG && add >= 0 && add < 0x1000;
    for (const char *c = s.ver; *c; c++) ok &= (*c >= '0' && *c <= '9') || *c == '.';
    if (ok) { memcpy(s.mod, w.mod, sizeof s.mod); s.off = w.base; s.add = add; s.disp = (uint8_t)disp; s.end = (uint8_t)end; ok = sig_parse(bytes, &s) == 0; }
    if (!ok) { reply_text(q, 400, "this signature can't be read"); return; }
    sig_add(&s);
    if (form_int(q->body, "last", 0)) sig_store();
    reply_text(q, 200, "ok");
}

/* One value from another user's file. Answers with its id, or 0 when it was there already. */
static void import(req_t *q) {
    char type[8], label[64], v[300], ver[17], *ways = malloc(sizeof q->body);
    path_t *p = calloc(PATHS, sizeof *p);
    int t = -1, n = 0, bad = 0, id = -1;
    if (ways && p && form(q->body, "type", type, sizeof type) == 1 && (t = type_of(type)) >= 0 && form(q->body, "name", label, sizeof label) >= 0
        && form(q->body, "value", v, sizeof v) >= 0 && form(q->body, "version", ver, sizeof ver) >= 0 && form(q->body, "ways", ways, sizeof q->body) == 1) {
        char *rest = ways, *one;
        while ((one = strsep(&rest, "\n"))) {
            uint64_t a;
            if (!*one) continue;
            if (n == PATHS || strlen(one) > 200 || addr_parse(one, &a, &p[n]) != 2) { bad = 1; break; }
            n++;
        }
    } else bad = 1;
    char out[16];
    if (bad || !n) reply_text(q, 400, "this value can't be read");
    else if (!current()) reply_text(q, 409, "choose a game first");
    else if ((id = table_import(current(), p, n, t, form_int(q->body, "len", 1), label, v, ver, form_int(q->body, "like", 0), form_int(q->body, "shift", 0))) < 0) reply_text(q, 400, "the list is full, or the length is wrong");
    else { snprintf(out, sizeof out, "%d", id); reply_text(q, 200, out); }
    free(ways);
    free(p);
}

static void table(req_t *q, const char *what) {
    char s[512], type[8], err[200] = "it isn't in the list any more";
    int id = form_int(q->body, "id", 0), rc = -1, t;
    uint64_t a;
    pthread_mutex_lock(&lock);
    int stopped = paused;
    pthread_mutex_unlock(&lock);
    if (!strcmp(what, "add")) {
        snprintf(err, sizeof err, "there is no data that can be changed at this address");
        if (form(q->body, "type", type, sizeof type) == 1 && (t = type_of(type)) >= 0 && form(q->body, "label", s, 64) >= 0 && current()) {
            char text[300];
            path_t way;
            int k = form(q->body, "a", text, sizeof text) == 1 ? addr_parse(text, &a, &way) : -1;
            if (k == 1) rc = table_add(current(), a, t, form_int(q->body, "len", 1), s) > 0 ? 0 : -1;
            else if (k == 2 && !mod_base(current(), way.mod)) snprintf(err, sizeof err, "no module called %.39s is loaded", way.mod);
            else if (k == 2) { rc = table_add_path(current(), &way, t, form_int(q->body, "len", 1), s) > 0 ? 0 : -1; snprintf(err, sizeof err, "the list is full"); }
            else snprintf(err, sizeof err, "not an address; write it like 2A3F0010, eboot.bin+1A2B30 or [[eboot.bin+1A2B30]+18]+4C");
        }
    } else if (!strcmp(what, "near")) {
        snprintf(err, sizeof err, "there is no data that can be changed at this place");
        int d = form_int(q->body, "d", 0);
        if (form(q->body, "type", type, sizeof type) == 1 && (t = type_of(type)) >= 0 && form(q->body, "label", s, 64) >= 0 && abs(d) <= NEAR_MAX) rc = table_near(id, d, t, form_int(q->body, "len", 1), s) > 0 ? 0 : -1;
    } else if (!strcmp(what, "save")) rc = table_save(id, form_int(q->body, "pause", 0) && !stopped, err, sizeof err);
    else if (!strcmp(what, "same")) rc = table_same(id, form_int(q->body, "now", 0), form_int(q->body, "pause", 0) && !stopped, err, sizeof err) < 0 ? -1 : 0;
    else if (!strcmp(what, "trim")) rc = table_trim(id, form_int(q->body, "pause", 0) && !stopped, err, sizeof err);
    else if (!strcmp(what, "check")) rc = table_check(id, err, sizeof err);
    else if (!strcmp(what, "seen")) rc = table_seen(id, err, sizeof err);
    else if (!strcmp(what, "anew")) rc = table_anew(id, err, sizeof err);
    else if (!strcmp(what, "stop")) { ptr_cancel(); rc = 0; }
    else if (!strcmp(what, "holdsaved")) { snprintf(err, sizeof err, "none of the saved values is there yet; go on in the game a little"); rc = table_hold_saved() < 0 ? -1 : 0; }
    else if (form(q->body, "v", s, sizeof s) < 0) snprintf(err, sizeof err, "that is too long");
    else if (!strcmp(what, "set")) rc = table_set(id, s, err, sizeof err);
    else if (!strcmp(what, "keep")) { rc = table_keep(id, form_int(q->body, "on", 0), s, err, sizeof err); if (rc == 0 && *s) trainer_number(id, s); }
    else if (!strcmp(what, "hold")) { snprintf(err, sizeof err, "this address can't be held"); rc = table_hold(id, atoi(s)); }
    else if (!strcmp(what, "label")) rc = table_label(id, s);
    else if (!strcmp(what, "del")) rc = table_del(id);
    if (rc == 0) reply_text(q, 200, "ok"); else reply_text(q, 400, err);
}

/* 256 bytes around an address, from 64 before it on; or n from the address on. -- where nothing is. */
static void memory(req_t *q) {
    uint64_t a;
    int pid = current();
    char text[300], st[72];
    path_t way;
    int k = pid && form(q->query, "a", text, sizeof text) == 1 ? addr_parse(text, &a, &way) : -1;
    if (k < 0) { reply_text(q, 400, "not an address; write it like 2A3F0010, eboot.bin+1A2B30 or [[eboot.bin+1A2B30]+18]+4C"); return; }
    if (k == 2 && !mod_base(pid, way.mod)) { snprintf(text, sizeof text, "no module called %.39s is loaded", way.mod); reply_text(q, 404, text); return; }
    if (k == 2 && !(a = ptr_walk(pid, &way))) { reply_text(q, 404, "it leads nowhere now"); return; }
    uint64_t t = a;
    mod_text(pid, t, st, sizeof st);
    int n = form_int(q->query, "n", 0);
    if (n < 0 || n > 4096) { reply_text(q, 400, "at most 4096 bytes at once"); return; }
    if (!n) { a = (a > 64 ? a - 64 : 0) & ~15ull; n = 256; }
    char out[4096 * 2 + 240];
    int at = snprintf(out, sizeof out, "{\"a\":\"%llx\",\"t\":\"%llx\",\"s\":\"%s\",\"b\":\"", (unsigned long long)a, (unsigned long long)t, st), any = 0;
    for (int i = 0, m; i < n; i += m) { /* up to the next multiple of 16 */
        uint8_t b[16];
        m = 16 - (int)((a + (uint64_t)i) & 15);
        if (m > n - i) m = n - i;
        int ok = mem_ok(pid, a + (uint64_t)i, (size_t)m, 0) && sys_read(pid, a + (uint64_t)i, b, (size_t)m) == (size_t)m;
        any |= ok;
        for (int k = 0; k < m; k++) at += ok ? sprintf(out + at, "%02x", b[k]) : sprintf(out + at, "--");
    }
    at += sprintf(out + at, "\"}");
    if (any) reply(q, 200, "application/json", out, (size_t)at); else reply_text(q, 404, "there is no data at this address");
}

static void code(req_t *q) {
    uint64_t a = 0;
    int pid = current(), k = 0;
    char text[300] = "";
    path_t way;
    const char *err = "choose a game first";
    if (form(q->query, "a", text, sizeof text) == 1 && *text) {
        k = addr_parse(text, &a, &way);
        if (k < 0) { reply_text(q, 400, "not an address; write it like eboot.bin+1A2B30"); return; }
        if (k == 2 && pid && !(a = ptr_walk(pid, &way))) { reply_text(q, 404, "it leads nowhere now"); return; }
    }
    size_t n;
    char *b = pid ? code_json(pid, a, form_int(q->query, "n", 40), form_int(q->query, "before", 0), &n, &err) : NULL;
    if (b) reply(q, 200, "application/json", b, n); else reply_text(q, 404, err);
    free(b);
}

/* The address in the field `name`, in any way of writing it. */
static int place(const req_t *q, const char *from, const char *name, uint64_t *a) {
    char text[300];
    path_t way;
    int pid = current(), k = pid && form(from, name, text, sizeof text) == 1 ? addr_parse(text, a, &way) : -1;
    (void)q;
    if (k == 2) *a = ptr_walk(pid, &way);
    return k > 0 && *a ? 0 : -1;
}

static void code_find(req_t *q) {
    char kind[8] = "", v[256] = "", with[16] = "";
    const char *err = "choose a game first";
    int pid = current(), rc = -1;
    uint64_t a = 0;
    if (form(q->body, "kind", kind, sizeof kind) < 0 || form(q->body, "v", v, sizeof v) < 0 || form(q->body, "with", with, sizeof with) < 0) err = "that is too long";
    else if (pid && !strcmp(kind, "refs")) { err = "that isn't an address"; if (place(q, q->body, "v", &a) == 0) rc = find_refs(pid, a, form_int(q->body, "span", 1), &err); }
    else if (pid) rc = !strcmp(kind, "bytes") ? find_bytes(pid, v, &err) : find_field(pid, v, form_int(q->body, "access", 0), form_int(q->body, "size", 0), with, form_int(q->body, "within", 0x100), form_int(q->body, "same", 0), form_int(q->body, "both", 0), &err);
    if (rc == 0) reply_text(q, 200, "ok"); else reply_text(q, 400, err);
}

static void patch(req_t *q, const char *what) {
    char err[200] = "that isn't an address", how[16] = "", name[192] = "", bytes[200] = "", at[72] = "", was[140] = "", out[16];
    uint64_t a = 0, to = 0;
    int rc = -1, id = form_int(q->body, "id", 0);
    if (form(q->body, "how", how, sizeof how) < 0 || form(q->body, "name", name, sizeof name) < 0 || form(q->body, "bytes", bytes, sizeof bytes) < 0 || form(q->body, "at", at, sizeof at) < 0 || form(q->body, "was", was, sizeof was) < 0) snprintf(err, sizeof err, "that is too long");
    else if (watch_busy() && strcmp(what, "import")) snprintf(err, sizeof err, "wait until memps has found out who writes to the value");
    else if (!strcmp(what, "code")) { if (place(q, q->body, "a", &a) == 0) rc = patch_code(a, how, bytes, name, !form_int(q->body, "off", 0), err, sizeof err); }
    else if (!strcmp(what, "pointer")) { if (place(q, q->body, "a", &a) == 0 && (*how || place(q, q->body, "to", &to) == 0)) rc = patch_pointer(a, to, how, name, err, sizeof err); }
    else if (!strcmp(what, "on")) rc = patch_on(id, form_int(q->body, "v", 0), err, sizeof err);
    else if (!strcmp(what, "del")) rc = patch_del(id, err, sizeof err);
    else if (!strcmp(what, "name")) rc = patch_name(id, name, err, sizeof err);
    else if (!strcmp(what, "edit")) rc = patch_edit(id, bytes, err, sizeof err);
    else if (!strcmp(what, "import")) {
        char *parts = malloc(8192);
        if (parts && form(q->body, "parts", parts, 8192) >= 0) rc = patch_import(!strcmp(how, "pointer"), at, was, bytes, parts, name, err, sizeof err); else snprintf(err, sizeof err, "that is too long");
        free(parts);
    } else if (!strcmp(what, "hook")) {
        enum { ROOM = 18000 };
        char *plan = form_int(q->body, "plan", 0) ? calloc(1, ROOM) : NULL, text[4096] = "";
        if (form(q->body, "code", text, sizeof text) < 0) snprintf(err, sizeof err, "that is too long");
        else if (place(q, q->body, "a", &a) == 0) rc = patch_hook(a, how, bytes, text, form_int(q->body, "keep", 0), form_int(q->body, "raw", 0), name, !form_int(q->body, "off", 0), plan, ROOM, err, sizeof err);
        if (plan && rc == 0) { reply_text(q, 200, plan); free(plan); return; }
        free(plan);
    }
    if (rc < 0) reply_text(q, 400, err); else { snprintf(out, sizeof out, "%d", rc); reply_text(q, 200, out); }
}

/* Which code changes a kept value. */
static void buddy(req_t *q, const char *what) {
    char err[400] = "not found", code[900], f[24], how[16], label[80];
    int rc = -1, i = form_int(q->body, "i", -1), w = -1;
    uint64_t a = 0;
    if (form(q->body, "f", f, sizeof f) < 0) *f = 0;
    if (form(q->body, "how", how, sizeof how) < 0) *how = 0;
    a = strtoull(f, NULL, 16);
    if (!strcmp(what, "start")) rc = buddy_start(current(), form_int(q->body, "id", 0), err, sizeof err);
    else if (!strcmp(what, "stop")) { buddy_cancel(); rc = 0; }
    else if (!strcmp(what, "watch")) { /* only the user: it puts a jump into the game */
        char when[40], s[72];
        if (buddy_watch(i, a, when, sizeof when)) snprintf(err, sizeof err, "the object isn't there just now, or this function doesn't get it");
        else if (watch_busy()) snprintf(err, sizeof err, "wait until memps has found out who writes to the value");
        else { mod_text(current(), a, s, sizeof s); rc = calls_start(current(), a, s, when, "", form_int(q->body, "seconds", 30), "What it is told for this one", 1, err, sizeof err); }
    } else if (!strcmp(what, "hook")) {
        static const char *const hows[] = { "always", "below", "above", "lower" };
        for (int k = 0; k < 4; k++) if (!strcmp(how, hows[k])) w = k;
        if (buddy_hook(i, a, w, code, sizeof code, &a, label, sizeof label, err, sizeof err) == 0) {
            if (form_int(q->body, "plan", 0)) { reply_text(q, 200, code); return; }
            char own[80];
            if (form(q->body, "name", own, sizeof own) > 0 && *own) snprintf(label, sizeof label, "%s", own);
            rc = patch_hook(a, "asm", "", code, 0, 1, label, 0, NULL, 0, err, sizeof err);
        }
    }
    if (rc < 0) reply_text(q, 400, err); else { snprintf(f, sizeof f, "%d", rc); reply_text(q, 200, f); }
}

static void cheats(req_t *q, const char *what) {
    static const struct { const char *k; size_t cap; } K[] = { { "file", 400 }, { "made", 40 }, { "title", 40 }, { "module", 80 }, { "name", 1200 }, { "note", 4000 }, { "needs", 1200 }, { "button", 4 } };
    char err[320] = "that is too long", id[16];
    int rc = -1;
    if (!strcmp(what, "on")) rc = cheats_on(form_int(q->body, "id", 0), form_int(q->body, "v", 0), err, sizeof err);
    else if (!strcmp(what, "del")) { char f[400]; if (form(q->body, "file", f, sizeof f) >= 0) rc = cheats_del(f, err, sizeof err); }
    else if (!strcmp(what, "add")) {
        char *b = malloc(8 * 4000 + sizeof q->body), *lines = b ? b + 8 * 4000 : NULL;
        const char *v[8];
        int ok = b != NULL;
        for (int i = 0; ok && i < 8; i++) { ok = form(q->body, K[i].k, b + i * 4000, K[i].cap) >= 0; v[i] = b + i * 4000; }
        if (ok && form(q->body, "lines", lines, sizeof q->body) >= 0) rc = cheats_add(v, lines, form_int(q->body, "last", 1), err, sizeof err);
        free(b);
    } else if (!strcmp(what, "sources")) {
        char *b = malloc(4097);
        snprintf(err, sizeof err, "that isn't a list of repositories, or it can't be saved");
        if (b && form(q->body, "list", b, 4097) >= 0) rc = cheats_sources_set(form_int(q->body, "usual", 0) ? NULL : b);
        free(b);
    } else snprintf(err, sizeof err, "not found");
    snprintf(id, sizeof id, "%d", rc);
    if (rc >= 0) reply_text(q, 200, strcmp(what, "add") ? "ok" : id); else reply_text(q, 400, err);
}

static void calls(req_t *q, const char *what) {
    char at[300] = "", when[120] = "", also[300] = "", name[200] = "", err[200] = "that isn't an address";
    uint64_t a = 0;
    int rc = 0;
    if (!strcmp(what, "stop")) calls_stop();
    else if (!strcmp(what, "no")) calls_no();
    else if (form(q->body, "a", at, sizeof at) < 0 || form(q->body, "when", when, sizeof when) < 0 || form(q->body, "also", also, sizeof also) < 0 || form(q->body, "name", name, sizeof name) < 0) { snprintf(err, sizeof err, "that is too long"); rc = -1; }
    else if (watch_busy()) { snprintf(err, sizeof err, "wait until memps has found out who writes to the value"); rc = -1; }
    else if ((rc = place(q, q->body, "a", &a)) == 0) rc = calls_start(current(), a, at, when, also, form_int(q->body, "seconds", 30), name, !strcmp(what, "start"), err, sizeof err);
    if (rc == 0) reply_text(q, 200, !strcmp(what, "ask") ? "It is on memps' page now, under Calls. Tell the user to save, to open the game's pause menu, to press Start on that page, and then to do it in the game. Read it with logged_calls." : "ok"); else reply_text(q, 400, err);
}

static void places(req_t *q, const char *what) {
    char err[200] = "that is too long", name[200] = "", way[300] = "", ver[17] = "", *code = calloc(1, 8192);
    int id = form_int(q->body, "id", 0), rc = -1;
    if (!code || form(q->body, "name", name, sizeof name) < 0 || form(q->body, "way", way, sizeof way) < 0 || form(q->body, "code", code, 8192) < 0 || form(q->body, "version", ver, sizeof ver) < 0) {}
    else if (!strcmp(what, "save")) { char *b = code; rc = places_save(name, form(q->body, "bytes", b, 8192) == 1 ? b : NULL, err, sizeof err); }
    else if (!strcmp(what, "go") || !strcmp(what, "back")) rc = *what == 'g' && !id ? (snprintf(err, sizeof err, "which one?"), -1) : places_go(*what == 'g' ? id : 0, err, sizeof err);
    else if (!strcmp(what, "name")) { snprintf(err, sizeof err, "this place isn't there any more, or the name is empty"); rc = places_name(id, name); }
    else if (!strcmp(what, "del")) { snprintf(err, sizeof err, "this place isn't there any more"); rc = places_del(id); }
    else if (!strcmp(what, "use")) { snprintf(err, sizeof err, "there is nothing to use"); rc = places_use(); }
    else if (!strcmp(what, "forget")) { places_forget(); rc = 0; }
    else if (!strcmp(what, "no")) { places_no(); rc = 0; }
    else if (!strcmp(what, "from")) { /* three numbers, of which the row is the first, second or third */
        uint64_t a;
        path_t w;
        int saved = 0, k = form_int(q->body, "which", 0) * 4;
        snprintf(err, sizeof err, "save this value first, so that memps finds it again");
        if (k < 0 || k > 8) k = 0;
        if (table_where(id, &a, &w, &saved) == 0 && saved) {
            if (w.n) w.off[w.n - 1] -= k; else w.base -= (uint64_t)k;
            path_text(&w, way, sizeof way);
            rc = places_recipe(way, 12, "", 0, 0, -1, 0, "", NULL, 0, NULL, err, sizeof err);
        }
    } else if (!strcmp(what, "recipe") || !strcmp(what, "ask")) {
        char *spots = calloc(1, sizeof q->body);
        if (spots) form(q->body, "spots", spots, sizeof q->body);
        rc = places_recipe(way, form_int(q->body, "size", 0), code, form_int(q->body, "raw", 0), form_int(q->body, "xyz", -1), form_int(q->body, "grid", -1), form_int(q->body, "cell", 0), name, *ver ? ver : NULL, *what == 'a', spots, err, sizeof err);
        free(spots);
    }
    else snprintf(err, sizeof err, "not found");
    free(code);
    if (rc >= 0) reply_text(q, 200, !strcmp(what, "ask") ? "It is on memps' page now, under Places. Tell the user to save the game, to look at it there and to press Use it. Then he can save places and go back to them there, or in the menu over the game." : "ok"); else reply_text(q, 400, err);
}

static void record(req_t *q, const char *what) {
    char *v = malloc(4096), err[200] = "that is too long";
    size_t n;
    int rc = -1;
    if (!strcmp(what, "stop")) { record_stop(); rc = 0; }
    else if (!strcmp(what, "mark")) { snprintf(err, sizeof err, "nothing is being recorded now, or there are too many marks"); if (v && form(q->body, "text", v, 40) >= 0) rc = record_mark(v); }
    else if (!current()) snprintf(err, sizeof err, "choose a game first");
    else if (v && form(q->body, "values", v, 4096) >= 0) {
        if (!strcmp(what, "once")) {
            char *b = record_once(current(), v, &n, err, sizeof err);
            if (b) { reply(q, 200, "application/json", b, n); free(b); free(v); return; }
        } else rc = record_start(current(), v, form_int(q->body, "rate", 10), form_int(q->body, "seconds", 60), err, sizeof err);
    }
    free(v);
    if (rc == 0) reply_text(q, 200, "ok"); else reply_text(q, 400, err);
}

static void watch(req_t *q) {
    uint64_t a = 0;
    path_t way;
    const char *err = "there is no value at this place now";
    int pid = current(), len = form_int(q->body, "len", 4), saved, rc = -1;
    pthread_mutex_lock(&lock);
    int stopped = paused;
    pthread_mutex_unlock(&lock);
    if (stopped) err = "let the game run first";
    else if (calls_busy()) err = "memps is writing down calls just now. Stop that first";
    else if (pid && table_where(form_int(q->body, "id", 0), &a, &way, &saved) == 0 && a) rc = watch_start(pid, a, len < 1 ? 1 : len, &err);
    if (rc == 0) reply_text(q, 200, "ok"); else reply_text(q, 400, err);
}

/* What lies before and after a value: raw bytes, and which of them are pointers. The page
 * makes the table, since it is the one that remembers how things were. */
static void nearby(req_t *q) {
    char text[300], way_s[160] = "", st[72];
    uint64_t base = 0;
    path_t way;
    int pid = current(), id = form_int(q->query, "id", 0), saved = 0, before = form_int(q->query, "before", 64), after = form_int(q->query, "after", 256);
    if (before < 0 || after < 1 || before > NEAR_MAX || after > NEAR_MAX) { reply_text(q, 400, "at most 800 (hex) to each side"); return; }
    if (id) {
        if (table_where(id, &base, &way, &saved) != 0) { reply_text(q, 404, "it isn't in the list any more"); return; }
        if (saved) path_text(&way, way_s, sizeof way_s);
    } else {
        int k = pid && form(q->query, "a", text, sizeof text) == 1 ? addr_parse(text, &base, &way) : -1;
        if (k < 0) { reply_text(q, 400, "not an address"); return; }
        if (k == 2) { base = ptr_walk(pid, &way); path_text(&way, way_s, sizeof way_s); }
    }
    if (!pid || base < (uint64_t)before) { reply_text(q, 404, "there is nothing at this place now"); return; }
    if (!*way_s && mod_text(pid, base, st, sizeof st)) snprintf(way_s, sizeof way_s, "%s", st);
    uint64_t from = base - (uint64_t)before;
    int n = before + after;
    uint8_t *b = calloc(1, (size_t)n), *ok = calloc(1, (size_t)n);
    char *out = malloc((size_t)n * 3 + 400);
    size_t at = 0;
    if (b && ok && out) {
        int any = 0;
        for (int i = 0; i < n;) { /* areas begin and end with pages, so pieces of 256 never lie half in one */
            int k = (int)(256 - ((from + (uint64_t)i) & 255));
            if (k > n - i) k = n - i;
            if (mem_ok(pid, from + (uint64_t)i, (size_t)k, 0) && sys_read(pid, from + (uint64_t)i, b + i, (size_t)k) == (size_t)k) { memset(ok + i, 1, (size_t)k); any = 1; }
            i += k;
        }
        at = (size_t)sprintf(out, "{\"base\":\"%llx\",\"before\":%d,\"way\":\"%s\",\"saved\":%s,\"b\":\"", (unsigned long long)base, before, way_s, saved ? "true" : "false");
        for (int i = 0; i < n; i++) at += ok[i] ? (size_t)sprintf(out + at, "%02x", b[i]) : (size_t)sprintf(out + at, "--");
        at += (size_t)sprintf(out + at, "\",\"p\":[");
        int first = 1;
        for (int i = (int)(-from & 7); i + 8 <= n; i += 8) {
            uint64_t v;
            memcpy(&v, b + i, 8);
            if (ok[i] && ok[i + 7] && v > 0xffff && mem_ok(pid, v, 8, 0)) { at += (size_t)sprintf(out + at, "%s%d", first ? "" : ",", i - before); first = 0; }
        }
        at += (size_t)sprintf(out + at, "]}");
        if (any) reply(q, 200, "application/json", out, at); else reply_text(q, 404, "there is nothing at this place now");
    } else reply_text(q, 500, "out of memory");
    free(b); free(ok); free(out);
}

static void quit(req_t *q) {
    pthread_mutex_lock(&lock);
    let_go();
    app_log("stopped by request");
    reply_text(q, 200, "bye");
    shutdown(q->fd, SHUT_RDWR);
    close(q->fd);
    sys_write_end();
    _exit(0);
}

/* ---------- requests ---------- */

/* Only an IP address or localhost: a web site that points its own name at the
 * console (DNS rebinding) is turned away. */
static int host_ok(const char *head) {
    char h[128];
    if (header(head, "Host", h, sizeof h) != 1) return 0;
    h[strcspn(h, ":")] = 0;
    return !strcmp(h, "localhost") || only(h, "0123456789.");
}

static int read_request(req_t *q) {
    size_t n = 0;
    char *end;
    for (;;) {
        ssize_t r = recv(q->fd, q->head + n, sizeof q->head - 1 - n, 0);
        if (r <= 0) return -1;
        n += (size_t)r;
        q->head[n] = 0;
        if ((end = strstr(q->head, "\r\n\r\n"))) break;
        if (n + 1 >= sizeof q->head) return -1;
    }
    size_t body_at = (size_t)(end + 4 - q->head), have = n - body_at;
    char len[24];
    char target[1536];
    if (sscanf(q->head, "%7s %1535s", q->method, target) != 2) return -1;
    char *qm = strchr(target, '?');
    if (qm) *qm++ = 0;
    if (strlen(target) >= sizeof q->path || (qm && strlen(qm) >= sizeof q->query)) return -1;
    strcpy(q->path, target);
    strcpy(q->query, qm ? qm : "");
    size_t want = header(q->head, "Content-Length", len, sizeof len) == 1 ? strtoul(len, NULL, 10) : 0;
    if (want >= sizeof q->body || have > want) return -1;
    memcpy(q->body, q->head + body_at, have);
    while (have < want) {
        ssize_t r = recv(q->fd, q->body + have, want - have, 0);
        if (r <= 0) return -1;
        have += (size_t)r;
    }
    q->body[want] = 0;
    end[2] = 0; /* the head alone from here on */
    return 0;
}

static void route(req_t *q);

static char *from_inside(void *me, int post, const char *path, const char *form, int *status) {
    (void)me;
    req_t *q = calloc(1, sizeof *q);
    if (!q || strlen(form) >= (post ? sizeof q->body : sizeof q->query)) { free(q); *status = 400; return strdup("that is too long"); }
    q->fd = -1;
    q->inside = 1;
    strcpy(q->method, post ? "POST" : "GET");
    snprintf(q->path, sizeof q->path, "%s", path);
    strcpy(post ? q->body : q->query, form);
    snprintf(q->head, sizeof q->head, "x\r\nHost: localhost\r\nX-Memps: 1\r\n");
    route(q);
    char *b = q->answer;
    *status = q->status;
    free(q);
    return b;
}

/* A web site could send a request here, too, but not as JSON without being asked for leave first, which
 * nobody gives it; and it would have to say where it comes from. */
static void mcp(req_t *q) {
    char type[80], origin[128], host[128];
    if (header(q->head, "Content-Type", type, sizeof type) != 1 || strncasecmp(type, "application/json", 16) != 0) { reply_text(q, 415, "send JSON"); return; }
    if (header(q->head, "Origin", origin, sizeof origin) != 0 && (header(q->head, "Host", host, sizeof host) != 1 || strncmp(origin, "http://", 7) != 0 || strcmp(origin + 7, host) != 0)) { reply_text(q, 403, "not from another web site"); return; }
    static atomic_int told;
    if (!atomic_exchange(&told, 1)) app_log("mcp: an AI has connected; it can read and propose, not change the game");
    char *b = mcp_answer(q->body, from_inside, NULL);
    if (b) reply(q, 200, "application/json", b, strlen(b)); else reply(q, 202, "application/json", "", 0);
    free(b);
}

static int overlay_go(char *err, size_t cap) {
    char t[100];
    const char *v = table_version();
    pthread_mutex_lock(&lock);
    int pid = game.pid;
    snprintf(t, sizeof t, "%.70s  %s", TRAINER ? trainer_game() : *game.title_id ? game.title_id : game.name, v ? v : "");
    pthread_mutex_unlock(&lock);
    return overlay_start(pid, t, err, cap);
}

static void route(req_t *q) {
    int get = !strcmp(q->method, "GET") || !strcmp(q->method, "HEAD"), post = !strcmp(q->method, "POST");
    const char *p = q->path;
    if (!host_ok(q->head)) { reply_text(q, 403, "open this page by the console's IP address"); return; }
    if (TRAINER && !q->inside) { /* only what its page needs */
        static const char *const ok[] = { "/", "/api/trainer", "/api/state", "/api/table", "/api/patches", "/api/cheats", "/api/cheats/on", "/api/log", "/api/patch/on", "/api/table/keep", "/api/quit", "/api/overlay", "/api/overlay/start", "/api/overlay/stop", "/api/overlay/menu", "/api/overlay/picture", "/api/places", "/api/places/save", "/api/places/go", "/api/places/back", "/api/places/name", "/api/places/del" };
        int may = 0;
        for (size_t i = 0; i < sizeof ok / sizeof *ok; i++) may |= !strcmp(p, ok[i]);
        if (trainer_menu_only()) may = post && !strcmp(p, "/api/quit"); /* for a trainer that takes its place */
        if (!may) { reply_text(q, 404, "not found"); return; }
        if (get && !strcmp(p, "/")) p = "/trainer";
    }
    if (get && !strcmp(p, "/")) { reply(q, 200, "text/html; charset=utf-8", page_start, (size_t)(page_end - page_start)); return; }
    if (get && !strcmp(p, "/trainer")) { reply(q, 200, "text/html; charset=utf-8", trainer_page, (size_t)(trainer_page_end - trainer_page)); return; }
    if (get && !strcmp(p, "/trainer.elf") && !TRAINER) { reply(q, 200, "application/octet-stream\r\nContent-Encoding: gzip", trainer_elf, (size_t)(trainer_elf_end - trainer_elf)); return; }
    if (get && !strcmp(p, "/api/trainer")) {
        char b[4096];
        reply(q, 200, "application/json", b, trainer_json(b, sizeof b));
        return;
    }
    if (get && !strcmp(p, "/api/state")) { state(q); return; }
    if (get && !strcmp(p, "/api/procs")) { procs(q); return; }
    if (get && !strcmp(p, "/api/results")) { results(q); return; }
    if (get && !strcmp(p, "/api/mem")) { memory(q); return; }
    if (get && !strncmp(p, "/api/cheats", 11)) {
        size_t n = 0;
        char f[400] = "", *b = NULL;
        if (!p[11] || !strcmp(p + 11, "/all")) b = cheats_json(p[11] != 0, &n);
        else if (!strcmp(p + 11, "/files")) b = cheats_files(&n);
        else if (!strcmp(p + 11, "/sources") && (b = malloc(4096))) n = cheats_sources(b);
        else if (!strcmp(p + 11, "/file") && form(q->query, "name", f, sizeof f) == 1) b = cheats_file(form_int(q->query, "dir", -1), f, &n);
        if (b) reply(q, 200, *f ? "application/octet-stream" : !strcmp(p + 11, "/sources") ? "text/plain; charset=utf-8" : "application/json", b, n); else reply_text(q, 404, "this file can't be read");
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/overlay/picture")) {
        size_t n = 0;
        char *b = overlay_picture(form_int(q->query, "deep", 0), &n);
        if (b) reply(q, 200, "image/bmp", b, n); else reply_text(q, 404, "the game's screens weren't found");
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/places")) {
        size_t len;
        char *b = places_json(&len);
        if (b) reply(q, 200, "application/json", b, len); else reply_text(q, 500, "out of memory");
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/overlay")) {
        size_t n = 0;
        char *b = overlay_json(&n);
        if (b) reply(q, 200, "application/json", b, n); else reply_text(q, 500, "no memory");
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/buddy")) {
        size_t n;
        char *b = buddy_json(&n);
        if (b) reply(q, 200, "application/json", b, n); else reply_text(q, 500, "out of memory");
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/calls")) {
        size_t n;
        char only[24];
        form(q->query, "only", only, sizeof only);
        char *b = calls_json(form_int(q->query, "n", 100), strtoull(only, NULL, 16), &n);
        if (b) reply(q, 200, "application/json", b, n); else reply_text(q, 500, "out of memory");
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/record")) {
        size_t n;
        int most = form_int(q->query, "n", 600);
        char *b = record_json(most < 4 ? 4 : most > 2000 ? 2000 : most, &n);
        if (b) reply(q, 200, "application/json", b, n); else reply_text(q, 500, "out of memory");
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/code")) { code(q); return; }
    if (get && !strcmp(p, "/api/code/found")) {
        size_t n;
        char *b = find_json(form_int(q->query, "from", 0), form_int(q->query, "n", 50), &n);
        if (b) reply(q, 200, "application/json", b, n); else reply_text(q, 500, "out of memory");
        free(b);
        return;
    }
    if (get && (!strcmp(p, "/api/watch") || !strcmp(p, "/api/patches") || !strcmp(p, "/api/functions"))) {
        size_t n = 0;
        uint64_t a = 0;
        const char *err = "out of memory";
        char *b = p[5] == 'w' ? watch_json(&n) : p[5] == 'p' ? patch_json(&n) : place(q, q->query, "a", &a) == 0 ? functions_json(a, &n, &err) : (err = "that isn't an address", NULL);
        if (b) reply(q, 200, "application/json", b, n); else reply_text(q, 404, err);
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/near")) { nearby(q); return; }
    if (get && !strcmp(p, "/api/table")) {
        size_t n;
        char *b = table_json(&n);
        if (b) reply(q, 200, "application/json", b, n);
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/table/ways")) {
        size_t n;
        char *b = table_ways(form_int(q->query, "id", 0), &n);
        if (b) reply(q, 200, "application/json", b, n); else reply_text(q, 500, "out of memory");
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/table/export")) {
        char title[12];
        pthread_mutex_lock(&lock);
        snprintf(title, sizeof title, "%s", game.title_id);
        pthread_mutex_unlock(&lock);
        size_t n;
        char *b = table_export(title, &n);
        if (b) reply(q, 200, "application/json", b, n); else reply_text(q, 500, "out of memory");
        free(b);
        return;
    }
    if (get && !strcmp(p, "/api/settings")) {
        char b[2048];
        int n = settings_json(b, sizeof b);
        if (n > 0) reply(q, 200, "application/json", b, (size_t)n); else reply_text(q, 500, "too long");
        return;
    }
    if (get && !strcmp(p, "/api/log")) {
        char *b = malloc(48 * 1024);
        if (b) reply(q, 200, "text/plain; charset=utf-8", b, log_tail(b, 48 * 1024));
        free(b);
        return;
    }
    if (!strcmp(p, "/mcp")) { if (post && !q->inside) mcp(q); else reply_text(q, 405, "POST only"); return; }
    if (post) {
        /* A page from another site cannot add this header without asking first. */
        char x[8];
        if (header(q->head, "X-Memps", x, sizeof x) != 1) { reply_text(q, 403, "missing X-Memps header"); return; }
        if (!strcmp(p, "/api/attach")) { attach(q); return; }
        if (!strcmp(p, "/api/pause")) { do_pause(q); return; }
        if (!strcmp(p, "/api/scan")) { do_scan(q); return; }
        if (!strcmp(p, "/api/scan/cancel")) { scan_cancel(); reply_text(q, 200, "ok"); return; }
        if (!strcmp(p, "/api/scan/undo")) { if (scan_undo() == 0) reply_text(q, 200, "ok"); else reply_text(q, 409, "there is nothing to go back to"); return; }
        if (!strcmp(p, "/api/scan/reset")) { scan_reset(); reply_text(q, 200, "ok"); return; }
        if (!strcmp(p, "/api/code/find")) { code_find(q); return; }
        if (!strcmp(p, "/api/watch")) { watch(q); return; }
        if (!strncmp(p, "/api/cheats/", 12)) { cheats(q, p + 12); return; }
        if (!strcmp(p, "/api/overlay/start")) { char err[200]; if (overlay_go(err, sizeof err)) reply_text(q, 400, err); else reply_text(q, 200, "ok"); return; }
        if (!strcmp(p, "/api/overlay/box")) { char err[200]; if (overlay_box(form_int(q->body, "on", 0), err, sizeof err)) reply_text(q, 400, err); else reply_text(q, 200, "ok"); return; }
        if (!strcmp(p, "/api/overlay/menu")) { char err[200], w[12] = ""; form(q->body, "do", w, sizeof w); if (overlay_menu(w, err, sizeof err)) reply_text(q, 400, err); else reply_text(q, 200, "ok"); return; }
        if (!strcmp(p, "/api/overlay/stop")) { if (!q->inside) trainer_no_menu(); overlay_stop(); reply_text(q, 200, "ok"); return; }
        if (!strncmp(p, "/api/buddy/", 11)) { buddy(q, p + 11); return; }
        if (!strncmp(p, "/api/calls/", 11)) { calls(q, p + 11); return; }
        if (!strncmp(p, "/api/places/", 12)) { places(q, p + 12); return; }
        if (!strncmp(p, "/api/record/", 12)) { record(q, p + 12); return; }
        if (!strcmp(p, "/api/watch/stop")) { watch_cancel(); reply_text(q, 200, "ok"); return; }
        if (!strncmp(p, "/api/patch/", 11)) { patch(q, p + 11); return; }
        if (!strcmp(p, "/api/code/stop")) { find_cancel(); reply_text(q, 200, "ok"); return; }
        if (!strcmp(p, "/api/table/sig")) { import_sig(q); return; }
        if (!strcmp(p, "/api/table/import")) { import(q); return; }
        if (!strncmp(p, "/api/table/", 11)) { table(q, p + 11); return; }
        if (!strcmp(p, "/api/settings")) {
            static const char *const keys[] = { "write", "depth", "reach" };
            char v[16];
            int ok = 0;
            for (int i = 0; i < 3; i++) if (form(q->body, keys[i], v, sizeof v) > 0) ok |= settings_set(keys[i], v) == 0;
            if (ok) reply_text(q, 200, "ok"); else reply_text(q, 400, "there is no such setting");
            return;
        }
        if (!strcmp(p, "/api/quit")) { quit(q); return; }
    }
    reply_text(q, 404, "not found");
}

static void *serve(void *arg) {
    req_t *q = arg;
    if (read_request(q) == 0) route(q);
    shutdown(q->fd, SHUT_WR);
    close(q->fd);
    free(q);
    atomic_fetch_sub(&conns, 1);
    return NULL;
}

/* ---------- start ---------- */

static int listen_on(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(APP_PORT);
    a.sin_addr.s_addr = htonl(trainer_menu_only() ? INADDR_LOOPBACK : INADDR_ANY); /* no page: nobody from outside */
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, 32) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* An older copy still running is asked to leave. 1 if there was one. */
static int ask_to_leave(int only_look) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(APP_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    static const char r[] = "POST /api/quit HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Memps: 1\r\nContent-Length: 0\r\n\r\n";
    char b[64];
    struct timeval tv = { .tv_sec = 5 };
    int there = 0;
    if (fd < 0) return 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    there = connect(fd, (struct sockaddr *)&a, sizeof a) == 0;
    if (there && !only_look && send_all(fd, r, sizeof r - 1) == 0) while (recv(fd, b, sizeof b, 0) > 0) {}
    close(fd);
    return there;
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    sys_boot();
    mkdir(SYS_DATA_DIR, 0755);
    /* One that only listens to the console itself doesn't keep the port from being opened once more. */
    if (TRAINER && ask_to_leave(0)) for (int i = 0; i < 60 && ask_to_leave(1); i++) usleep(250 * 1000);
    int ls = listen_on();
    for (int i = 0; ls < 0 && i < 20; i++) {
        if (i == 0) ask_to_leave(0);
        usleep(250 * 1000);
        ls = listen_on();
    }
    if (ls < 0) {
        app_log("port %d is taken (%s)", APP_PORT, strerror(errno));
        sys_notify(TRAINER ? "Trainer: could not open its port" : "memps: could not open its port");
        return 1;
    }
    char path[256], ip[64] = "", msg[160];
    snprintf(path, sizeof path, "%s/log.txt", SYS_DATA_DIR);
    log_open(path);
    app_log("%s " APP_VERSION, APP_NAME);
    scan_reset(); /* files from before */
    if (!TRAINER) settings_load();
    table_run();
    if (sys_lan_ip(ip, sizeof ip) != 0) snprintf(ip, sizeof ip, "<PS5 IP>");
    if (trainer_run(from_inside) != 0) {
        app_log("trainer: there is nothing inside. Make one on the page of memps");
        sys_notify("This trainer is empty. Make one on the page of memps");
        return 1;
    }
    if (TRAINER) snprintf(msg, sizeof msg, "Trainer: %.70s\nhttp://%s:%d", trainer_game(), ip, APP_PORT);
    else snprintf(msg, sizeof msg, "memps " APP_VERSION "\nhttp://%s:%d", ip, APP_PORT);
    if (!trainer_menu_only()) { /* that one tells by itself how it goes */
        sys_notify(msg);
        app_log("open http://%s:%d", ip, APP_PORT);
    } else app_log("trainer: no page, only the menu in the game");

    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 512 * 1024);
    for (;;) {
        int fd = accept(ls, NULL, NULL);
        if (fd < 0) {
            /* Rest mode takes the network away and can leave the listener dead. */
            if (errno == EINTR || errno == ECONNABORTED) continue;
            app_log("accept: %s, opening the port again", strerror(errno));
            close(ls);
            while ((ls = listen_on()) < 0) sleep(1);
            continue;
        }
        struct timeval tv = { .tv_sec = 20 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        req_t *q = atomic_load(&conns) < MAX_CONNS ? calloc(1, sizeof *q) : NULL;
        if (!q) { close(fd); continue; }
        q->fd = fd;
        atomic_fetch_add(&conns, 1);
        pthread_t t;
        if (pthread_create(&t, &at, serve, q) != 0) {
            atomic_fetch_sub(&conns, 1);
            close(fd);
            free(q);
        }
    }
}
