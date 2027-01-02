/* Something to practise on: a "game" that is nothing but a few numbers in memory and a
 * page to watch them on, http://<console>:9779. Find them with memps and change them. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define PORT 9779

typedef struct player player_t;
/* What an object can do, as a table of functions: C++ makes one like it for each class with virtual
 * functions. An entry of it can be led elsewhere, so that the hero can't be hurt, say. */
typedef struct { void (*hurt)(volatile player_t *); void (*shoot)(volatile player_t *); void (*earn)(volatile player_t *); int (*alive)(volatile player_t *); } able_t;

struct player {
    char    name[16];
    int32_t health;
    int32_t gold;
    float   stamina;
    int64_t xp;
    double  x;
    int32_t armor;
    int16_t level;
    int16_t lives;
    struct { char name[16]; int32_t ammo; float damage; } *weapon;
    const able_t *able;
};

typedef struct { int level; char pad[52]; player_t *player; } world_t;

/* A payload has no image that the system knows of, so this tells memps what is static here:
 * one pointer, that leads to the player over a second one. */
static struct { char mark[16]; void *start, *end; world_t *volatile world; uint64_t spare; } image __attribute__((aligned(16))) = { "\1memps:image", 0, 0, 0, 0 };
#define world  (image.world)
#define player (world->player)
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static __attribute__((noinline)) void hurt(volatile player_t *p) { p->health = p->health > 7 ? p->health - 7 : 0; if (p->armor > 0) p->armor = p->armor - 1; }
static __attribute__((noinline)) void shoot(volatile player_t *p) { if (p->weapon && p->weapon->ammo > 0) p->weapon->ammo--; }
static __attribute__((noinline)) void earn(volatile player_t *p) { p->gold = p->gold + 25; p->xp = p->xp + 100; }
static __attribute__((noinline)) int  alive(volatile player_t *p) { return p->health > 0; }
static const able_t HERO = { hurt, shoot, earn, alive };

/* Gaps for hooks: the PS5's compiler fills up with int3 between functions, but there are few here; gcc uses nop. */
__asm__(".text\n.balign 16\n.rept 300\nret\n.fill 15, 1, 0xcc\n.endr\n");

static const char PAGE[] =
"<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>memps target</title>"
"<style>body{font:17px/1.6 system-ui;background:#101318;color:#dfe4ec;max-width:460px;margin:30px auto;padding:0 16px}b{float:right;font-variant-numeric:tabular-nums}"
"p{border-bottom:1px solid #2a303b;margin:0;padding:8px 0}button{font:inherit;padding:9px 14px;margin:14px 6px 0 0;border-radius:8px;border:1px solid #3a4454;background:#1d232d;color:#fff}</style>"
"<h2>Practice target</h2><div id=v></div><button onclick=go('hit')>Take damage</button><button onclick=go('gold')>Pick up gold</button><button onclick=go('run')>Run</button><button onclick=go('shoot')>Shoot</button><button onclick=go('level')>Level up</button><button onclick=go('new')>New game</button>"
"<p style='border:0;color:#8b94a4'>Health, gold and armor are int32, stamina float, xp int64, x double, level and lives int16. Ammo is int32, behind a pointer to the weapon. Behind that pointer is one to the table of functions.</p>"
"<script>const go=async a=>{const r=await fetch(a?'/do/'+a:'/state',{method:a?'POST':'GET'});const s=await r.json();"
"v.innerHTML=Object.entries(s).map(([k,x])=>'<p>'+k+'<b>'+x+'</b></p>').join('')};go();setInterval(()=>go(),700)</script>";

static void fresh(void) {
    if (!world) world = calloc(1, sizeof *world);
    /* In a block of its own, far from everything else, as in a real game. */
    char *block = calloc(1, 1 << 16);
    player_t *p = block ? (player_t *)(block + (1 << 15)) : NULL, *old = world ? player : NULL;
    if (!p) return;
    strcpy(p->name, "Practice Hero");
    p->health = 100;
    p->gold = 1250;
    p->stamina = 87.5f;
    p->xp = 5000000000ll;
    p->x = 12.25;
    p->armor = 50;
    p->level = 3;
    p->lives = 5;
    if ((p->weapon = calloc(1, 1 << 16))) { strcpy(p->weapon->name, "Old Pistol"); p->weapon->ammo = 24; p->weapon->damage = 7.5f; }
    p->able = &HERO;
    if (!world) return;
    player = p;
    if (old) { memset(old, 0, sizeof *old); free((char *)old - (1 << 15)); }
}

/* A game asks for the controller all the time, over a pointer that the system fills in. memps' code for the menu over
 * the game gets in there. */
#ifdef PS5
int scePadReadState(int handle, void *data);
#else
static volatile uint32_t held = 0x4000 | 0x400, got, stick; /* Cross and L1; what the game was told */
__attribute__((visibility("default"))) int scePadReadState(int handle, void *data) { (void)handle; memset(data, 0, 120); *(uint32_t *)data = held; memset((char *)data + 4, 0x40, 4); return 0; }
#endif
static int (*volatile ask)(int, void *) = scePadReadState;

#ifndef PS5
/* Where the hero stands, as a big game keeps it: which way he looks, and a place in a cell of 32 x 32. Its physics
 * know better, so what is written there is gone at once. The game itself puts him elsewhere with warp, on one thread. */
#include <xmmintrin.h>
typedef struct { float look[12], x, y, z; int16_t cell[2]; } stand_t;
static volatile stand_t stand = { .look = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 } };
static volatile float body[3] = { -1881.9f, -37.4f, 3.4f }, turned;
static volatile int warps, wrong, not_now = 3;
static stand_t *volatile self = (stand_t *)&stand;
static int mine; /* the number of that thread. A pointer to it would be one more way to everything on its stack */
#include <sys/syscall.h>
static int me(void) { return (int)syscall(SYS_gettid); }
__attribute__((noinline, used)) void warp(volatile stand_t *who, __m128 to, float turn, int keep, int a, int b, int c) {
    float f[4];
    _mm_storeu_ps(f, to);
    if (me() != mine || who != self || keep || !a || !b || !c) { wrong = wrong + 1; return; }
    body[0] = f[0]; body[1] = f[1]; body[2] = f[2];
    turned = turn;
    warps = warps + 1;
}
static void physics(void) {
    for (int i = 0; i < 2; i++) stand.cell[i] = (int16_t)(body[i] / 32);
    stand.x = body[0] - 32.f * stand.cell[0];
    stand.y = body[1] - 32.f * stand.cell[1];
    stand.z = body[2];
}
#endif
static void *pad(void *a) {
    (void)a;
    uint8_t *data = calloc(1, 1024);
#ifndef PS5
    mine = me();
#endif
    for (;;) {
        ask(-1, data);
#ifndef PS5
        physics();
        got = *(uint32_t *)data;
        stick = data[4];
#endif
        usleep(8000);
    }
    return NULL;
}

#ifndef PS5
/* A graphics chip that only knows how to fill, and two screens of 1920 x 1080 in tiles, as a PS5 game has them. */
#include <sys/mman.h>
#define API __attribute__((visibility("default")))
typedef struct { uint32_t *begin, *end, *up, *down; } list_t;
static uint32_t sw = 1920, sh = 1080; /* or 3840 x 2160 with SCREEN=4k */
#define ACROSS ((sw + 127) / 128)
#define SCREEN ((size_t)ACROSS * ((sh + 127) / 128) * 65536)
static volatile struct { uint8_t *at; uint64_t no[3]; } shown[3]; /* the third stays empty: the end of the list */
API void sceAgcCbNop(list_t *l, uint32_t n) { *l->up = 0xc0001000u | (n - 2) << 16; l->up += n; }
API void sceAgcDcbEventWrite(list_t *l, uint32_t what, uint64_t a) { (void)a; l->up[0] = 0xc0004600u; l->up[1] = what; l->up += 2; }
API void sceAgcDcbAcquireMem(list_t *l, uint32_t a, uint32_t b, uint32_t c, uint64_t at, uint64_t n, uint32_t d) { (void)a; (void)b; (void)c; (void)at; (void)n; (void)d; memset(l->up, 0, 32); l->up[0] = 0xc0065800u; l->up += 8; }
API void *sceAgcDcbSetFlip(list_t *l, uint32_t video, int i, uint32_t mode, int64_t a) { (void)video; (void)mode; (void)a; *l->up++ = 0xc0001000u; *l->up++ = (uint32_t)i; return l->up; }
static void *(*volatile finished)(list_t *, uint32_t, int, uint32_t, int64_t) = sceAgcDcbSetFlip;
/* x / 8 in red, y / 5 in green */
static void paint(uint8_t *s) {
    for (uint32_t y = 0; y < sh; y++) for (uint32_t x = 0; x < sw; x++) {
        uint32_t u = x & 127, v = y & 127, in = (u & 3) << 2 | (v & 7) << 4 | (u >> 2 & 1) << 7 | ((u ^ v) >> 3 & 3) << 8 | (u >> 6 ^ (v >> 5 & 1)) << 10 | ((u >> 5 & 1) ^ v >> 6) << 11 | (v >> 3 & 1) << 12 | (u >> 4 & 1) << 13 | (v >> 6) << 14 | (u >> 6) << 15;
        uint32_t c = 0xff000000u | (y * 1080 / sh / 5) << 8 | x * 1920 / sw / 8;
        memcpy(s + ((uint64_t)(y / 128 * ACROSS + x / 128) << 16) + in, &c, 4);
    }
}
/* Memory for the chip, of which a game has nearly nothing left: DIRECT_KB in all, in pieces of at most 300 KB. */
#include <errno.h>
static int64_t direct = 4096 * 1024, piece = 300 * 1024;
API int64_t sceKernelGetDirectMemorySize(void) { return 1ll << 33; }
API int sceKernelAvailableDirectMemorySize(int64_t a, int64_t b, size_t c, int64_t *at, size_t *n) { (void)a; (void)b; (void)c; *at = 0; *n = (size_t)(direct < piece ? direct : piece); return 0; }
API int sceKernelAllocateDirectMemory(int64_t a, int64_t b, size_t n, size_t c, int kind, int64_t *at) { (void)a; (void)b; (void)c; if (kind != 12) return (int)0x80020016; if ((int64_t)n > piece || (int64_t)n > direct) return (int)0x80020023; direct -= (int64_t)n; *at = 1 << 20; return 0; }
API int sceKernelMapDirectMemory(void **v, size_t n, int rights, int b, int64_t at, size_t c) { (void)b; (void)at; (void)c; if (rights != 0x33) return (int)0x80020016; static uintptr_t low = 0x300000000; *v = mmap((void *)low, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); low += n; return *v == MAP_FAILED ? (int)0x8002000c : 0; }
API int sceKernelReleaseDirectMemory(int64_t at, size_t n) { (void)at; direct += (int64_t)n; return 0; }
API int sceKernelAvailableFlexibleMemorySize(size_t *n) { *n = 1 << 20; return 0; }
API int sceKernelMapNamedFlexibleMemory(void **v, size_t n, int rights, int b, const char *name) { (void)v; (void)n; (void)rights; (void)b; (void)name; return (int)0x80020016; }
/* As a PS4 game does it with PS4=1: two screens of plain rows, blue first, which the chip is told of in its own numbers.
 * The game waits for the chip itself and then only says which one to show. */
typedef struct { uint32_t at, pitch, slice, view, info, attrib, size, more[4]; } target_t;
static volatile target_t targets[3];
static volatile int last_shown;
API int sceVideoOutSubmitFlip(int video, int i, uint32_t mode, int64_t a) { (void)mode; (void)a; last_shown = video == 7 ? i : -1; return 0; }
static int (*volatile submitted)(int, int, uint32_t, int64_t);
static void ps4(void) {
    const size_t n = 1920 * 1080 * 4;
    uint8_t *m = mmap((void *)0x212c14000, 2 * n + 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    uint32_t *fresh_one = malloc(n);
    if (m == MAP_FAILED || !fresh_one) return;
    for (int i = 0; i < 2; i++) { targets[i].at = (uint32_t)((uint64_t)(uintptr_t)(m + (size_t)i * 0x7ee000) >> 8); targets[i].pitch = 0xff000ef; targets[i].slice = 0x7e8f; targets[i].info = 0x2a828; targets[i].attrib = 0x108; targets[i].size = 1080 << 16 | 1920; }
    for (uint32_t y = 0; y < 1080; y++) for (uint32_t x = 0; x < 1920; x++) fresh_one[y * 1920 + x] = 0xff000000u | (x / 8) << 16 | (y / 5) << 8;
    submitted = sceVideoOutSubmitFlip;
    for (int i = 0;; i ^= 1) {
        memcpy(m + (size_t)i * 0x7ee000, fresh_one, n);
        submitted(7, i, 1, 0);
        usleep(16000);
    }
}
/* And as most big ones do it, with PS4=chip and PS4=pro: screens in tiles, and all is left to the chip (PS4=wait: it waits itself; PS4=late and PS4=swap: it does so for the picture before,
 * sends its commands at another place, and its screens are written down nowhere; PS4=label: but the chip waits for each). The last list of
 * commands ends with 64 words that the system turns into the command to show the screen, and is sent with it. */
static uint32_t tile_at(uint32_t x, uint32_t y, int pro) { /* step by step, as AMD's library reckons it: 32 bits a point, 1920 wide */
    const uint32_t pipes = pro ? 16 : 8, banks = pro ? 8 : 16, tall = pro ? 2 : 1, aspect = pro ? 1 : 2;
    const uint32_t mw = 8 * pipes * aspect, mh = 8 * tall * banks / aspect;
    uint32_t in = (x & 3) | (y & 1) << 2 | (x >> 2 & 1) << 3 | (y >> 1 & 3) << 4, a = x / 8, b = y / 8, p, k;
#define B(v, i) ((v) >> (i) & 1)
    if (pro) p = (B(a, 0) ^ B(b, 0) ^ B(a, 1)) | (B(a, 1) ^ B(b, 1)) << 1 | (B(a, 2) ^ B(b, 2)) << 2 | (B(a, 3) ^ B(b, 2)) << 3; /* as seen on a PS5 */
    else p = (B(a, 0) ^ B(b, 0) ^ B(a, 1)) | (B(a, 1) ^ B(b, 1)) << 1 | (B(a, 2) ^ B(b, 2)) << 2;
    a = x / 8 / pipes; b = y / 8 / tall;
    if (pro) k = (B(a, 0) ^ B(b, 2)) | (B(a, 1) ^ B(b, 1) ^ B(b, 2)) << 1 | (B(a, 2) ^ B(b, 0)) << 2;
    else k = (B(a, 0) ^ B(b, 3)) | (B(a, 1) ^ B(b, 2) ^ B(b, 3)) << 1 | (B(a, 2) ^ B(b, 1)) << 2 | (B(a, 3) ^ B(b, 0)) << 3;
    uint32_t of = (y / mh * (1920 / mw) + x / mw) * (mw / 8 * (mh / 8) / (pipes * banks)) + y / 8 % tall; /* in pieces of 256 bytes */
    return in * 4 | p << 8 | k * pipes << 8 | of * pipes * banks << 8;
}
static uint64_t pro_at[2] = { 0xc07b780000, 0xc07af10000 };
static int odd; /* what came that no game would send */
API int sceGnmSubmitAndFlipCommandBuffers(uint32_t n, uint32_t **list, uint32_t *bytes, uint32_t **list2, uint32_t *bytes2, int video, int i, uint32_t mode, int64_t a) {
    (void)mode;
    if (n < 2 || n > 3 || list2 != NULL || bytes2 != NULL || video != 7 || a != 99 || (bytes[n - 1] & 3) || bytes[n - 1] < 256) { odd = 1; return -1; }
    uint32_t *t = list[n - 1] + bytes[n - 1] / 4 - 64;
    if (t[0] != 0xc03e1000 || t[1] != 0x68750778 || t[3] != 1234) { odd = 2; return -1; }
    t[1] = 0x68750776; /* used up, as the system does it */
    for (uint32_t k = 0; k < n; k++) for (uint32_t *p = list[k], *end = p + bytes[k] / 4; p < end; p += (p[0] >> 16 & 0x3fff) + 2) {
        uint32_t *o = (uint32_t *)((uintptr_t)p[5] << 32 | p[4]);
        switch (p[0] >> 8 & 0xff) {
        case 0x50: if (p[0] != 0xc0055000 || (p[1] & 0x7fffffff & ~0x40000000u) != 0x04004000 || p[6] >> 21) odd = 3; else for (uint32_t z = 0; z < p[6] / 4; z++) o[z] = p[1] >> 30 & 1 ? p[2] : ((const uint32_t *)((uintptr_t)p[3] << 32 | p[2]))[z]; break;
        case 0x37: if (p[1] != 0x500) odd = 4; else *(uint32_t *)((uintptr_t)p[3] << 32 | p[2]) = p[4]; break;
        case 0x10: case 0x46: case 0x58: case 0x69: break;
        default: odd = 5; return -1;
        }
    }
    if (odd) _exit(40 + odd);
    last_shown = i;
    return 0;
}
static int (*volatile sent)(uint32_t, uint32_t **, uint32_t *, uint32_t **, uint32_t *, int, int, uint32_t, int64_t);
static void chip(int pro, int waits) {
    const size_t n = 1920 * 1152 * 4;
    if (!pro) for (int i = 0; i < 2; i++) pro_at[i] += 0x8000; /* the plain one's tiles are half as big */
    uint32_t *fresh_one = calloc(1, n), *words = calloc(4096, 4);
    for (int i = 0; i < 2; i++) if (mmap((void *)pro_at[i], n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == MAP_FAILED) return;
    target_t t = { .pitch = 0xef000ef, .slice = pro ? 0x86ff : 0x7f7f, .info = pro ? 0x80008828 : 0x8828, .attrib = 0x14a };
    for (uint32_t y = 0; y < 1080; y++) for (uint32_t x = 0; x < 1920; x++) fresh_one[tile_at(x, y, pro) / 4] = 0xff000000u | (x / 8) << 16 | (y / 5) << 8;
    /* The Pro's are only in its commands; the other's are noted as well, but the wrong way round. */
    for (int i = 0; i < 2 && !pro; i++) { targets[i].pitch = t.pitch; targets[i].slice = t.slice; targets[i].info = t.info; targets[i].attrib = t.attrib; targets[i].at = (uint32_t)(pro_at[waits ? i : !i] >> 8); }
    submitted = sceVideoOutSubmitFlip; /* it knows this way, too, and uses it once */
    submitted(7, 0, 1, 0);
    if (!waits) sent = sceGnmSubmitAndFlipCommandBuffers;
    for (int i = 0;; i ^= 1) {
        memcpy((void *)pro_at[i], fresh_one, n);
        if (waits) { submitted(7, i, 1, 0); usleep(16000); continue; }
        uint32_t *p = words;
        *p++ = 0xc0066900; *p++ = 0x318; *p++ = 0x1234; *p++ = t.pitch; *p++ = t.slice; *p++ = 0; *p++ = t.info; *p++ = 0x10e; /* something else first */
        *p++ = 0xc0066900; *p++ = 0x318; *p++ = (uint32_t)(pro_at[i] >> 8); *p++ = t.pitch; *p++ = t.slice; *p++ = 0; *p++ = t.info; *p++ = t.attrib;
        p[-8] = p[-16] = 0xc0000000u | 6 << 16 | 0x6900; /* eight words each */
        uint32_t *second = p;
        *p++ = 0xc0021000; p += 3;
        memset(p, 0, 256); p[0] = 0xc03e1000; p[1] = 0x68750778; p[3] = 1234; p += 64;
        uint32_t *list[2] = { words, second }, bytes[2] = { (uint32_t)(second - words) * 4, (uint32_t)(p - second) * 4 };
        sent(2, list, bytes, NULL, NULL, 7, i, 1, 99);
        usleep(16000);
    }
}
API int sceGnmSubmitCommandBuffers(uint32_t n, uint32_t **list, uint32_t *bytes, uint32_t **list2, uint32_t *bytes2) { if (n != 1 || !list[0] || !bytes[0] || list2 || bytes2) _exit(50); return 0; }
static int (*volatile send_only)(uint32_t, uint32_t **, uint32_t *, uint32_t **, uint32_t *);
static void late(int many, int labels) {
    const size_t n = 1920 * 1152 * 4;
    static const uint64_t at3[3] = { 0xc070000000, 0xc071000000, 0xc072000000 }, at2[2] = { 0xc071000000, 0xc070000000 };
    const uint64_t *at = many == 3 ? at3 : at2;
    static uint64_t label[3];
    uint32_t *fresh_one = calloc(1, n), *words = calloc(4096, 4);
    for (int i = 0; i < many; i++) if (mmap((void *)at[i], n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == MAP_FAILED) return;
    target_t t = { .pitch = 0xef000ef, .slice = 0x86ff, .info = 0x8000a828, .attrib = 0x14a };
    for (uint32_t y = 0; y < 1080; y++) for (uint32_t x = 0; x < 1920; x++) fresh_one[tile_at(x, y, 1) / 4] = 0xff000000u | (x / 8) << 16 | (y / 5) << 8;
    submitted = sceVideoOutSubmitFlip;
    send_only = sceGnmSubmitCommandBuffers;
    for (uint32_t k = 0;; k++) {
        const int i = (int)(k % (uint32_t)many), old = many == 2 ? i : (int)((k + 2) % 3); /* with two there is no other to draw into meanwhile */
        for (uint32_t x = 0; !labels && x < 1920 * 8; x++) fresh_one[tile_at(x % 1920, 1080 + x / 1920, 1) / 4] = k; /* something moves, where nobody sees it */
        memcpy((void *)at[i], fresh_one, n);
        uint32_t *p = words;
        if (labels) { *p++ = 0xc0053c00; *p++ = 0x13; *p++ = (uint32_t)(uintptr_t)&label[i]; *p++ = (uint32_t)((uintptr_t)&label[i] >> 32); *p++ = 0; *p++ = 0xffffffff; *p++ = 10; }
        *p++ = 0xc0066900; *p++ = 0x318; *p++ = (uint32_t)(at[i] >> 8); *p++ = t.pitch; *p++ = t.slice; *p++ = 0; *p++ = t.info; *p++ = t.attrib; *p++ = 0xc0001000; *p++ = 0;
        uint32_t *list = words, bytes = (uint32_t)(p - words) * 4;
        send_only(1, &list, &bytes, NULL, NULL);
        submitted(7, old, 1, 0);
        usleep(16000);
    }
}
static void *picture(void *a) {
    const char *how = getenv("PS4");
    if (how && (!strcmp(how, "late") || !strcmp(how, "swap") || !strcmp(how, "label"))) { finished = NULL; late(strcmp(how, "swap") ? 3 : 2, !strcmp(how, "label")); return NULL; }
    if (getenv("PS4") && strlen(getenv("PS4")) > 1) { finished = NULL; chip(!strcmp(getenv("PS4"), "pro"), !strcmp(getenv("PS4"), "wait")); return NULL; }
    if (getenv("PS4")) { finished = NULL; ps4(); return NULL; }
    if (getenv("DIRECT_KB")) direct = atoll(getenv("DIRECT_KB")) * 1024;
    if (getenv("SCREEN")) { sw = 3840; sh = 2160; }
    (void)a;
    uint32_t *words = calloc(65536, 4);
    uint8_t *m = mmap(NULL, 2 * SCREEN + 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    m = (uint8_t *)(((uintptr_t)m + 65535) & ~(uintptr_t)65535);
    uint8_t *fresh_one = malloc(SCREEN);
    memset(fresh_one, 0, SCREEN);
    paint(fresh_one);
    for (int i = 0; i < 2; i++) shown[i].at = m + i * SCREEN;
    for (int i = 0;; i ^= 1) {
        memcpy(shown[i].at, fresh_one, SCREEN); /* a game draws each picture anew */
        list_t l = { words, words + 65536, words, words + 65536 };
        finished(&l, 1, i, 1, 0);
        for (uint32_t *p = words; p < l.up; p += (p[0] >> 16 & 0x3fff) + 2) if ((p[0] >> 8 & 0xff) == 0x50) { uint32_t *o = (uint32_t *)((uintptr_t)p[5] << 32 | p[4]); const uint32_t *f = (const uint32_t *)((uintptr_t)p[3] << 32 | p[2]); int copy = (p[1] >> 29 & 3) == 3; for (uint32_t k = 0; k < p[6] / 4; k++) o[k] = copy ? f[k] : p[2]; }
        usleep(16000);
    }
    return NULL;
}
#endif

static void *tick(void *a) { /* stamina comes back by itself */
    (void)a;
    for (;;) {
        usleep(100 * 1000);
        pthread_mutex_lock(&lock);
        volatile player_t *p = player;
        if (p->stamina < 100) p->stamina = p->stamina + 0.5f;
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}

#ifndef PS5
static void send_json(int fd, const char *t) {
    char h[200];
    int m = snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", strlen(t));
    if (send(fd, h, (size_t)m, 0) == m) send(fd, t, strlen(t), 0);
}
#endif
static void answer(int fd) {
    char b[2048], out[600];
    ssize_t n = recv(fd, b, sizeof b - 1, 0);
    if (n <= 0) return;
    b[n] = 0;
    const char *body = PAGE, *type = "text/html";
    if (strncmp(b, "GET / ", 6) != 0) {
        pthread_mutex_lock(&lock);
        volatile player_t *p = player;
        if (!strncmp(b, "POST /do/hit", 12)) p->able->hurt(p);
        if (!strncmp(b, "POST /do/gold", 13)) p->able->earn(p);
        if (!strncmp(b, "POST /do/run", 12)) { p->stamina = p->stamina - 20; p->x = p->x + 1.5; }
        if (!strncmp(b, "POST /do/shoot", 14)) p->able->shoot(p);
        if (!strncmp(b, "POST /do/level", 14)) p->level = p->level + 1;
        if (!strncmp(b, "POST /do/new", 12)) fresh();
#ifndef PS5
        if (!strncmp(b, "POST /pad/", 10)) held = (uint32_t)strtoul(b + 10, NULL, 16);
        if (!strncmp(b, "POST /pad", 9)) { snprintf(out, sizeof out, "{\"got\":%u,\"stick\":%u}", got, stick); pthread_mutex_unlock(&lock); send_json(fd, out); return; }
#endif
        p = player;
        char name[17] = "";
        for (int i = 0; i < 16 && p->name[i]; i++) name[i] = p->name[i] >= ' ' && p->name[i] != '"' && p->name[i] != '\\' && p->name[i] != '<' && p->name[i] > 0 ? p->name[i] : '?';
        snprintf(out, sizeof out, "{\"name\":\"%s\",\"health\":%d,\"gold\":%d,\"stamina\":%.1f,\"xp\":\"%lld\",\"x\":%.2f,\"armor\":%d,\"level\":%d,\"lives\":%d,\"ammo\":%d}", name, p->health, p->gold, (double)p->stamina, (long long)p->xp, p->x, p->armor, p->level, p->lives, p->weapon ? p->weapon->ammo : 0);
        pthread_mutex_unlock(&lock);
        body = out;
        type = "application/json";
    }
    char h[200];
    int m = snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", type, strlen(body));
    if (send(fd, h, (size_t)m, 0) == m) send(fd, body, strlen(body), 0);
}

#ifdef PS5
typedef struct { char reserved[45], message[3075]; } notify_t;
int sceKernelSendNotificationRequest(int, notify_t *, size_t, int);
int sceKernelSetProcessName(const char *);
static void hello(void) {
    static notify_t r;
    sceKernelSetProcessName("memps-target.elf");
    snprintf(r.message, sizeof r.message, "memps practice target\nopen port %d in a browser", PORT);
    sceKernelSendNotificationRequest(0, &r, sizeof r, 0);
}
#else
static void hello(void) {}
#endif

int main(void) {
    signal(SIGPIPE, SIG_IGN);
#ifdef PS5 /* all of the payload, so that its code can be looked at, too */
    extern char __image_start[], __bss_end[];
    image.start = __image_start;
    image.end = __bss_end;
#else
    image.start = &image;
    image.end = &image + 1;
#endif
    fresh();
    int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(PORT);
    if (!world || !player || bind(ls, (struct sockaddr *)&a, sizeof a) != 0 || listen(ls, 16) != 0) return 1;
    hello();
    pthread_t t;
    pthread_create(&t, NULL, tick, NULL);
    pthread_create(&t, NULL, pad, NULL);
#ifndef PS5
    pthread_create(&t, NULL, picture, NULL);
#endif
    for (;;) {
        int fd = accept(ls, NULL, NULL);
        if (fd < 0) { usleep(200 * 1000); continue; }
        struct timeval tv = { .tv_sec = 5 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        answer(fd);
        shutdown(fd, SHUT_WR);
        close(fd);
    }
}
