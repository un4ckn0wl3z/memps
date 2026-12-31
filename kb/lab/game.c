/* เกมจำลองสำหรับฝึก: ไม่มีภาพ มีแต่ตัวเลข แต่ข้างในจัดข้อมูลแบบเดียวกับเกมใหญ่
 *
 *   - ตัวละครแยกเป็นชิ้นส่วน (เลือด, stamina, focus) เก็บในตารางรวม หาได้จากเลข handle
 *   - ตัวเลขจริงถูกเข้ารหัสไว้เป็น "ขีด" ส่วนเลขธรรมดาที่เห็นเป็นแค่สำเนา
 *   - โค้ดชุดเดียวใช้ร่วมกันทั้งผู้เล่นและศัตรู
 *   - มีคลาสอื่นอีกหลายตัวที่มี field ระยะเดียวกัน เพื่อให้การค้นด้วย offset อย่างเดียวไม่พอ
 *
 * อย่าเพิ่งอ่านไฟล์นี้ถ้าจะทำแบบฝึกหัด: นี่คือเฉลย
 * build: make (ต้องมี clang และ lld)  ไม่ใช้ libc เลย จึงรันใน Unicorn ได้ทั้งตัว */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long u64;
#define API __attribute__((noinline))

/* ---------- ระบบปฏิบัติการ: แค่สี่อย่าง ---------- */
static long sys(long n, long a, long b, long c) {
    register long r10 __asm__("r10") = 0x22, r8 __asm__("r8") = -1, r9 __asm__("r9") = 0; /* สำหรับ mmap */
    __asm__ volatile("syscall" : "+a"(n) : "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return n;
}
static u8 *arena;
API static void *make(u64 size) { void *p = arena; arena += (size + 15) & ~15ul; return p; }
void *memset(void *d, int v, u64 n) { u8 *p = d; while (n--) *p++ = (u8)v; return d; }
void *memcpy(void *d, const void *s, u64 n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }

/* ---------- กล่องค่า: เลือด, stamina และ focus ใช้แบบเดียวกัน ---------- */
typedef struct { u32 id, now, now_key, full, full_key; u8 more[0x30]; } Bar;            /* ขนาด 0x44 */
typedef struct { u32 kind, count; Bar *bars; u8 a[0x38]; float full; u32 b; float now; u8 last; } Box; /* full +48, now +50 */

static u32 rol(u32 v, u32 n) { n &= 31; return n ? v << n | v >> (32 - n) : v; }
static u32 bits(float f) { u32 u; __builtin_memcpy(&u, &f, 4); return u; }
static float real(u32 u) { float f; __builtin_memcpy(&f, &u, 4); return f; }
static u32 hide(float f, u32 key) { return rol(~bits(f), (key & 15) + 3) ^ rol(key, 7); }
static float show(u32 v, u32 key) { v ^= rol(key, 7); return real(~rol(v, 32 - ((key & 15) + 3))); }

/* รวมทุกขีดเป็นเลขธรรมดา */
API void box_sum(Box *b) {
    float now = 0, full = 0;
    for (u32 i = 0; i < b->count; i++) { now += show(b->bars[i].now, b->bars[i].now_key); full += show(b->bars[i].full, b->bars[i].full_key); }
    b->now = now;
    b->full = full;
}
/* amount ติดลบคือลด ลดจากขีดท้ายก่อน แก้เฉพาะขีด ยังไม่รวมเป็นเลขธรรมดา */
API void box_change(Box *b, float amount) {
    if (amount < 0) {
        for (int i = (int)b->count - 1; i >= 0 && amount < 0; i--) {
            Bar *x = &b->bars[i];
            float v = show(x->now, x->now_key), w = v + amount;
            if (w < 0) w = 0;
            x->now = hide(w, x->now_key);
            amount += v - w;
        }
    } else for (u32 i = 0; i < b->count && amount > 0; i++) {
        Bar *x = &b->bars[i];
        float v = show(x->now, x->now_key), top = show(x->full, x->full_key), w = v + amount;
        if (w > top) w = top;
        x->now = hide(w, x->now_key);
        amount -= w - v;
    }
}
/* บอกค่าใหม่ ไม่ใช่บอกว่าเปลี่ยนเท่าไร */
API void box_set(Box *b, float value) {
    for (u32 i = 0; i < b->count; i++) b->bars[i].now = hide(0, b->bars[i].now_key);
    box_change(b, value);
    box_sum(b);
}
API static void box_make(Box *b, u32 kind, u32 count, float each) {
    static u32 seed = 0x1234567;
    b->kind = kind;
    b->count = count;
    b->bars = make(count * sizeof(Bar));
    for (u32 i = 0; i < count; i++) {
        Bar *x = &b->bars[i];
        x->id = i + 1;
        x->now_key = seed = seed * 1664525 + 1013904223;
        x->full_key = seed = seed * 1664525 + 1013904223;
        x->now = hide(each, x->now_key);
        x->full = hide(each, x->full_key);
    }
    box_sum(b);
}

/* ---------- ตัวละครและชิ้นส่วน ---------- */
typedef struct { u32 clip, all, kind; u8 a[8]; } Ammo;                                  /* ขนาด 0x14 */
typedef struct { u8 a[0x328]; Ammo *ammo; u16 kinds; u8 b[6]; u32 now; u32 size; } Weapon;
typedef struct { u8 a[0x9c]; u32 handle; u8 b[0x200]; Weapon *weapon; u64 cash; } Person;
typedef struct { u64 a; Person *owner; u8 b[0x10]; Box *box; } Health;                   /* box +20 */
typedef struct { u64 a; Person *owner; u64 b; Box box; u8 c[0x68]; } Stamina;            /* box +18: full +60, now +68 */
typedef struct { u64 a; Box box; u8 b[0x40]; } Ability;                                  /* box +8: full +50, now +58 */
typedef struct { u64 a; Person *owner; u8 b[0x60]; Ability *first, *second; } Focus;     /* first +70 */

enum { K_HEALTH = 5, K_STAMINA = 9, K_FOCUS = 12, KINDS = 16, PEOPLE = 6 };
typedef struct { u8 *base; u64 size; } List;
Person *volatile player;
static volatile u32 kinds;
static u16 *volatile slots;     /* slots[handle * kinds + kind]: อันดับในรายการของชิ้นส่วนชนิดนั้น */
static List *volatile parts;

API static void *part(u32 handle, u32 kind) { u32 s = slots[(handle & 0x1ffff) * kinds + kind]; return s == 0xffff ? 0 : parts[kind].base + parts[kind].size * s; }
API Health  *health_of(u32 handle)  { if ((handle & 0x3e0000) != 0x60000) return 0; u32 s = slots[(handle & 0x1ffff) * kinds + K_HEALTH];  return s == 0xffff ? 0 : (Health *)(parts[K_HEALTH].base + parts[K_HEALTH].size * s); }
API Stamina *stamina_of(u32 handle) { if ((handle & 0x3e0000) != 0x60000) return 0; u32 s = slots[(handle & 0x1ffff) * kinds + K_STAMINA]; return s == 0xffff ? 0 : (Stamina *)(parts[K_STAMINA].base + parts[K_STAMINA].size * s); }
API Focus   *focus_of(u32 handle)   { if ((handle & 0x3e0000) != 0x60000) return 0; u32 s = slots[(handle & 0x1ffff) * kinds + K_FOCUS];   return s == 0xffff ? 0 : (Focus *)(parts[K_FOCUS].base + parts[K_FOCUS].size * s); }

/* ---------- สิ่งที่เกิดในเกม ---------- */
API void stamina_change(Stamina *s, float amount, int quiet) {
    float was = s->box.now;
    if (!s->owner || (was + amount < 0 && quiet)) return;
    box_change(&s->box, amount);
    box_sum(&s->box);
}
API void ability_use(Ability *a, float seconds) { if (a->box.now <= 0) return; box_change(&a->box, seconds * -2.5f); box_sum(&a->box); }
API void ability_rest(Ability *a, float seconds) { box_change(&a->box, seconds * 0.25f); box_sum(&a->box); }
API void hurt(Person *p, float damage) {
    Health *h = health_of(p->handle);
    if (!h) return;
    float left = h->box->now - damage;
    box_set(h->box, left < 0 ? 0 : left);
}
API void heal(Person *p, float much) { Health *h = health_of(p->handle); if (h) { box_change(h->box, much); box_sum(h->box); } }
API int weapon_use(Weapon *w, int shots) {
    Ammo *a = w->now < w->kinds ? &w->ammo[w->now] : 0;
    if (!a || (int)a->clip < shots) return 0;
    a->clip -= shots;
    a->all -= shots;
    return 1;
}
API void weapon_load(Weapon *w) { Ammo *a = &w->ammo[w->now]; a->clip = a->all < w->size ? a->all : w->size; }
API int pay(Person *p, u64 price) { if (p->cash < price) return 0; p->cash -= price; return 1; }
API void run(Person *p, float seconds) { Stamina *s = stamina_of(p->handle); if (s) stamina_change(s, seconds * -2.75f, 0); }
API void rest(Person *p, float seconds) {
    Stamina *s = stamina_of(p->handle);
    Focus *f = focus_of(p->handle);
    if (s) stamina_change(s, seconds * 3.5f, 1);
    if (f && f->first) ability_rest(f->first, seconds);
}
API void focus(Person *p, float seconds) { Focus *f = focus_of(p->handle); if (f && f->first) ability_use(f->first, seconds); }

/* ---------- คลาสอื่นที่มี +48 กับ +50 เหมือนกัน: ตัวหลอก ---------- */
#define OTHER(N, RATE) \
    typedef struct { u8 a[0x48]; float top; u32 b; float left; float speed; } N##_t; \
    API void N##_step(N##_t *o, float t) { float v = o->left - t * RATE * o->speed; o->left = v < 0 ? 0 : v; } \
    API void N##_fill(N##_t *o, float t) { float v = o->left + t; o->left = v > o->top ? o->top : v; } \
    static N##_t N##_it = { .top = 100, .left = 100, .speed = 1 };
#define ALL(X) X(car, 0.1f) X(boat, 0.2f) X(door, 1.5f) X(lamp, 0.3f) X(fire, 2.5f) X(rain, 0.7f) X(clock, 1.1f) X(radio, 0.4f) X(train, 0.9f) X(crane, 0.6f) X(bird, 3.1f) X(fish, 1.3f) X(bomb, 5.0f) X(smoke, 2.2f) X(wave, 0.8f) X(plane, 0.5f) X(truck, 0.1f) X(bike, 0.2f) X(horse, 1.5f) X(wolf, 0.3f) X(bear, 2.5f) X(snake, 0.7f) X(tower, 1.1f) X(gate, 0.4f) X(bridge, 0.9f) X(river, 0.6f) X(cloud, 3.1f) X(storm, 1.3f) X(torch, 5.0f) X(candle, 2.2f) X(engine, 0.8f) X(pump, 0.5f) X(valve, 0.1f) X(robot, 0.2f) X(drone, 1.5f) X(laser, 0.3f) X(shield, 2.5f) X(magnet, 0.7f) X(spring, 1.1f) X(wheel, 0.4f)
ALL(OTHER)
#define STEP(N, RATE) N##_step(&N##_it, t); if (N##_it.left < 1) N##_fill(&N##_it, 100);
API static void world(float t) { ALL(STEP) }

/* ---------- เริ่มเกม ---------- */
API static Person *person(u32 n, float each) {
    Person *p = make(sizeof *p);
    p->handle = 0x60000 | n;
    p->cash = n ? 1000 : 0;
    Health *h = part(n, K_HEALTH); h->owner = p; h->box = make(sizeof(Box)); box_make(h->box, 1, 3, each);
    Stamina *s = part(n, K_STAMINA); s->owner = p; box_make(&s->box, 2, 2, 25);
    Focus *f = part(n, K_FOCUS); f->owner = p; f->first = make(sizeof(Ability)); f->second = make(sizeof(Ability)); box_make(&f->first->box, 3, 1, 15); box_make(&f->second->box, 3, 1, 0);
    Weapon *w = p->weapon = make(sizeof *w);
    w->kinds = 3; w->now = 1; w->size = 30; w->ammo = make(3 * sizeof(Ammo));
    for (u32 i = 0; i < 3; i++) w->ammo[i] = (Ammo){ .clip = 30, .all = 200, .kind = i + 1 };
    return p;
}
static Person *people[PEOPLE];
API static void begin(void) {
    arena = (u8 *)sys(9, 0, 0x40000, 3);
    kinds = KINDS;
    slots = make(PEOPLE * KINDS * 2);
    memset(slots, 0xff, PEOPLE * KINDS * 2);
    parts = make(KINDS * sizeof(List));
    static const u64 sizes[3][2] = { { K_HEALTH, sizeof(Health) + 0x28 }, { K_STAMINA, sizeof(Stamina) }, { K_FOCUS, sizeof(Focus) } };
    for (u32 k = 0; k < 3; k++) {
        parts[sizes[k][0]] = (List){ make(PEOPLE * sizes[k][1]), sizes[k][1] };
        for (u32 n = 0; n < PEOPLE; n++) slots[n * KINDS + sizes[k][0]] = (u16)((n + k + 1) % PEOPLE); /* ลำดับไม่ตรงกับ handle */
    }
    for (u32 n = 0; n < PEOPLE; n++) people[n] = person(n, n == 2 ? 40 : 30);
    player = people[2]; /* ผู้เล่นไม่ใช่คนแรก */
}

/* ---------- หน้าจอ ---------- */
static char line[600]; static u32 at;
static void text(const char *s) { while (*s) line[at++] = *s++; }
static void number(long v) { char t[24]; int n = 0; if (v < 0) { line[at++] = '-'; v = -v; } do t[n++] = (char)('0' + v % 10); while (v /= 10); while (n) line[at++] = t[--n]; }
static void tenth(float f) { long v = (long)(f * 10 + (f < 0 ? -0.5f : 0.5f)); number(v / 10); line[at++] = '.'; number((v < 0 ? -v : v) % 10); }
API static void who(const char *name, const Person *p) {
    text("{\"who\":\""); text(name); text("\",\"health\":"); tenth(health_of(p->handle)->box->now);
    text(",\"stamina\":"); tenth(stamina_of(p->handle)->box.now); text(",\"focus\":"); tenth(focus_of(p->handle)->first->box.now);
    text(",\"clip\":"); number(p->weapon->ammo[p->weapon->now].clip); text(",\"ammo\":"); number(p->weapon->ammo[p->weapon->now].all); text(",\"cash\":"); number((long)p->cash); text("}\n");
}
API static void screen(void) { at = 0; who("you", player); who("enemy", people[1]); sys(1, 1, (long)line, at); }

/* คำสั่งละหนึ่งตัวอักษร */
API static int command(char c) {
    Person *enemy = people[1];
    switch (c) {
    case 'r': run(player, 1); run(enemy, 1); break;                             /* วิ่ง 1 วินาที */
    case 'z': rest(player, 1); rest(enemy, 1); break;                           /* พัก */
    case 'f': focus(player, 1); focus(enemy, 1); break;                         /* focus */
    case 's': if (weapon_use(player->weapon, 1)) hurt(enemy, 7); break;         /* ยิง */
    case 'h': if (weapon_use(enemy->weapon, 1)) hurt(player, 9); break;         /* โดนยิง */
    case 'l': weapon_load(player->weapon); break;                               /* บรรจุกระสุน */
    case 'm': heal(player, 25); break;                                          /* กินยา */
    case 'b': pay(player, 120); break;                                          /* ซื้อของ */
    case 'q': return 0;
    default: return 1;
    }
    world(1);
    screen();
    return 1;
}
__attribute__((force_align_arg_pointer, noreturn)) void _start(void) {
    char c;
    begin();
    screen();
    while (sys(0, 0, (long)&c, 1) == 1 && command(c)) {}
    sys(60, 0, 0, 0);
    __builtin_unreachable();
}
