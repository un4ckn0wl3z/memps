"""From a value to the function that changes it, and to a hook for the player alone, on the practice game of kb/lab.
   python3 tests/buddy.py [folder for screenshots]   builds nothing: make -C payload host first"""
import json, os, re, shutil, subprocess, sys, time, urllib.error, urllib.parse, urllib.request
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); LAB = ROOT + "/kb/lab/"; fails = []
def check(name, ok, more=""):
    print("ok  " if ok else "FAIL", name, "" if ok else more)
    if not ok: fails.append(name)
names = {l.split()[1]: int(l.split()[0], 16) for l in open(LAB + "names.txt")}; back = {v: k for k, v in names.items()}; BASE = 0x200000
shutil.rmtree("/tmp/memps-host", ignore_errors=True)
play = lambda: subprocess.Popen([LAB + "minigame.elf"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1, env={**os.environ, "TITLE_ID": "LABS00001"}); g = play()
see = lambda: [json.loads(g.stdout.readline()) for _ in range(2)]
def do(c): g.stdin.write(c); g.stdin.flush(); return see()
see(); log = open("/tmp/buddy.log", "w"); m = subprocess.Popen([ROOT + "/payload/memps-host"], stdout=log, stderr=subprocess.STDOUT); time.sleep(.7)
def M(path, **k):
    try: s, t = 200, urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9778" + path, urllib.parse.urlencode(k).encode() if k else None, {"X-Memps": "1"}), timeout=30).read().decode()
    except urllib.error.HTTPError as e: s, t = e.code, e.read().decode()
    try: return s, json.loads(t)
    except ValueError: return s, t
def found():
    while True:
        b = M("/api/buddy")[1]
        if not b["busy"]: return b
        time.sleep(.03)
E = lambda n: "eboot.bin+%X" % (names[n] - BASE); fn = lambda q: back.get(int(q["f"], 16))
#  value    type  the way to the player's                    the function  how      key  who else still loses it
WAYS = [("health", "f32", f"[[[{E('parts')}]+50]+110]+50", "box_set", "lower", "h", "s"), ("stamina", "f32", f"[[{E('parts')}]+90]+3C8", "stamina_change", "below", "r", "r"),
        ("focus", "f32", f"[[[{E('parts')}]+C0]+2F0]+58", "ability_use", "always", "f", "f"), ("clip", "i32", f"[[[{E('player')}]+2A0]+328]+14", "weapon_use", "above", "s", "h"), ("cash", "i64", f"[{E('player')}]+2A8", "pay", "above", "b", "")]
try:
    M("/api/attach", pid=g.pid); check("nothing yet", M("/api/buddy")[1]["rows"] == [] and M("/api/buddy/start", id=99)[0] == 400)
    for n, t, w, *_ in WAYS: M("/api/table/add", a=w, type=t, label=n)
    M("/api/table/add", a=next(l.split("-")[0] for l in open(f"/proc/{g.pid}/maps") if " rw-p " in l and "[" not in l), type="i32", label="loose"); rows = {r["label"]: r for r in M("/api/table")[1]["rows"]}
    check("without a way it says so", "save the value first" in M("/api/buddy/start", id=rows["loose"]["id"])[1])
    for n, t, w, want, how, key, other in WAYS:
        check(f"{n}: starts", M("/api/buddy/start", id=rows[n]["id"]) == (200, 0)); b = found(); top = [fn(q) for q in b["rows"]]
        check(f"{n}: {want} is among the first two", want in top[:2], top); check(f"{n}: none of the 78 others with such a field", not any(re.search("_(step|fill)$", x or "") for x in top) and b["functions"] > 100, top)
        q = next(q for q in b["rows"] if fn(q) == want)
        if n in ("health", "stamina", "cash"):
            check(f"{n}: listens", M("/api/buddy/watch", i=q["i"], f=q["f"], seconds=4) == (200, 0)); time.sleep(.9); [(do(key), time.sleep(.05)) for _ in range(3)]
            if n == "stamina": do("z"); time.sleep(.05)
            time.sleep(.3); told = next(x for x in M("/api/buddy")[1]["rows"] if x["f"] == q["f"])["told"]; check(f"{n}: knows how it is told", told and told["suggest"] == how, told); M("/api/calls/stop", x=1); time.sleep(.4)
        do("l"); r = M("/api/buddy/hook", i=q["i"], f=q["f"], how=how); check(f"{n}: a hook, switched off", r[0] == 200 and next(p for p in M("/api/patches")[1] if p["id"] == r[1])["state"] == "off", r)
        x = do(key); y = do(key); check(f"{n}: went down before", y[0][n] < x[0][n], (x, y)); check(f"{n}: on", M("/api/patch/on", id=r[1], v=1)[0] == 200)
        x = do(key); y = do(key); check(f"{n}: stays for the player", x[0][n] == y[0][n], (x, y))
        if other: x = do(other); y = do(other); check(f"{n}: goes down for the enemy", y[1][n] < x[1][n], (x, y))
        M("/api/patch/del", id=r[1]); x = do(key); y = do(key); check(f"{n}: off again", y[0][n] < x[0][n], (x, y)); [do(k) for k in "mmmmzzzzzzl"]
    check("bad ones", M("/api/buddy/hook", i=0, f="1234", how="below")[0] == 400 and M("/api/buddy/hook", i=q["i"], f=q["f"], how="x")[0] == 400 and M("/api/buddy/watch", i=50, f="1")[0] == 400)
    M("/api/attach", pid=0); check("forgets it with the game", M("/api/buddy")[1]["rows"] == [] and g.poll() is None); g.kill(); g = play(); see(); M("/api/attach", pid=g.pid); rows = {r["label"]: r for r in M("/api/table")[1]["rows"]} # anew, as this small game has few gaps
    rpc = lambda name, /, **a: json.loads(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9778/mcp", json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": name, "arguments": a}}).encode(), {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"})).read())["result"]
    r = rpc("code_of_value", id=rows["stamina"]["id"]); a = json.loads(r["content"][0]["text"]); check("mcp: finds it in one call", not r["isError"] and fn(a["rows"][0]) == "stamina_change", r)
    r = rpc("propose_protection", row=0, function=a["rows"][0]["f"], how="below", name="Endless stamina"); p = M("/api/patches")[1][-1]; check("mcp: proposes, off", not r["isError"] and p["name"] == "AI: Endless stamina" and p["state"] == "off", (r, p))
    M("/api/patch/del", id=p["id"])
    if len(sys.argv) > 1:
        from playwright.sync_api import sync_playwright
        with sync_playwright() as pw:
            w = pw.chromium.launch().new_page(viewport={"width": 1100, "height": 1000}, device_scale_factor=2); bad = []; w.on("pageerror", lambda e: bad.append(str(e))); w.goto("http://127.0.0.1:9778"); row = w.locator("#t tr", has=w.locator("input[value='stamina']")); w.wait_for_timeout(1200)
            w.locator("#t tbody tr").nth(1).get_by_text("What changes it").click(); w.wait_for_selector("#budl .che"); w.wait_for_timeout(500); w.locator("#budl .che").nth(0).get_by_text("Listen", exact=True).click(); w.wait_for_timeout(1200); [(do(k), time.sleep(.1)) for k in "rrz"]
            w.locator("#bud").screenshot(path=sys.argv[1] + "/buddy.png"); w.wait_for_selector("text=Below 0 it takes something off"); check("page: chooses what fits", w.locator("#budl select").nth(0).input_value() == "below"); w.locator("#bud").screenshot(path=sys.argv[1] + "/buddy.png"); M("/api/calls/stop", x=1); w.wait_for_timeout(1200)
            n0 = len(M("/api/patches")[1]); w.locator("#budl .che").nth(1).get_by_text("Put on the list").click(); w.wait_for_timeout(900); check("page: on the list", len(M("/api/patches")[1]) == n0 + 1 and w.locator("#chg").is_visible(), w.inner_text("body")[:1500])
            w.set_viewport_size({"width": 390, "height": 800}); w.wait_for_timeout(700); check("page: fits a phone", w.evaluate("document.documentElement.scrollWidth") <= 390 and not bad, bad); w.locator("#bud").screenshot(path=sys.argv[1] + "/buddy-phone.png")
finally:
    g.kill(); m.kill(); t = open("/tmp/buddy.log").read()
    if "Sanitizer" in t or "runtime error" in t: print(t[-5000:]); fails.append("sanitizer")
print(f"\n{len(fails)} failed"); sys.exit(bool(fails))
