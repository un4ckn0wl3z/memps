"""บทที่ 7: เมนูแบบ ImGui ตั้งแต่โค้ดหนึ่งบรรทัดจนถึงจุดบนจอ

เขียน ImGui จิ๋วเอง แล้วพาภาพเดินทางเดียวกับใน memps: สามเหลี่ยม -> ภาพ -> tile -> ชิ้นเล็ก -> คำสั่งของชิปกราฟิก
ตัวจริง: payload/menu.cpp (ภาพ), payload/overlay.c (menu_send), payload/inside/inside.c (draw)
ภาพแต่ละขั้นอยู่ในโฟลเดอร์ out/"""
import os, struct, sys, zlib
import numpy as np
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out"); os.makedirs(OUT, exist_ok=True)
def save(name, px):                                                          # px: สูง x กว้าง, จุดละ 4 ไบต์ (แดงก่อน)
    h, w = px.shape; rgb = px.copy().view(np.uint8).reshape(h, w, 4)[:, :, :3]; raw = b"".join(b"\0" + r.tobytes() for r in rgb)
    part = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    open(os.path.join(OUT, name), "wb").write(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + part(b"IDAT", zlib.compress(raw)) + part(b"IEND", b""))
rgb = lambda r, g, b, a=255: r | g << 8 | b << 16 | a << 24
BACK, HERE, GREY, GOLD, WHITE = rgb(15, 18, 23), rgb(43, 54, 71), rgb(74, 86, 108), rgb(255, 174, 51), rgb(236, 240, 246)

# ---------- ภาพตัวอักษร (atlas): ทุกตัวอยู่ในภาพเดียว และมีจุดขาวล้วนไว้ระบายพื้น ----------
FONT = {"A": "0E11111F111111", "B": "1E11111E11111E", "C": "0E11101010110E", "D": "1E11111111111E", "E": "1F10101E10101F", "F": "1F10101E101010", "G": "0E11101711110F", "H": "1111111F111111",
        "I": "0E04040404040E", "L": "1010101010101F", "M": "111B1515111111", "N": "11191513111111", "O": "0E11111111110E", "P": "1E11111E101010", "R": "1E11111E141211", "S": "0F10100E01011E",
        "T": "1F040404040404", "U": "1111111111110E", "V": "11111111110A04", "Y": "11110A04040404", " ": "00000000000000"}
atlas = np.zeros((8, 8 * (len(FONT) + 1)), np.uint8); atlas[:, :8] = 255; place = {}
for i, (c, rows) in enumerate(FONT.items(), 1):
    place[c] = i * 8
    for y in range(7):
        for x in range(5): atlas[y, i * 8 + x] = 255 * (int(rows[y * 2:y * 2 + 2], 16) >> (4 - x) & 1)

# ---------- 1. immediate mode ----------
DOWN, CROSS = 0x40, 0x4000
class Ui:
    """ไม่มี object ของปุ่มเก็บไว้ที่ไหน เรียก row() ใหม่ทุกภาพ จำข้ามภาพแค่ว่าอยู่แถวไหนกับปุ่มที่กดค้าง"""
    at, was = 0, 0
    def begin(s, buttons, rows):
        s.verts, s.index, s.cmds, s.n = [], [], [], 0
        s.hit = buttons & ~s.was; s.was = buttons                            # นับเฉพาะจังหวะที่เพิ่งกด
        if s.hit & DOWN: s.at = (s.at + 1) % rows
    def clip(s, *box): s.cmds.append([0, box])                               # คำสั่งใหม่: วาดได้เฉพาะในกรอบนี้
    def shape(s, points, order):                                             # ทุกอย่างลงเอยเป็นสามเหลี่ยม
        k = len(s.verts); s.verts += points; s.index += [k + i for i in order]; s.cmds[-1][0] += len(order)
    def rect(s, x, y, w, h, col, uv=(2, 2, 2, 2)): a, b, c, d = uv; s.shape([(x, y, a, b, col), (x + w, y, c, b, col), (x + w, y + h, c, d, col), (x, y + h, a, d, col)], [0, 1, 2, 0, 2, 3])
    def dot(s, x, y, r, col, n=24): s.shape([(x + r * np.cos(6.2832 * i / n), y + r * np.sin(6.2832 * i / n), 2, 2, col) for i in range(n)], [k for i in range(1, n - 1) for k in (0, i, i + 1)])
    def text(s, x, y, t, col, k=3):
        for c in t: s.rect(x, y, 5 * k, 7 * k, col, (place[c], 0, place[c] + 5, 7)); x += 6 * k
    def row(s, name, on):
        y, here = 72 + 56 * s.n, s.n == s.at; s.n += 1
        if here: s.rect(16, y, 480, 48, HERE)
        s.text(32, y + 14, name, WHITE); s.rect(424, y + 12, 48, 24, GOLD if on else GREY); s.dot(460 if on else 436, y + 24, 9, WHITE)
        return here and bool(s.hit & CROSS)
W, H = 512, 384
cheats = {"ENDLESS AMMO": False, "GOD MODE": False, "ENDLESS STAMINA": False, "FAST RELOAD": False, "NO RECOIL": False}
ui = Ui()
def menu(buttons):
    ui.begin(buttons, len(cheats)); ui.clip(0, 0, W, H); ui.text(24, 24, "TRAINER", GOLD); ui.clip(0, 64, W, H - 16)
    for name in cheats:
        if ui.row(name, cheats[name]): cheats[name] = not cheats[name]       # <- ทั้งหน้าตาและการกดอยู่บรรทัดเดียว
menu(0)
print(f"1. เรียก row() {len(cheats)} ครั้ง ได้รายการวาด: {len(ui.verts)} มุม, {len(ui.index) // 3} สามเหลี่ยม, {len(ui.cmds)} คำสั่ง")

# ---------- 2. จากสามเหลี่ยมเป็นภาพ (หน้าที่ของ backend) ----------
def triangle(to, a, b, c, clip, rule=True):
    """จุดอยู่ในสามเหลี่ยมถ้าอยู่ฝั่งเดียวกันของขอบทั้งสาม ตัวเลขเดียวกันนี้บอกด้วยว่าใกล้มุมไหนเท่าไร"""
    side = lambda p, q, x, y: (q[0] - p[0]) * (y - p[1]) - (q[1] - p[1]) * (x - p[0])
    area = side(a, b, c[0], c[1])
    if area == 0: return 0
    if area < 0: b, c, area = c, b, -area
    xs, ys = [p[0] for p in (a, b, c)], [p[1] for p in (a, b, c)]
    l, t, r, m = max(int(np.floor(min(xs))), clip[0]), max(int(np.floor(min(ys))), clip[1]), min(int(np.ceil(max(xs))), clip[2]), min(int(np.ceil(max(ys))), clip[3])
    if l >= r or t >= m: return 0
    x, y = np.meshgrid(np.arange(l, r) + .5, np.arange(t, m) + .5)           # กลางจุด ไม่ใช่มุมของจุด
    inside = np.ones(x.shape, bool); w = []
    for p, q in ((b, c), (c, a), (a, b)):
        e = side(p, q, x, y); w.append(e / area)
        mine = (p[1] == q[1] and q[0] > p[0]) or q[1] < p[1] or not rule     # จุดที่ตกบนขอบพอดีเป็นของสามเหลี่ยมเดียว
        inside &= (e > 0) | ((e == 0) & mine)
    u, v = (np.clip(w[0] * a[k] + w[1] * b[k] + w[2] * c[k], 0, atlas.shape[1 - (k - 2)] - 1).astype(int) for k in (2, 3))
    alpha = np.where(inside, atlas[v, u] / 255 * (a[4] >> 24) / 255, 0); part = to[t:m, l:r]; new = np.full(part.shape, 255 << 24, np.uint32)
    for s in (0, 8, 16): old = part >> s & 255; new |= np.round(old + ((a[4] >> s & 255) - old.astype(float)) * alpha).astype(np.uint32) << s
    part[...] = new
    return int(inside.sum())
def paint(ui):
    px = np.full((H, W), BACK, np.uint32); i = 0
    for n, clip in ui.cmds:
        for k in range(i, i + n, 3): triangle(px, *(ui.verts[j] for j in ui.index[k:k + 3]), clip)
        i += n
    return px
picture = paint(ui); save("1_picture.png", picture)
wires = np.full((H, W), BACK, np.uint32)
for k in range(0, len(ui.index), 3):
    p = [ui.verts[j] for j in ui.index[k:k + 3]]
    for a, b in ((0, 1), (1, 2), (2, 0)):
        n = int(max(abs(p[a][0] - p[b][0]), abs(p[a][1] - p[b][1]), 1)) + 1; wires[np.linspace(p[a][1], p[b][1], n).astype(int).clip(0, H - 1), np.linspace(p[a][0], p[b][0], n).astype(int).clip(0, W - 1)] = p[0][4]
save("2_triangles.png", wires)
q = [(0, 0, 2, 2, rgb(255, 255, 255, 128)), (40, 0, 2, 2, 128 << 24), (40, 40, 2, 2, 128 << 24), (0, 40, 2, 2, 128 << 24)]; full = (0, 0, 64, 64)
twice = [sum(triangle(np.zeros((64, 64), np.uint32), *t, full, rule) for t in ((q[0], q[1], q[2]), (q[0], q[2], q[3]))) - 1600 for rule in (False, True)]
print(f"2. สี่เหลี่ยม 40 x 40 จากสองสามเหลี่ยม: ไม่มีกฎของขอบ วาดซ้ำ {twice[0]} จุด, มีกฎ วาดซ้ำ {twice[1]} จุด")

# ---------- 3. เรียงใหม่ตาม tile ของจอ ----------
X = [0, 0, 1, 2, 0, 0, 0, 4, 8, 16, 64, 32, 0, 16, 0, 64]; Y = [0, 0, 0, 0, 1, 2, 4, 0, 8, 16, 32, 64, 8, 0, 64, 0]
ty, tx = np.mgrid[0:128, 0:128]; where = np.zeros((128, 128), int)
for bit in range(2, 16): where |= (((tx & X[bit]) != 0) ^ ((ty & Y[bit]) != 0)).astype(int) << bit
where //= 4                                                                  # จุดที่ (x, y) ของ tile อยู่ช่องที่เท่าไร
assert sorted(where.ravel()) == list(range(128 * 128))
def to_tiles(px):
    h, w = px.shape; out = np.zeros(h * w, np.uint32)
    for i in range(h // 128):
        for k in range(w // 128): out[(i * (w // 128) + k) * 16384 + where] = px[i * 128:i * 128 + 128, k * 128:k * 128 + 128]
    return out
def from_tiles(mem, w, h):
    px = np.zeros((h, w), np.uint32)
    for i in range(h // 128):
        for k in range(w // 128): px[i * 128:i * 128 + 128, k * 128:k * 128 + 128] = mem[(i * (w // 128) + k) * 16384 + where]
    return px
tiles = to_tiles(picture); save("3_in_memory.png", tiles.reshape(H, W))
print(f"3. จุดข้างกันในภาพ (0,0) (1,0) (2,0) (0,1) อยู่ที่ไบต์ {', '.join(str(where[y, x] * 4) for x, y in ((0, 0), (1, 0), (2, 0), (0, 1)))} ของ tile")

# ---------- 4. หั่นเป็นชิ้น ส่งเฉพาะที่จำเป็น ----------
SCREEN, POOL, GRAIN = 0x1055C20000, 0x2001B8000, 256                         # ที่อยู่สมมุติ: จอ และก้อนที่เกมขอให้เรา
SW, SH = 1280, 768; ACROSS, MENU_ACROSS, MENU_DOWN = SW // 128, W // 128, H // 128
pool, slots = np.zeros(1 << 18, np.uint32), {}                               # slots: ชิ้นไหนอยู่ช่องไหนใน pool แล้ว
def send(tiles):
    """คืนรายการงาน (จาก, ไป, กี่ไบต์, เติมสีไหม) ชิ้นสีเดียวเป็นงานเติมสี ชิ้นที่เคยส่งแล้วใช้ซ้ำ"""
    jobs, new, plain = [], 0, 0
    for i in range(MENU_DOWN): jobs.append((BACK, ((i + 1) * ACROSS + 1) * 65536, MENU_ACROSS * 65536, True))   # ปูพื้นก่อน
    pieces = tiles.reshape(-1, GRAIN // 4); per_row = MENU_ACROSS * 65536 // GRAIN
    for i, p in enumerate(pieces):
        to = ((i // per_row + 1) * ACROSS + 1) * 65536 + i % per_row * GRAIN
        if (p == p[0]).all():
            plain += 1
            if p[0] == BACK: continue
            job = (int(p[0]), to, GRAIN, True)
        else:
            key = p.tobytes()
            if key not in slots: slots[key] = len(slots); pool[slots[key] * len(p):][:len(p)] = p; new += 1
            job = (POOL + slots[key] * GRAIN, to, GRAIN, False)
        f, t, n, fill = jobs[-1]
        if fill == job[3] and t + n == to and len(jobs) > MENU_DOWN and (f == job[0] if fill else f + n == job[0]): jobs[-1] = (f, t, n + GRAIN, fill)   # ต่อกันพอดี: งานเดียว
        else: jobs.append(job)
    return jobs, new, plain, len(pieces)
jobs, new, plain, all_ = send(tiles)
print(f"4. ภาพทั้งใบ {tiles.nbytes // 1024} KB = {all_} ชิ้น: สีเดียว {plain}, ต้องเก็บจริง {new} ชิ้น = {new * GRAIN / 1024:.0f} KB, {len(jobs)} งาน")

# ---------- 5. คำสั่งของชิปกราฟิก ต่อท้ายภาพของเกม ----------
DMA, FILL, COPY, WAIT = 0xC0055000, 0x40300000, 0x60300000, 0x80000000
def commands(jobs): return [w for i, (f, t, n, fill) in enumerate(jobs) for w in (DMA, (FILL if fill else COPY) | (WAIT if i + 1 in (MENU_DOWN, len(jobs)) else 0), f & 0xFFFFFFFF, f >> 32, SCREEN + t & 0xFFFFFFFF, SCREEN + t >> 32, n)]
def chip(words, screen):                                                     # ชิปจำลอง: อ่านทีละ 7 คำ
    for i in range(0, len(words), 7):
        head, how, f0, f1, t0, t1, n = words[i:i + 7]; assert head == DMA; to = ((t1 << 32 | t0) - SCREEN) // 4
        if how & 0x60000000 == 0x40000000: screen[to:to + n // 4] = f0
        else: a = ((f1 << 32 | f0) - POOL) // 4; screen[to:to + n // 4] = pool[a:a + n // 4]
gy, gx = np.mgrid[0:SH, 0:SW]; game = (gx * 90 // SW | (60 + gy * 80 // SH) << 8 | (90 - gy * 50 // SH) << 16 | 255 << 24).astype(np.uint32)
def show(jobs): screen = to_tiles(game); chip(commands(jobs), screen); return from_tiles(screen, SW, SH)
seen = show(jobs); save("4_on_screen.png", seen)
assert (seen[128:128 + H, 128:128 + W] == picture).all() and (seen[:128] == game[:128]).all() and (seen[:, 640:] == game[:, 640:]).all()
print(f"5. {len(jobs) * 7} คำ ({len(jobs) * 28 / 1024:.1f} KB) ชิปทำตามแล้วเมนูบนจอตรงกับภาพทุกจุด และเกมนอกเมนูไม่ถูกแตะ")

# ---------- 6. ภาพถัดไป ----------
for what, buttons in (("กดลง", DOWN), ("ปล่อย", 0), ("กด Cross", CROSS)):
    menu(buttons)
    if buttons == CROSS: menu(buttons)                                       # ภาพที่กด ยังแสดงค่าเดิม ภาพถัดไปถึงเห็นผล
    picture = paint(ui); jobs, new, *_ = send(to_tiles(picture)); assert (show(jobs)[128:128 + H, 128:128 + W] == picture).all()
    print(f"6. {what}: ส่งใหม่ {new} ชิ้น" + (f", GOD MODE = {cheats['GOD MODE']}" if buttons == CROSS else ""))
save("5_after.png", show(jobs)); print(f"ภาพทุกขั้นอยู่ใน {OUT}")
