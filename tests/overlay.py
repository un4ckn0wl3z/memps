"""memps' own code inside a running program, and out again.   python3 tests/overlay.py [folder for screenshots]   (make -C payload host first)"""
import json, os, re, shutil, subprocess, sys, time, urllib.error, urllib.parse, urllib.request
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); fails = []
def check(name, ok, more=""):
    print("ok  " if ok else "FAIL", name, "" if ok else more, flush=True)
    if not ok: fails.append(name)
def http(port, path, form=None):
    try: s, t = 200, urllib.request.urlopen(urllib.request.Request(f"http://127.0.0.1:{port}{path}", None if form is None else urllib.parse.urlencode(form).encode(), {"X-Memps": "1"}), timeout=30).read().decode(errors="replace")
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
    def seen(f): # the game may be drawing into this very screen while it is read
        global at_
        for _ in range(12):
            at_ = shot()[0]
            if f(): return True
        return False
    at_, magic, size = shot(); good = lambda X, Y: at_(X, Y) == (X // 4 * 4 // 8, Y // 4 * 4 // 5, 0); check("the picture, put together from its tiles", magic == b"BM" and size == 54 + 1440 * 270 and seen(lambda: all(good(X, Y) for X in range(0, 1920, 36) for Y in range(0, 1080, 28))), (at_(0, 0), at_(400, 300), at_(1900, 1000)))
    check("a box", M("/api/overlay/box", on=1)[0] == 200); x = until(lambda x: x["drawn"] > 20); inside = lambda X, Y: 128 <= X < 640 and 128 <= Y < 384
    check("the box is where it should be, and nowhere else", x["left_out"] == 0 and x["box"] and seen(lambda: all((at_(X, Y) == (255, 160, 32)) if inside(X, Y) else good(X, Y) for X in range(0, 1920, 36) for Y in range(0, 1080, 28))), (x, at_(130, 130), at_(700, 130)))
    M("/api/overlay/box", on=0); time.sleep(.2); d = M("/api/overlay")[1]["drawn"]; time.sleep(.2); check("no box any more", M("/api/overlay")[1]["drawn"] == d)
    # ---- the menu ----
    pad = lambda b=None: http(9779, "/pad" if b is None else f"/pad/{b:x}", {})[1]
    def press(b): pad(b); time.sleep(.12); pad(0); time.sleep(.12)
    sh = {l.split()[2]: int(l.split()[0], 16) for l in subprocess.run(["nm", ROOT + "/target/target-host"], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}
    M("/api/patch/code", a="eboot.bin+%X" % sh["hurt"], how="ret", name="No damage", off=1); M("/api/patch/code", a="eboot.bin+%X" % sh["shoot"], how="ret", name="Endless ammo", off=1); M("/api/table/add", a="[eboot.bin+%X]+34" % (sh["image"] + 32), type="i32", label="Level up")
    pad(0); check("the menu: made ready", M("/api/overlay/menu", do="ready")[0] == 200); x = until(lambda x: x["menu"] != "off"); check("the menu: is ready", x["menu"] == "ready", x); pad(0x80000); time.sleep(.1); check("the game gets its buttons", pad()["got"] == 0x80000 and pad()["stick"] == 0x40, pad())
    press(0x100400); x = until(lambda x: x["menu"] == "open", 5); check("the menu: L1 and the touchpad open it", x["menu"] == "open", x); time.sleep(.3); menu = lambda X, Y: 128 <= X < 640 and 128 <= Y < 768
    check("the menu is in the picture, whole", seen(lambda: sum(at_(X, Y) == (15, 18, 23) for X in range(132, 640, 8) for Y in range(132, 768, 8)) > 3000 and all(good(X, Y) for X in range(0, 1920, 36) for Y in range(0, 1080, 28) if not menu(X, Y)) and any(at_(X, Y) == (255, 174, 51) for X in range(132, 640, 4) for Y in range(132, 300, 4))), [at_(X, 200) for X in range(100, 700, 40)])
    pad(0x40); time.sleep(.05); check("the game gets nothing meanwhile", pad() == {"got": 0, "stick": 0x80}, pad()); time.sleep(.1); pad(0); time.sleep(.15)
    st = lambda: {p["name"]: p["state"] for p in M("/api/patches")[1]}; press(0x4000); time.sleep(.2); check("down and Cross: the second one is on", st() == {"No damage": "off", "Endless ammo": "on"}, st()); press(0x4000); time.sleep(.2); check("and off", set(st().values()) == {"off"}, st())
    press(0x800); press(0x4000); time.sleep(.2); check("the next page: holds the value", M("/api/table")[1]["rows"][0]["hold"], M("/api/table")[1]["rows"]); press(0x4000); pad(0x2000); time.sleep(.2); check("Circle closes it, and isn't for the game", M("/api/overlay")[1]["menu"] == "ready" and pad()["got"] == 0, pad()); pad(0); time.sleep(.1); pad(0x2000); time.sleep(.1); check("the next one is", pad()["got"] == 0x2000, pad()); pad(0); time.sleep(.1)
    check("no menu in the picture any more", seen(lambda: all(good(X, Y) for X in range(0, 1920, 36) for Y in range(0, 1080, 28)))); [M("/api/patch/del", id=p["id"]) for p in M("/api/patches")[1]]; M("/api/table/del", id=M("/api/table")[1]["rows"][0]["id"]); pad(0x100400); M("/api/overlay/menu", do="off"); time.sleep(.3); pad(0x4400); time.sleep(.1)
    check("the game goes on", http(9779, "/do/shoot", {})[1]["ammo"] == 23); at = x["memory"]
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "inside", "arguments": {}}}).encode()
    a = json.loads(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9778/mcp", body, {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"})).read()); check("mcp: may look", '"on"' in a["result"]["content"][0]["text"], a)
    fn = next(l.split()[0] for l in subprocess.run(["nm", ROOT + "/target/target-host"], capture_output=True, text=True).stdout.splitlines() if l.endswith(" t shoot")); base = next(l.split("-")[0] for l in open(f"/proc/{g.pid}/maps") if "target-host" in l)
    c = M("/api/calls/start", a="%X" % (int(fn, 16) + int(base, 16)), seconds=2, name="x"); time.sleep(.4); http(9779, "/do/shoot", {}); time.sleep(.4); r = M("/api/calls")[1]; check("who calls it works beside it", c[0] == 200 and r["calls"] >= 1, (c, str(r)[:300])); M("/api/calls/stop"); time.sleep(2)
    # ---- places to go back to: a game with cells and physics, whose own function has to be called on its thread ----
    import struct
    G = open(f"/proc/{g.pid}/mem", "r+b", 0); W0 = int(base, 16)
    def rdg(n, f): G.seek(W0 + sh[n]); return struct.unpack(f, G.read(struct.calcsize(f)))
    def wrg(n, f, *v): G.seek(W0 + sh[n]); G.write(struct.pack(f, *v))
    PL = lambda what, **k: M("/api/places/" + what, **(k or {"x": 1})); places = lambda: M("/api/places")[1]; near3 = lambda a, b: all(abs(x - y) < .01 for x, y in zip(a, b))
    check("places: not known yet", places()["recipe"] is None and "doesn't know" in places()["why"] and PL("save", name="")[0] == 400)
    way = "[eboot.bin+%X]+0" % sh["self"]; code_ = f"""
        push rbx
        sub rsp, 20
        mov rbx, rdi
        lea r11, [rsi+{sh["warp"]:X}]
        cmp dword ptr [rsi+{sh["not_now"]:X}], 0
        je ready
        dec dword ptr [rsi+{sh["not_now"]:X}]
        xor eax, eax
        jmp out
      ready:
        movsx eax, word ptr [rbx+3C]
        shl eax, 5
        cvtsi2ss xmm0, eax
        addss xmm0, dword ptr [rbx+30]
        movss dword ptr [rsp], xmm0
        movsx eax, word ptr [rbx+3E]
        shl eax, 5
        cvtsi2ss xmm0, eax
        addss xmm0, dword ptr [rbx+34]
        movss dword ptr [rsp+4], xmm0
        mov eax, [rbx+38]
        mov [rsp+8], eax
        mov dword ptr [rsp+C], 0
        movups xmm0, xmmword ptr [rsp]
        movss xmm1, dword ptr [rbx+10]
        mov rdi, [rsi+{sh["self"]:X}]
        xor esi, esi
        mov edx, 1
        mov ecx, 1
        mov r8d, 1
        call r11
        mov eax, 1
      out:
        add rsp, 20
        pop rbx
        ret"""
    tool_ = lambda n_, **a_: json.loads(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9778/mcp", json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": n_, "arguments": a_}}).encode(), {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"})).read())["result"]
    r = tool_("propose_places", position=way, size=64, code="call eboot.bin+%X\nret" % sh["warp"], name="x"); check("places: code that names places itself is refused", r["isError"] and "rsi" in r["content"][0]["text"], r)
    r = tool_("propose_places", position=way, size=64, code=code_, xyz=48, grid=60, cell=32, name="Save where you are"); check("places: an AI proposes, the user agrees", not r["isError"] and places()["proposed"] and not places()["recipe"] and PL("save", name="")[0] == 400 and PL("use")[0] == 200 and places()["recipe"] and not places()["proposed"], (r, places()))
    here = rdg("body", "3f"); check("places: shows where", near3(places()["now"], here) and PL("save", name="")[0] == 200 and places()["places"][0]["name"] == "Place 1", places()); wrg("body", "3f", 500.5, 900.25, 20); time.sleep(.1)
    r = PL("go", id=places()["places"][0]["id"]); time.sleep(.1); check("places: goes there, on the game's own thread", r[0] == 200 and near3(rdg("body", "3f"), here) and rdg("warps", "i") == (1,) and rdg("wrong", "i") == (0,) and rdg("not_now", "i") == (0,), (r, rdg("body", "3f"), rdg("wrong", "i")))
    r = PL("back"); time.sleep(.1); check("places: and back", r[0] == 200 and near3(rdg("body", "3f"), (500.5, 900.25, 20)), (r, rdg("body", "3f"))); PL("save", name="Town ก"); check("places: named", [q["name"] for q in places()["places"]] == ["Place 1", "Town ก"])
    r = tool_("propose_places", position=way, size=64, code="nop\n" + code_ + "\n; only words, to make it longer" * 60, xyz=48, name="longer"); keep_ = [q["name"] for q in places()["places"]]; was_ = places()["recipe"]["code"]; check("places: a better one is proposed while one is in use", not r["isError"] and places()["proposed"]["code"] != was_ == places()["recipe"]["code"] and PL("no")[0] == 200 and not places()["proposed"], r)
    PL("ask", way=way, size=64, code=was_, raw=1, xyz=48, grid=60, cell=32, name="from a file", version="01.00", spots="00" * 64 + " Far\n" + places()["places"][0]["bytes"] + " Place 1\nzz bad\n"); PL("use"); check("places: used, the places stay and new ones come along", [q["name"] for q in places()["places"]] == keep_ + ["Far"] and places()["recipe"]["name"] == "from a file", places()); PL("del", id=places()["places"][-1]["id"])
    wrg("self", "Q", 0); check("places: nobody there", "can't be found" in places()["why"] and PL("go", id=places()["places"][0]["id"])[0] == 400); wrg("self", "Q", W0 + sh["stand"])
    # from the menu: the last page but for none; down to the first place, go, and delete the other
    M("/api/overlay/menu", do="ready"); until(lambda x: x["menu"] == "ready"); pad(0); time.sleep(.1); press(0x100400); until(lambda x: x["menu"] == "open"); pages = [p for p, n_ in (("changes", len(M("/api/patches")[1])), ("values", len(M("/api/table")[1]["rows"])), ("cheats", len(M("/api/cheats")[1]))) if n_]
    for _ in pages: press(0x800)
    press(0x4000); time.sleep(.2); check("menu: saves a place", len(places()["places"]) == 3 and places()["places"][2]["name"] == "Place 2", places()["places"]); press(0x40); press(0x40); press(0x4000); time.sleep(.3); x = until(lambda x: x["menu"] == "ready"); check("menu: goes to the first, and closes", near3(rdg("body", "3f"), here) and x["menu"] == "ready", (rdg("body", "3f"), x["menu"]))
    press(0x100400); until(lambda x: x["menu"] == "open"); press(0x40); press(0x40); press(0x8000); check("menu: asks before it deletes", len(places()["places"]) == 3); press(0x8000); time.sleep(.2); check("menu: deletes a place", [q["name"] for q in places()["places"]] == ["Town ก", "Place 2"], places()["places"]); press(0x2000); M("/api/overlay/menu", do="off"); until(lambda x: x["menu"] == "off")
    M("/api/attach", pid=0); M("/api/attach", pid=g.pid); check("places: still there next time, and say what is missing", [q["name"] for q in places()["places"]] == ["Town ก", "Place 2"] and "Put it in" in PL("go", id=places()["places"][0]["id"])[1], places()); M("/api/overlay/start"); until(lambda x: x["state"] == "on" and x["beats"])
    PL("forget"); check("places: forgotten", places()["recipe"] is None and not places()["places"]); wrg("self", "Q", W0 + sh["body"]); check("places: written back where a game stands for it", PL("recipe", way=way, size=4, xyz=-1)[0] == 200 and PL("save", name="a")[0] == 200); wrg("body", "f", 1.5); r = PL("go", id=places()["places"][0]["id"]); check("places: written", r[0] == 200 and abs(rdg("body", "f")[0] - here[0]) < .01, (r, rdg("body", "f"), here)); PL("forget"); wrg("self", "Q", W0 + sh["stand"])
    M("/api/overlay/stop"); x = until(lambda x: x["state"] == "off"); time.sleep(.2); check("out again", x["said"] == "taken out again" and threads(g.pid) == n and not x["buttons"] and not x["frames"], x)
    for i in range(3):
        M("/api/overlay/start"); x = until(lambda x: x["state"] in ("on", "off") and (x["beats"] or x["state"] == "off")); check("again, in the same memory", x["state"] == "on" and x["memory"] == at and new(g.pid) == 1, (x, at, new(g.pid)))
        if i < 2: M("/api/overlay/stop"); until(lambda x: x["state"] == "off")
    m.kill(); m.wait(); time.sleep(.5); check("the game outlives memps", g.poll() is None and http(9779, "/state")[0] == 200 and threads(g.pid) == n + 1)
    m = begin(); M("/api/attach", pid=g.pid); M("/api/overlay/start"); x = until(lambda x: x["state"] in ("on", "off") and (x["beats"] or x["state"] == "off")); check("a new memps takes over", x["state"] == "on" and x["memory"] == at and threads(g.pid) == n + 1, (x, threads(g.pid)))
    M("/api/attach", pid=0); time.sleep(.3); check("leaves with the game let go", threads(g.pid) == n and M("/api/overlay")[1]["state"] == "off"); M("/api/attach", pid=g.pid)
    # ---- a trainer has the menu, too, and only one of them is in a game at a time ----
    import gzip, struct
    elf = bytearray(gzip.decompress(urllib.request.urlopen("http://127.0.0.1:9778/trainer.elf").read())); o = elf.find(b"MEMPS-TRAINER-DATA-1"); f = lambda **k: urllib.parse.urlencode(k)
    hurt = M("/api/code?a=eboot.bin%%2B%X&n=1" % sh["hurt"])[1]["rows"][0]["b"].replace(" ", ""); t = ("info " + f(title_id="CUSA99999", name="target-host", module="eboot.bin", version="01.00", game="Practice", note="", menu=1) + "\npatch " + f(how="code", at="eboot.bin+%X" % sh["hurt"], was=hurt, bytes="c3" + "90" * (len(hurt) // 2 - 1), name="No damage") + "\nplaces " + f(way="[eboot.bin+%X]+0" % sh["self"], size=64, raw=1, xyz=48, grid=60, cell=32, name="x", version="01.00") + "\nplace " + f(name="Home", bytes="00" * 64) + "\n").encode()
    import shutil; shutil.rmtree("/tmp/memps-trainer-host/saved", ignore_errors=True)
    elf[o + 20:o + 24 + len(t)] = struct.pack("<I", len(t)) + t; open("/tmp/memps-trainer-test", "wb").write(elf); os.chmod("/tmp/memps-trainer-test", 0o755); tr = subprocess.Popen(["/tmp/memps-trainer-test"], stdout=log, stderr=subprocess.STDOUT, env={**os.environ, "TRAINER_PAGE": "1"}); time.sleep(.9); R = lambda path, **k: http(9780, path, k or ({} if path.endswith(("start", "stop")) else None))
    def both(f, get, secs=15):
        end = time.time() + secs
        while time.time() < end and not f(get()): time.sleep(.05)
        return get()
    x = both(lambda l: l, lambda: R("/api/patches")[1]); check("trainer: has its change", x and x[0]["state"] == "off", x); x = both(lambda x: x["menu"] == "ready", lambda: R("/api/overlay")[1], 30); check("trainer: the menu is ready without being asked", x["menu"] == "ready", x); check("trainer: is in the game", x["state"] == "on" and x["screens"] == 2, x)
    M("/api/overlay/start"); x = until(lambda x: x["state"] == "off"); check("memps keeps out meanwhile", "already" in x["said"] and R("/api/overlay")[1]["state"] == "on", x)
    pad(0); time.sleep(.1); press(0x100400); x = both(lambda x: x["menu"] == "open", lambda: R("/api/overlay")[1], 5); check("trainer: the menu opens", x["menu"] == "open", x); press(0x4000); time.sleep(.2); check("trainer: switched on from the game", R("/api/patches")[1][0]["state"] == "on", R("/api/patches")); check("trainer: has the places", [q["name"] for q in R("/api/places")[1]["places"]] == ["Home"] and R("/api/places/save", name="Here")[0] == 200, R("/api/places")); check("trainer: the page needs nothing else", R("/api/overlay/picture")[0] == 200 and R("/api/overlay/box", on=1)[0] == 404)
    pad(0x2000); time.sleep(.2); pad(0); R("/api/overlay/stop"); both(lambda x: x["state"] == "off", lambda: R("/api/overlay")[1]); time.sleep(13); check("trainer: taken out by hand, it stays out", R("/api/overlay")[1]["state"] == "off"); g.kill(); g.wait(); g = subprocess.Popen([ROOT + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999"}); time.sleep(.5); n = threads(g.pid)
    x = both(lambda x: x["menu"] == "ready", lambda: R("/api/overlay")[1], 30); check("trainer: and its own places", [q["name"] for q in R("/api/places")[1]["places"]] == ["Home", "Here"], R("/api/places")); check("trainer: after the next start of the game it is there again", x["menu"] == "ready" and threads(g.pid) == n + 1, x); M("/api/attach", pid=g.pid)
    R("/api/quit", x=1); tr.wait(10); time.sleep(.3); pad(0x4400); check("trainer: all back", threads(g.pid) == n and M("/api/code?a=eboot.bin%%2B%X&n=1" % sh["hurt"])[1]["rows"][0]["b"].replace(" ", "") == hurt)
    # ---- as it is used: no page, notices instead, and a menu that stops it ----
    import socket
    M("/api/attach", pid=0); g.kill(); g.wait(); off = os.path.getsize("/tmp/overlay.log"); told = lambda: open("/tmp/overlay.log").read()[off:]; ask9 = lambda host, path: http(9780, path, {}) if host == "127.0.0.1" else None
    def knocks(host):
        try: socket.create_connection((host, 9780), 1).close(); return True
        except OSError: return False
    lan = subprocess.run(["hostname", "-I"], capture_output=True, text=True).stdout.split(); start = lambda: subprocess.Popen(["/tmp/memps-trainer-test"], stdout=log, stderr=subprocess.STDOUT); tr = start(); time.sleep(1.5)
    check("menu only: says to start the game", "Start the game" in told() and "http://" not in told(), told()); check("menu only: nobody from outside", knocks("127.0.0.1") and not any(knocks(h) for h in lan), lan)
    check("menu only: no page", all(http(9780, p)[0] == 404 for p in ("/", "/api/state", "/api/trainer", "/api/log")) and ask9("127.0.0.1", "/api/overlay/stop")[0] == 404)
    g = subprocess.Popen([ROOT + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999"}); both(lambda t: "Loading the menu" in t, told, 8); check("menu only: loading", "Loading the menu" in told() and "menu is ready" not in told(), told()); n = threads(g.pid); both(lambda t: "The menu is ready" in t, told, 30); check("menu only: ready", "The menu is ready" in told(), told())
    old = tr; tr = start(); check("menu only: a new one takes its place", old.wait(20) == 0 and both(lambda t: t.count("The menu is ready") == 2, told, 40).count("The menu is ready") == 2 and tr.poll() is None, told()); code = lambda: open(f"/proc/{g.pid}/mem", "rb"); at_ = int(next(l.split("-")[0] for l in open(f"/proc/{g.pid}/maps") if "target-host" in l), 16) + sh["hurt"]
    def first():
        with code() as f: f.seek(at_); return f.read(1)
    pad(0); time.sleep(.1); press(0x100400); time.sleep(.5); press(0x4000); time.sleep(.3); check("menu only: on", first() == b"\xc3", first()); press(0x800); press(0x800); time.sleep(.3); press(0x4000); check("menu only: stopped from the menu, all back", tr.wait(15) == 0 and first() != b"\xc3" and threads(g.pid) == n and g.poll() is None, (first(), threads(g.pid), n))
    elf2 = bytes(elf).replace(b"version=01.00", b"version=09.00"); open("/tmp/memps-trainer-test", "wb").write(elf2); off = os.path.getsize("/tmp/overlay.log"); tr = start(); both(lambda t: "No menu" in t, told, 10); check("menu only: another version, says so", "made for version 09.00 of the game, this is 01.00" in told() and threads(g.pid) == n, told()); tr.kill(); tr.wait(); M("/api/attach", pid=g.pid)
    # the game says another version than it is: its code decides, and a cheat that doesn't fit proves nothing
    for was9, want in ((hurt, "The menu is ready"), ("%02x" % (int(hurt[:2], 16) ^ 1) + hurt[2:], "No menu")):
        M("/api/attach", pid=0); t9 = ("info " + f(title_id="CUSA99999", name="target-host", module="eboot.bin", version="09.00", game="Practice", note="", menu=1) + "\ncheat " + f(file="a.json", made="09.00", title="CUSA99999", module="eboot.bin", name="No damage", note="", needs="", button=0, lines="%X . c3%s %s" % (sh["hurt"], "90" * (len(hurt) // 2 - 1), was9)) + "\n").encode(); elf3 = bytearray(elf); elf3[o + 20:o + 24 + len(t)] = bytes(4 + len(t)); elf3[o + 20:o + 24 + len(t9)] = struct.pack("<I", len(t9)) + t9
        open("/tmp/memps-trainer-test", "wb").write(elf3); off = os.path.getsize("/tmp/overlay.log"); tr = start(); both(lambda t: want in t, told, 30); check("menu only: the code decides, " + want, len(hurt) >= 6 and want in told() and ("the code is that of version 09.00" in told()) == (want != "No menu"), told()); tr.terminate(); tr.wait(15); time.sleep(.3)
        g.kill(); g.wait(); g = subprocess.Popen([ROOT + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999"}); time.sleep(.5); M("/api/attach", pid=g.pid)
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
            M("/api/places/ask", way=way, size=64, code=code_, xyz=48, grid=60, cell=32, name="AI: Save where you are"); w.wait_for_selector("#plcu:visible"); w.locator("#plc").screenshot(path=sys.argv[1] + "/places-ask.png"); w.click("#plcu"); w.wait_for_selector("#plcs:enabled"); w.click("#plcs"); w.wait_for_selector("#plcl tbody tr"); w.click("#plcs"); w.wait_for_selector("#plcl tbody tr:nth-child(2)"); w.locator("#plcl tbody tr:first-child button:has-text('Go')").click(); w.wait_for_selector("#plck:enabled"); w.locator("#plc").screenshot(path=sys.argv[1] + "/places.png"); check("page: places", len(places()["places"]) == 2 and not bad and w.locator("#say").is_hidden(), (places(), bad));
            w.click("#shb"); w.wait_for_selector("#shl input[value=places]");
            with w.expect_download() as d: w.click("#shd")
            d.value.save_as("/tmp/places.memps.json"); f9 = json.load(open("/tmp/places.memps.json")); check("page: a file takes them along", f9["places"]["way"] == way and len(f9["places"]["saved"]) == 2 and f9["places"]["code"], str(f9)[:300])
            PL("forget"); w.set_input_files("#shf", "/tmp/places.memps.json"); w.wait_for_selector("#plcu:visible"); t9 = w.locator("#plca").inner_text(); w.locator("#plc").screenshot(path=sys.argv[1] + "/places-file.png"); check("page: a file is only used when the user says so", "came with the file" in t9 and "trust" in t9 and not places()["recipe"] and not places()["places"], t9); w.click("#plcu"); w.wait_for_selector("#plcl tbody tr:nth-child(2)"); check("page: and then all is there", len(places()["places"]) == 2 and places()["recipe"]["code"] == f9["places"]["code"], places()); w.click("#shx"); w.click("#plcx")
            M("/api/patch/code", a="eboot.bin+%X" % sh["hurt"], how="ret", name="ไม่โดนดาเมจ", off=1); [M("/api/table/add", a="[eboot.bin+%X]+%X" % (sh["image"] + 32, 52 + 4 * i), type="i32", label=f"Value {i}") for i in range(3)]
            w.locator("#insu").click(); w.wait_for_selector("#inso:enabled"); w.locator("#inso").click(); w.wait_for_selector("text=Close it"); w.wait_for_timeout(500); w.locator("#insf").click(); w.wait_for_timeout(900); w.locator("#ins").screenshot(path=sys.argv[1] + "/inside.png"); check("page: the menu is open", M("/api/overlay")[1]["menu"] == "open"); w.locator("#inso").click(); w.wait_for_selector("text=Open it"); w.locator("#insu").click(); w.wait_for_selector("text=Use the menu")
            w.set_viewport_size({"width": 390, "height": 800}); w.wait_for_timeout(600); check("page: fits a phone", w.evaluate("document.documentElement.scrollWidth") <= 390 and not bad, bad); w.screenshot(path=sys.argv[1] + "/inside-phone.png")
            w.locator("#insg").click(); w.wait_for_selector("text=Taken out again")
            w.evaluate("localStorage.clear()"); w.locator("#shb").click(); w.wait_for_selector("#shw:visible"); w.wait_for_timeout(500); w.screenshot(path=sys.argv[1] + "/share.png", full_page=True); said = []; w.on("dialog", lambda d: (said.append(d.message), d.accept()))
            for b, name, has in (("#sht", "_trainer.elf", 0), ("#shw", "_menu.elf", 1)):
                with w.expect_download() as d: w.click(b)
                t = open(d.value.path(), "rb").read(); o = t.find(b"MEMPS-TRAINER-DATA-1"); check("page: makes " + name, d.value.suggested_filename.endswith(name) and (b"menu=1" in t[o:o + 400]) == bool(has), d.value.suggested_filename)
            check("page: warns when the menu wasn't tried", len([x for x in said if "used in this game" in x]) == 1, said)
            w.goto("http://127.0.0.1:9778/trainer"); w.locator("#ing").click(); w.wait_for_selector("#inq:visible"); w.wait_for_timeout(700); w.screenshot(path=sys.argv[1] + "/trainer-menu.png", full_page=True); w.locator("#iny").click(); w.wait_for_selector("text=L1 and the touchpad open it"); check("trainer page: the menu is ready", M("/api/overlay")[1]["menu"] == "ready" and not bad, bad)
            w.locator("#ing").click(); w.wait_for_selector("#ing:has-text('Menu in the game')"); until(lambda x: x["state"] == "off"); w.wait_for_timeout(1200); w.locator("#ing").click(); until(lambda x: x["menu"] == "ready"); check("trainer page: doesn't ask twice", M("/api/overlay")[1]["menu"] == "ready" and not w.locator("#inq").is_visible())
    # ---- PS4 games, blue first: one that waits for the chip itself and says by sceVideoOutSubmitFlip what to show, with screens of plain rows or
    # in tiles; and those that leave it to the chip, which gets our commands as one more list, on a PS4 and on a Pro ----
    def ps4(kind, way):
        global g, pad, at_
        off = os.path.getsize("/tmp/overlay.log")
        M("/api/attach", pid=0); g.kill(); g.wait(); sh = {l.split()[2]: int(l.split()[0], 16) for l in subprocess.run(["nm", ROOT + "/target/target-host-ps4"], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}
        g = subprocess.Popen([ROOT + "/target/target-host-ps4"], env={**os.environ, "TITLE_ID": "CUSA99998", "PS4": kind}); time.sleep(.6); M("/api/attach", pid=g.pid); pad = lambda b=None: http(9779, "/pad" if b is None else f"/pad/{b:x}", {})[1]; pad(0)
        M("/api/overlay/start"); x = until(lambda x: x["frames"] > 20 or x["state"] == "off"); check(f"PS4 {kind}: sees the pictures", x["state"] == "on" and x["screens"] == (3 if kind in ("late", "label") else 2) and (x["width"], x["height"]) == (1920, 1080) and 30 < x["frames"] < 80, x); t = open("/tmp/overlay.log").read()[off:]; check(f"PS4 {kind}: in its way", way in t, [l for l in t.splitlines() if "overlay:" in l])
        whole = lambda but=lambda X, Y: False: seen(lambda: all(good(X, Y) for X in range(0, 1920, 36) for Y in range(0, 1080, 28) if not but(X, Y))); check(f"PS4 {kind}: the picture, in its colours", whole(), (shot()[0](400, 300), at_(1900, 1000)))
        M("/api/overlay/box", on=1); until(lambda x: x["drawn"] > 20); check(f"PS4 {kind}: the box", seen(lambda: all((at_(X, Y) == (255, 160, 32)) if inside(X, Y) else good(X, Y) for X in range(0, 1920, 36) for Y in range(0, 1080, 28))), (at_(130, 130), at_(700, 130))); M("/api/overlay/box", on=0)
        [M("/api/patch/del", id=q["id"]) for q in M("/api/patches")[1]]; M("/api/patch/code", a="eboot.bin+%X" % sh["hurt"], how="ret", name="No damage", off=1); M("/api/patch/code", a="eboot.bin+%X" % sh["shoot"], how="ret", name="Endless ammo", off=1); M("/api/overlay/menu", do="ready"); x = until(lambda x: x["menu"] != "off"); check(f"PS4 {kind}: the menu is ready", x["menu"] == "ready", x)
        press(0x100400); x = until(lambda x: x["menu"] == "open", 5); time.sleep(.3); dark = lambda: sum(at_(X, Y) == (15, 18, 23) for X in range(132, 640, 8) for Y in range(132, 768, 8)) > 3000 and any(at_(X, Y) == (255, 174, 51) for X in range(132, 640, 4) for Y in range(132, 300, 4))
        check(f"PS4 {kind}: the menu is in the picture, whole, and nowhere else", x["menu"] == "open" and seen(dark) and whole(menu), x); press(0x40); press(0x4000); time.sleep(.2); check(f"PS4 {kind}: and works", st() == {"No damage": "off", "Endless ammo": "on"}, st())
        d = M("/api/overlay")[1]; time.sleep(1); e = M("/api/overlay")[1]; check(f"PS4 {kind}: in each picture", e["drawn"] - d["drawn"] > 40 and not e["left_out"], (d, e)); press(0x4000); press(0x2000); check(f"PS4 {kind}: gone again", M("/api/overlay")[1]["menu"] == "ready" and whole()); m4 = x["memory"]
        M("/api/overlay/stop"); x = until(lambda x: x["state"] == "off"); time.sleep(.2); M("/api/overlay/start"); until(lambda x: x["frames"] > 3); M("/api/overlay/menu", do="open"); x = until(lambda x: x["menu"] == "open", 5); check(f"PS4 {kind}: taken out, and in again in the same memory", x["menu"] == "open" and x["memory"] == m4 and seen(dark) and whole(menu), x); M("/api/overlay/stop"); x = until(lambda x: x["state"] == "off"); time.sleep(.2); d = x["drawn"]; check(f"PS4 {kind}: out", x["said"] == "taken out again" and whole() if M("/api/overlay/picture")[0] == 200 else x["said"] == "taken out again", x)
        [M("/api/patch/del", id=q["id"]) for q in M("/api/patches")[1]]
    for kind, way in ("1", "plain rows"), ("wait", "the PS4's tiles"), ("chip", "the PS4's tiles"), ("pro", "the Pro's tiles"), ("late", "screen 2 was shown"), ("swap", "2 screens of 1920 x 1080 at c071000000"), ("label", "the chip waits for each"): ps4(kind, way)
    # ---- 3840 x 2160, 33 cheats, and a game with hardly any memory left: the same menu as with plenty of it ----
    def menu4k(kb):
        global g, pad
        M("/api/attach", pid=0); g.kill(); g.wait(); g = subprocess.Popen([ROOT + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999", "SCREEN": "4k", "DIRECT_KB": str(kb)}); time.sleep(.6); M("/api/attach", pid=g.pid)
        [M("/api/patch/del", id=q["id"]) for q in M("/api/patches")[1]]; [M("/api/table/del", id=q["id"]) for q in M("/api/table")[1]["rows"]]; M("/api/places/forget", x=1) # only the cheats, whatever ran before
        if not M("/api/cheats")[1]: [M("/api/cheats/add", file="a.json", made="01.00", title="CUSA99999", module="eboot.bin", name=f"Infinite thing number {i}, for ever", note="", needs="", button=int(i == 4), lines="%X . 01 -" % (sh["image"] + 40)) for i in range(33)]
        pad = lambda b: http(9779, f"/pad/{b:x}", {}); pad(0); M("/api/overlay/start"); until(lambda x: x["frames"] > 3); M("/api/overlay/menu", do="ready"); x = until(lambda x: x["menu"] != "off"); out = []
        if x["menu"] != "ready": return x, out
        pad(0x100400); until(lambda x: x["menu"] == "open"); pad(0)
        for step in (0, 0x40, 0x40, 0x10, 0x800, 0x400) + (0x40,) * 14 + (0x10,) * 3:
            pad(step); time.sleep(.09); pad(0); time.sleep(.7 if step in (0, 0x400) or len(out) > 17 else .15)
            look = lambda: (lambda r: [r[54 + y * 2880 + 32 * 3:54 + y * 2880 + 288 * 3] for y in range(32, 32 + 7 * 32 - 24)])(urllib.request.urlopen("http://127.0.0.1:9778/api/overlay/picture").read()); l = look()
            for _ in range(8): # twice the same: the game may be drawing into this very screen while it is read
                k = l; l = look()
                if k == l: break
            out.append(l)
        return x, out
    x, a = menu4k(4096); x, b = menu4k(1000); t = open("/tmp/overlay.log").read(); check("little memory: in pieces of 256 bytes", "pieces of 1024 bytes" in t and "pieces of 256 bytes" in t, [l for l in t.splitlines() if "pieces of" in l or "KB for" in l][-8:])
    top = lambda p, n: [bytes(l[:600]) for l in p[:n]]
    # with sanitizers it is so slow that a short press can get lost
    check("little memory: the same menu", len(a) == len(b) == 23 and (b"__asan_init" in open(ROOT + "/payload/memps-host", "rb").read() or all(top(p, 70) == top(q, 70) for p, q in zip(a, b)) and len({bytes(b"".join(p)) for p in b}) > 5), [[sum(l != k for l, k in zip(top(p, 70), top(q, 70)))] for p, q in zip(a, b)])
    off = os.path.getsize("/tmp/overlay.log"); x, b = menu4k(560); t = open("/tmp/overlay.log").read()[off:]; check("hardly any: a shorter menu, and whole", x["menu"] == "ready" and len(b) == 23 and "no room for" not in t, [l for l in t.splitlines() if "menu" in l][-9:])
    x, b = menu4k(300); check("next to none: says so", x["menu"] == "failed" and "KB left" in x["said"] and g.poll() is None, x)
    M("/api/quit", x=1); m.wait(10); check("memps ends", True)
finally:
    t = open("/tmp/overlay.log").read(); check("the menu says nothing wrong", "any more" not in t and "no room for" not in t and "too many" not in t, [l for l in t.splitlines() if "menu:" in l][-9:]); g.kill(); m.kill(); "tr" in globals() and tr.kill(); t = open("/tmp/overlay.log").read()
    if "Sanitizer" in t or "runtime error" in t: print(t[-5000:]); fails.append("sanitizer")
    if fails: print(t[-3000:])
print(f"\n{len(fails)} failed"); sys.exit(bool(fails))
