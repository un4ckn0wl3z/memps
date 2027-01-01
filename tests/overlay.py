"""memps' own code inside a running program, and out again.   python3 tests/overlay.py [folder for screenshots]   (make -C payload host first)"""
import json, os, re, shutil, subprocess, sys, time, urllib.error, urllib.parse, urllib.request
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); fails = []
def check(name, ok, more=""):
    print("ok  " if ok else "FAIL", name, "" if ok else more, flush=True)
    if not ok: fails.append(name)
def http(port, path, form=None):
    try: s, t = 200, urllib.request.urlopen(urllib.request.Request(f"http://127.0.0.1:{port}{path}", None if form is None else urllib.parse.urlencode(form).encode(), {"X-Memps": "1"}), timeout=30).read().decode()
    except urllib.error.HTTPError as e: s, t = e.code, e.read().decode()
    try: return s, json.loads(t)
    except ValueError: return s, t
M = lambda path, **k: http(9778, path, k or ({} if path.endswith(("start", "stop")) else None))
def until(f, secs=30):
    end = time.time() + secs
    while time.time() < end:
        x = M("/api/overlay")[1]
        if f(x): return x
        time.sleep(.05)
    return x
threads = lambda p: len(os.listdir(f"/proc/{p}/task"))
new = lambda p: sum(" rwxp " in l for l in open(f"/proc/{p}/maps"))
subprocess.run(["make", "-s", "-C", ROOT + "/target", "host"], check=True); shutil.rmtree("/tmp/memps-host", ignore_errors=True)
log = open("/tmp/overlay.log", "w"); begin = lambda: (subprocess.Popen([ROOT + "/payload/memps-host"], stdout=log, stderr=subprocess.STDOUT), time.sleep(.7))[0]
g = subprocess.Popen([ROOT + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999"}); m = begin()
try:
    check("not without a game", M("/api/overlay/start")[0] == 400 and M("/api/overlay/box", on=1)[0] == 400 and M("/api/overlay/picture")[0] == 404 and M("/api/overlay")[1]["state"] == "off")
    M("/api/attach", pid=g.pid); n = threads(g.pid); check("starts", M("/api/overlay/start")[0] == 200); check("not twice", M("/api/overlay/start")[0] == 400)
    x = until(lambda x: x["state"] in ("on", "off") and (x["pads"] or x["state"] == "off")); check("is in the game", x["state"] == "on" and x["through"] == "scePadReadState", x)
    check("its thread runs", 20 < x["beats"] < 80 and threads(g.pid) == n + 1, x); check("sees the controller", x["buttons"] == ["L1", "Cross"] and x["pads"] > 20, x)
    x = until(lambda x: x["frames"] > 20); check("sees the pictures", x["screens"] == 2 and (x["width"], x["height"]) == (1920, 1080) and 30 < x["frames"] < 80 and not x["box"], x)
    def shot():
        r = urllib.request.urlopen("http://127.0.0.1:9778/api/overlay/picture"); b = r.read(); return lambda X, Y: tuple(b[54 + (Y // 4) * 1440 + (X // 4) * 3:][:3][::-1]), b[:2], len(b)
    at_, magic, size = shot(); good = lambda X, Y: at_(X, Y) == (X // 4 * 4 // 8, Y // 4 * 4 // 5, 0); check("the picture, put together from its tiles", magic == b"BM" and size == 54 + 1440 * 270 and all(good(X, Y) for X in range(0, 1920, 36) for Y in range(0, 1080, 28)), (at_(0, 0), at_(400, 300), at_(1900, 1000)))
    check("a box", M("/api/overlay/box", on=1)[0] == 200); x = until(lambda x: x["drawn"] > 20); at_ = shot()[0]; inside = lambda X, Y: 128 <= X < 640 and 128 <= Y < 384
    check("the box is where it should be, and nowhere else", x["left_out"] == 0 and x["box"] and all((at_(X, Y) == (255, 160, 32)) if inside(X, Y) else good(X, Y) for X in range(0, 1920, 36) for Y in range(0, 1080, 28)), (x, at_(130, 130), at_(700, 130)))
    M("/api/overlay/box", on=0); time.sleep(.2); d = M("/api/overlay")[1]["drawn"]; time.sleep(.2); check("no box any more", M("/api/overlay")[1]["drawn"] == d)
    check("the game goes on", http(9779, "/do/shoot", {})[1]["ammo"] == 23); at = x["memory"]
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "inside", "arguments": {}}}).encode()
    a = json.loads(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9778/mcp", body, {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"})).read()); check("mcp: may look", '"on"' in a["result"]["content"][0]["text"], a)
    fn = next(l.split()[0] for l in subprocess.run(["nm", ROOT + "/target/target-host"], capture_output=True, text=True).stdout.splitlines() if l.endswith(" t shoot")); base = next(l.split("-")[0] for l in open(f"/proc/{g.pid}/maps") if "target-host" in l)
    c = M("/api/calls/start", a="%X" % (int(fn, 16) + int(base, 16)), seconds=2, name="x"); time.sleep(.4); http(9779, "/do/shoot", {}); time.sleep(.4); r = M("/api/calls")[1]; check("who calls it works beside it", c[0] == 200 and r["calls"] >= 1, (c, str(r)[:300])); M("/api/calls/stop"); time.sleep(2)
    M("/api/overlay/stop"); x = until(lambda x: x["state"] == "off"); time.sleep(.2); check("out again", x["said"] == "taken out again" and threads(g.pid) == n and not x["buttons"] and not x["frames"], x)
    for i in range(3):
        M("/api/overlay/start"); x = until(lambda x: x["state"] in ("on", "off") and (x["beats"] or x["state"] == "off")); check("again, in the same memory", x["state"] == "on" and x["memory"] == at and new(g.pid) == 1, (x, at, new(g.pid)))
        if i < 2: M("/api/overlay/stop"); until(lambda x: x["state"] == "off")
    m.kill(); m.wait(); time.sleep(.5); check("the game outlives memps", g.poll() is None and http(9779, "/state")[0] == 200 and threads(g.pid) == n + 1)
    m = begin(); M("/api/attach", pid=g.pid); M("/api/overlay/start"); x = until(lambda x: x["state"] in ("on", "off") and (x["beats"] or x["state"] == "off")); check("a new memps takes over", x["state"] == "on" and x["memory"] == at and threads(g.pid) == n + 1, (x, threads(g.pid)))
    M("/api/attach", pid=0); time.sleep(.3); check("leaves with the game let go", threads(g.pid) == n and M("/api/overlay")[1]["state"] == "off"); M("/api/attach", pid=g.pid)
    M("/api/overlay/start"); until(lambda x: x["state"] == "on"); g.kill(); g.wait(); x = until(lambda x: x["state"] == "off"); check("the game ends", x["said"] == "the game has ended", x)
    g = subprocess.Popen([ROOT + "/kb/lab/minigame.elf"], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, env={**os.environ, "TITLE_ID": "LABS00001"}); time.sleep(.3); M("/api/attach", pid=g.pid); M("/api/overlay/start"); x = until(lambda x: x["state"] == "off"); check("a game without a controller: says so", "no pointer" in x["said"] and g.poll() is None, x)
    M("/api/quit", x=1); m.wait(10); g.kill(); g = subprocess.Popen([ROOT + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999"}); m = subprocess.Popen([ROOT + "/payload/memps-host"], stdout=log, stderr=subprocess.STDOUT, env={**os.environ, "ODD_END": "1"}); time.sleep(.7)
    M("/api/attach", pid=g.pid); M("/api/overlay/start"); x = until(lambda x: x["state"] in ("on", "off") and (x["beats"] or x["state"] == "off")); check("a game whose file has more than is loaded", x["state"] == "on", x)
    if len(sys.argv) > 1:
        M("/api/attach", pid=0); g.kill(); g = subprocess.Popen([ROOT + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999"}); time.sleep(.3); M("/api/attach", pid=g.pid)
        from playwright.sync_api import sync_playwright
        with sync_playwright() as pw:
            w = pw.chromium.launch().new_page(viewport={"width": 1100, "height": 900}, device_scale_factor=2); bad = []; w.on("pageerror", lambda e: bad.append(str(e))); w.goto("http://127.0.0.1:9778"); w.locator("#insb").click(); w.locator("#insg").click(); w.wait_for_selector("text=L1 + Cross"); w.wait_for_timeout(1300)
            check("page: shows it", w.locator("#insg").inner_text() == "Take it out" and "came by" in w.locator("#insi").inner_text(), w.locator("#ins").inner_text()); w.locator("#ins").screenshot(path=sys.argv[1] + "/inside.png")
            check("page: no box before the picture", w.locator("#insk").is_disabled()); w.locator("#insf").click(); w.wait_for_selector("#insq:visible"); w.locator("#insk").click(); w.wait_for_selector("text=Take the box away"); w.wait_for_timeout(700); w.locator("#insf").click(); w.wait_for_timeout(900); w.locator("#ins").screenshot(path=sys.argv[1] + "/inside.png"); check("page: the box", M("/api/overlay")[1]["box"] and "2 screens of 1920" in w.locator("#inss").inner_text()); w.locator("#insk").click(); w.wait_for_timeout(500); check("page: no box any more", not M("/api/overlay")[1]["box"])
            w.set_viewport_size({"width": 390, "height": 800}); w.wait_for_timeout(600); check("page: fits a phone", w.evaluate("document.documentElement.scrollWidth") <= 390 and not bad, bad); w.screenshot(path=sys.argv[1] + "/inside-phone.png")
            w.locator("#insg").click(); w.wait_for_selector("text=Taken out again")
    M("/api/quit", x=1); m.wait(10); check("memps ends", True)
finally:
    g.kill(); m.kill(); t = open("/tmp/overlay.log").read()
    if "Sanitizer" in t or "runtime error" in t: print(t[-5000:]); fails.append("sanitizer")
    if fails: print(t[-3000:])
print(f"\n{len(fails)} failed"); sys.exit(bool(fails))
