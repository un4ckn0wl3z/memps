#!/usr/bin/env python3
"""The app for Windows, with its window, against a made-up GitHub and a made-up console: finds a game, ticks cheats, makes
the file, sends it. Runs in CI on Windows, and on Linux under xvfb. With --run (Linux, built with TRAINER_ELF=payload/trainer-host)
the file it made is started, too, and has to put its menu into the practice game.
    python tests/app.py app/target/release/ps-cheat-menu-generator.exe"""
import hashlib, http.server, json, os, re, shutil, socket, struct, subprocess, sys, tempfile, threading, time, urllib.request
app, run = os.path.abspath(sys.argv[1]), "--run" in sys.argv; R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
d = tempfile.mkdtemp(); save = os.path.join(d, "out"); os.makedirs(save); MARK, ROOM = b"MEMPS-TRAINER-DATA-1", 256 * 1024
bad = 0
def check(what, ok, more=""):
    global bad; bad += not ok; print(("ok   " if ok else "FAIL ") + what + ("" if ok else f"  {more}"), flush=True)

# ---- what GitHub would say ----
at, was = "1000", "00"
if run:
    sym = {l.split()[-1]: l.split()[0] for l in subprocess.run(["nm", R + "/target/target-host"], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}; at = sym["hurt"]
    f = open(R + "/target/target-host", "rb").read(); sec = [l.split() for l in subprocess.run(["objdump", "-h", R + "/target/target-host"], capture_output=True, text=True).stdout.splitlines() if " .text " in l][0]; was = f[int(at, 16) - int(sec[3], 16) + int(sec[5], 16):][:1].hex()
mod = lambda name, off, note="", on="C3", w="00": {"name": name, "type": "checkbox", "description": note, "memory": [{"offset": off, "on": on, "off": w}]}
blood = json.dumps({"name": "Practice: the \"Game\" & <b>ไทย</b>", "id": "CUSA99999", "version": "01.00", "process": "eboot.bin", "credits": ["Someone"], "mods": [mod("No damage", at, "Nothing hurts you", w=was), mod("Master Code", "2000"), mod("Needs it (Requires Master Code)", "2004"), mod("Alone", "3000"), mod("Broken", "zz")]})
shn = '<?xml version="1.0" encoding="utf-16"?><Trainer Game="Practice" Moder="A &amp; B" Cusa="CUSA99999" Version="0.90" Process="eboot.bin"><Cheat Text="Old &amp; gold" Description=""><Cheatline><Offset>10</Offset><Section>0</Section><ValueOn>C3</ValueOn><ValueOff>00-11</ValueOff></Cheatline></Cheat></Trainer>'.encode("utf-16")
new = b"\x7fELF newer" + MARK + bytes(4 + ROOM) + b"end"
NET = {"raw/TeeKay87/HEN-Cheats-Collection/HEAD/json.txt": "CUSA99999_01.00_a.json=Practice: Game\nPPSA00002_01.00.json=Other Game\nCUSA00003_01.00.json=Zebra\n", "raw/TeeKay87/HEN-Cheats-Collection/HEAD/json/CUSA99999_01.00_a.json": blood,
    "raw/TeeKay87/HEN-Cheats-Collection/HEAD/json/PPSA00002_01.00.json": "{", "raw/etaHEN/PS5_Cheats/HEAD/shn.txt": "CUSA99999_00.90.shn=x\n", "raw/etaHEN/PS5_Cheats/HEAD/shn/CUSA99999_00.90.shn": shn,
    "api/repos/me/own/git/trees/dev?recursive=1": json.dumps({"tree": [{"type": "blob", "path": "deep er/CUSA00009_v1.00_mine.json"}, {"type": "tree", "path": "x"}]})}
if not run: NET |= {"api/repos/un4ckn0wl3z/memps/releases/latest": json.dumps({"tag_name": "v99.0.0", "assets": [{"name": "trainer-blank.elf"}]}), "un4ckn0wl3z/memps/releases/download/v99.0.0/trainer-blank.elf": new, "un4ckn0wl3z/memps/releases/download/v99.0.0/SHA256SUMS": hashlib.sha256(new).hexdigest() + "  trainer-blank.elf\n"}
asked = []
class Hub(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        p = self.path[1:]; asked.append(p); b = NET.get(p); self.send_response(200 if b is not None else 404); b = b.encode() if isinstance(b, str) else b or b"no"; self.send_header("Content-Length", len(b)); self.end_headers(); self.wfile.write(b)
hub = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Hub); threading.Thread(target=hub.serve_forever, daemon=True).start()
ps5 = socket.create_server(("127.0.0.1", 0)); got = []
def console():
    while True:
        c, _ = ps5.accept(); b = b""
        while x := c.recv(65536): b += x
        got.append(b); c.close()
threading.Thread(target=console, daemon=True).start()

# ---- what a hand would do ----
js = """
const nap = ms => new Promise(r => setTimeout(r, ms)), out = {}, all = q => [...document.querySelectorAll(q)], body = () => document.body.innerText;
const till = async (what, f) => { for (let i = 0; i < 150; i++) { const v = f(); if (v) return v; await nap(100); } throw new Error('waited for ' + what + ':\\n' + body()); };
const button = (t, q = 'button') => till(t, () => all(q).find(b => b.textContent.trim().startsWith(t) && !b.disabled)), click = async (t, q) => { (await button(t, q)).click(); await nap(250); };
const type = async (q, v, how) => { const e = await till(q, () => document.querySelector(q)); e.value = v; e.dispatchEvent(new Event(how, { bubbles: true })); await nap(300); };
const pick = async (q, n) => { const e = document.querySelector(q); e.value = n; e.dispatchEvent(new Event('change', { bubbles: true })); await nap(300); }, ticks = () => all('.che input').map(x => +x.checked).join('');
try {
  out.style = getComputedStyle(document.body).backgroundColor;
  await till('games', () => all('.game').length === 3); await till('calm', () => !document.querySelector('footer span').textContent); await nap(500); out.list = all('.game').map(g => g.innerText); out.first = document.querySelector('main').innerText; out.foot = document.querySelector('footer').innerText;
  await click('PS5', '.seg button'); out.ps5 = all('.game').length; await click('All', '.seg button');
  await type('#q', 'pract 99999', 'input'); out.found = all('.game').length; await type('#q', 'nothing like it', 'input'); out.none = document.querySelector('.games').innerText; await type('#q', '', 'input');
  await click('Other Game', '.game'); await till('an error', () => document.querySelector('.say.bad')); out.broken = document.querySelector('.say').innerText;
  await click('Practice', '.game'); await till('cheats', () => all('.che').length === 4); out.cheats = document.querySelector('main').innerText; out.bold = all('main b').length; out.t0 = ticks();
  await click('None', 'main button'); out.t1 = ticks(); out.off = document.querySelector('#make').disabled; all('.che input')[2].click(); await nap(300); out.t2 = ticks(); all('.che input')[1].click(); await nap(300); out.t3 = ticks(); all('.che input')[0].click(); all('.che input')[3].click(); await nap(300); out.t4 = ticks();
  await click('Create menu'); await till('a file', () => body().includes('Made CUSA99999')); out.made = document.querySelector('.say').innerText;
  await click('Send to PS5'); out.ask = body(); await type('#ps5', '127.0.0.1', 'change'); await type('[aria-label=Port]', '1', 'change'); await click('Close settings'); await click('Send to PS5'); await till('a refusal', () => document.querySelector('.say.bad')); out.refused = document.querySelector('.say').innerText;
  await click('Settings'); await type('[aria-label=Port]', 'PORT', 'change'); await click('Close settings'); await click('Send to PS5'); await till('sent', () => body().includes('Sent.')); 
  await pick('main select', 1); await till('the other', () => body().includes('Old & gold')); out.old = document.querySelector('main').innerText; all('.kinds input')[1].click(); await nap(300); out.kind = document.querySelector('.kinds .on').innerText; await click('Create web trainer'); await till('a file', () => body().includes('Made CUSA99999_0.90'));
  out.busy = ''; const junk = setInterval(() => { window.junk = Array.from({ length: 3000 }, () => new Array(300).fill({})); }, 1); /* answers must not get lost when the browser clears its memory */
  for (let n = 0; n < 40; n++) { document.querySelector('#make').click(); await nap(40); const t = (await till('an answer', () => document.querySelector('.say'))).innerText; if (!t.includes('Made ')) out.busy += t; } clearInterval(junk); window.junk = 0;
  await click('Settings'); await type('#add', 'nobody/nothing', 'input'); await click('Add'); await till('no', () => body().includes('no public repository nobody/nothing')); await type('#add', 'https://github.com/me/own/tree/dev', 'input'); await click('Add'); await till('yes', () => body().includes('me/own@dev: 1 files')); out.more = all('.game').length; out.sources = all('.src').map(x => x.innerText);
  all('.src')[1].querySelector('button').click(); await nap(300); out.left = all('.src').length; await click('Back to the usual'); await till('calm', () => !document.querySelector('footer span').textContent); await nap(300); out.usual = all('.src').length; out.wide = document.documentElement.scrollWidth <= innerWidth;
} catch (e) { out.error = '' + e; }
return out;""".replace("PORT", str(ps5.getsockname()[1]))
open(os.path.join(d, "t.js"), "w", encoding="utf-8").write(js); to = os.path.join(d, "out.json"); data = os.path.join(d, "data")
env = dict(os.environ, PSCMG_DATA=data, PSCMG_GITHUB=f"http://127.0.0.1:{hub.server_port}", PSCMG_SAVE=save, PSCMG_TEST=os.path.join(d, "t.js"), PSCMG_TEST_OUT=to); env.pop("HTTP_PROXY", None); env.pop("http_proxy", None)
p = subprocess.Popen([app], env=env)
try:
    for _ in range(180):
        time.sleep(1)
        if p.poll() is not None: sys.exit(f"it stopped: {p.returncode}")
        if os.path.exists(to) and os.path.getsize(to): break
    else: sys.exit("the page never answered")
    time.sleep(.3); raw = open(to, encoding="utf-8").read(); o = json.loads(raw) if raw[:1] == "{" else sys.exit(raw)
    if shot := os.environ.get("SHOT"): subprocess.run(["import", "-window", "root", shot])
finally: p.kill()
check("the whole way", "error" not in o, o.get("error")); g = lambda k: o.get(k, "")
check("looks as it should", g("style") == "rgb(14, 17, 22)" and g("wide"), g("style"))
check("the games by name", [x.split("\n")[0] for x in g("list")] == ["Other Game", "Practice: Game", "Zebra"] and "and 1 more" in g("list")[1] and "PS5" in g("list")[0], g("list"))
check("search", (g("ps5"), g("found")) == (1, 1) and "Nothing found" in g("none"), (g("ps5"), g("found"), g("none")))
check("a broken file is said", "complete JSON" in g("broken"), g("broken"))
check("the cheats of a file", all(x in g("cheats") for x in ('Practice: the "Game" & <b>ไทย</b>', "CUSA99999 · version 01.00 · cheats by Someone", "Nothing hurts you", "Goes on together with “Master Code”", "1 that can't be used", "4 of 4")) and not g("bold"), g("cheats"))
check("a master code goes along", (g("t0"), g("t1"), g("off"), g("t2"), g("t3"), g("t4")) == ("1111", "0000", True, "0110", "0000", "1001"), [g(f"t{i}") for i in range(5)])
check("no answer gets lost", o.get("busy") == "", g("busy")[:200]); check("sending", "Write down the address" in g("ask") and "nothing takes files on port 1" in g("refused") and len(got) == 1, (g("refused"), len(got)))
check("an old kind of file, another version", "Old & gold" in g("old") and "version 0.90 · cheats by A & B" in g("old"), g("old"))
check("collections", (g("more"), g("left"), g("usual")) == (4, 3, 4) and "1 files" in g("sources")[-1], (g("more"), g("left"), g("usual"), g("sources")))
def inside(b): i = b.index(MARK); n = struct.unpack_from("<I", b, i + 20)[0]; return b[i + 24:i + 24 + n].decode(), b[:i + 20] + bytes(4) + bytes(n) + b[i + 24 + n:]
m = open(os.path.join(save, "CUSA99999_01.00_menu.elf"), "rb").read(); t, blank = inside(m); l = t.split("\n")
check("the file", l[0].startswith("info title_id=CUSA99999&name=eboot.bin&module=eboot.bin&version=01.00&game=Practice") and l[0].endswith("&menu=1") and len(l) == 3 and "name=No+damage" in l[1] and "name=Alone" in l[2], t)
check("the same was sent", got and got[0] == m)
t2, _ = inside(open(os.path.join(save, "CUSA99999_0.90_trainer.elf"), "rb").read()); check("one with a page", "9780" in g("kind") and "menu=1" not in t2 and "Old+%26+gold" in t2, t2)
if not run: check("a newer engine is fetched and used", "memps 99.0.0, up to date" in g("foot") and blank == new, g("foot"))
else:
    shutil.rmtree("/tmp/memps-trainer-host", ignore_errors=True); exe = os.path.join(save, "CUSA99999_01.00_menu.elf"); os.chmod(exe, 0o755); P = []
    hit = lambda: json.loads(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9779/do/hit", data=b"")).read())["health"]
    ask = lambda u, **k: urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9780" + u, data=urllib.parse.urlencode(k).encode() if k else None, headers={"X-Memps": "1"})).read().decode()
    try:
        P.append(subprocess.Popen([R + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999"}, stdout=subprocess.DEVNULL)); time.sleep(.5); P.append(subprocess.Popen([exe], stdout=subprocess.DEVNULL, env={**os.environ, "TRAINER_PAGE": "1"}))
        for _ in range(40):
            time.sleep(.5)
            try: s = json.loads(ask("/api/overlay"))
            except OSError: continue
            if s["menu"] == "ready": break
        check("it puts its menu into the game", s["menu"] == "ready", s); c = json.loads(ask("/api/cheats")); check("with its cheats, all off", [(x["name"], x["on"]) for x in c] == [("No damage", False), ("Alone", False)], c)
        a = hit(); b = hit(); ask("/api/cheats/on", id=c[0]["id"], v=1); x, y = hit(), hit(); check("and they work", a > b == x == y, (a, b, x, y))
    finally: [q.kill() for q in P]
print(f"{bad} failed"); sys.exit(bool(bad))
