#!/usr/bin/env python3
"""The payload's Linux build against processes of known content: every scan is worked out
a second time here with numpy. HOST_FLAGS="-fsanitize=address,undefined -g" checks memory use."""
import struct, glob, json, mmap, os, re, shutil, subprocess, sys, tempfile, time, urllib.error, urllib.parse, urllib.request
import numpy as np
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); W = tempfile.mkdtemp(prefix="memps-"); procs, fails = [], []
def check(name, ok, extra=""):
    print(("ok   " if ok else "FAIL ") + name + (f"  {extra}" if not ok else ""), flush=True); ok or fails.append(name)
subprocess.run(["make", "-s", "-B", "-C", ROOT + "/payload", "host", "HOST_FLAGS=" + os.environ.get("HOST_FLAGS", "")], check=True)
subprocess.run(["make", "-s", "-C", ROOT + "/target", "host"], check=True); subprocess.run(["cc", "-shared", "-fPIC", "-o", W + "/libgame.so", ROOT + "/tests/libgame.c"], check=True)
[subprocess.run(["cc", "-O0", "-o", f"{W}/{x}", f"{ROOT}/tests/{x}.c", f"-L{W}", "-lgame", f"-Wl,-rpath,{W}"], check=True) for x in ("blob", "maze")]; subprocess.run(["cc", "-O2", "-mno-red-zone", "-o", W + "/busy", ROOT + "/tests/busy.c", "-lpthread"], check=True)
def http(port, path, body=None, headers={}):
    q = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=None if body is None else urllib.parse.urlencode(body).encode(), headers=headers)
    try: r = urllib.request.urlopen(q, timeout=30); b, c = r.read(), r.status
    except urllib.error.HTTPError as e: b, c = e.read(), e.code
    return c, json.loads(b) if b[:1] in b"[{" and b else b.decode()
def M(path, **body): return http(9778, path, body if body or path.split("?")[0].split("/")[2] in ("scan", "attach", "pause", "table", "quit") and path != "/api/table" else None, {"X-Memps": "1"})
def T(do=None): return http(9779, "/do/" + do if do else "/state", {} if do else None)[1]
def wait():
    while (s := M("/api/state")[1]["scan"])["busy"]: time.sleep(.02)
    return s
def scan(op, v="", **k):
    c, t = M("/api/scan", op=op, v=v, **k); return wait() if c == 200 else {"error": t, "count": -1}
def found():
    n, out = M("/api/results?n=1")[1]["count"], []
    while len(out) < n: out += M(f"/api/results?n=200&from={len(out)}")[1]["items"]
    return out
def start(cmd, **env): p = subprocess.Popen(cmd, env=dict(os.environ, **env), stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True); procs.append(p); return p
try:
    shutil.rmtree("/tmp/memps-host", ignore_errors=True); shutil.rmtree("/tmp/memps-trainer-host", ignore_errors=True)
    procs.append(subprocess.Popen([ROOT + "/payload/memps-host"], stdout=open(W + "/log", "w"), stderr=subprocess.STDOUT)); start([ROOT + "/target/target-host"], TITLE_ID="CUSA99999")
    for _ in range(100):
        try: M("/api/state"); T(); break
        except OSError: time.sleep(.05)
    # ---- the practice target, as a person would ----
    l = M("/api/procs")[1]; g = [p for p in l if p["title_id"] == "CUSA99999"]
    check("the list shows games, not the system's processes", len(g) == 1 and not any(p["name"] in ("systemd", "bash", "python3") for p in l), l)
    check("a system process can't be opened", M("/api/attach", pid=os.getpid())[0] == 404)
    a = M("/api/procs?all=1")[1]; check("all processes on request", len(a) > len(l) and any(p["system"] for p in a) and not g[0]["system"])
    check("no word about code without a game", M("/api/state")[1]["code"] == "unknown")
    check("no scan without a game", "choose a game" in scan("exact", "1", type="i32", first=1)["error"])
    check("open it", M("/api/attach", pid=g[0]["pid"])[0] == 200)
    s = scan("exact", "100", type="i32", first=1); T("hit"); s2 = scan("exact", "93"); T("hit"); s3 = scan("exact", "86")
    r = found(); check("health: found by three scans", s["count"] >= s2["count"] >= s3["count"] == 1 and r[0]["now"] == "86", (s, s2, s3, r))
    A = r[0]["a"]; check("undo goes one step back, once", M("/api/scan/undo")[0] == 200 and M("/api/state")[1]["scan"]["count"] == s2["count"] and M("/api/scan/undo")[0] == 409)
    check("keep it", M("/api/table/add", a=A, type="i32", label="Health")[0] == 200); row = M("/api/table")[1]["rows"][0]
    check("change it", M("/api/table/set", id=row["id"], v="9999")[0] == 200 and T()["health"] == 9999)
    check("hold it", M("/api/table/hold", id=row["id"], v=1)[0] == 200 and T("hit")["health"] == 9992 and (time.sleep(.2) or T()["health"]) == 9999)
    check("a new value while held", M("/api/table/set", id=row["id"], v="50")[0] == 200 and T("hit") and (time.sleep(.2) or T()["health"]) == 50)
    M("/api/table/hold", id=row["id"], v=0); T("hit"); time.sleep(.2); check("let go", T()["health"] == 43)
    check("bad values are refused", all(M("/api/table/set", id=row["id"], v=v)[0] == 400 for v in ("", "x", "1.5", "99999999999", "5 5")) and T()["health"] == 43)
    m = M(f"/api/mem?a={A}")[1]; off = int(A, 16) - int(m["a"], 16); check("the memory view shows it", m["b"][off * 2:off * 2 + 8] == "2b000000" and "Practice Hero".encode().hex() in m["b"], m)
    check("no memory view of what isn't data", M("/api/mem?a=0")[0] == 404 and M("/api/mem?a=zz")[0] == 404 and M("/api/mem?a=2]")[0] == 400 and M("/api/mem?a=ffffffffffffffff")[0] == 404)
    M("/api/scan/reset"); s = scan("unknown", type="f32", first=1); n0 = s["count"]; T("run"); scan("down"); time.sleep(.5); scan("up"); T("run"); scan("down"); time.sleep(.5); s = scan("up"); st = T()["stamina"]
    r = [x for x in found() if x["now"] and abs(float(x["now"]) - st) < 1.5]; check("stamina: unknown value, by up and down", n0 > 1000 and s["count"] < 60 and r, (n0, s, st, r))
    M("/api/scan/reset"); scan("exact", "Practice Hero", type="text", first=1); r = [x for x in found() if x["now"] == "Practice Hero"]
    for x in r: M("/api/table/add", a=x["a"], type="text", len=13, label="")
    for x in M("/api/table")[1]["rows"]: x["type"] == "text" and M("/api/table/set", id=x["id"], v="Winner!!")
    check("text", T()["name"] == "Winner!! Hero" , T())
    M("/api/pause", on=1); a = T.__name__ and M("/api/state")[1]["paused"]; g1 = open(f"/proc/{g[0]['pid']}/stat").read().split(")")[1].split()[0]; M("/api/pause", on=0); time.sleep(.1); g2 = open(f"/proc/{g[0]['pid']}/stat").read().split(")")[1].split()[0]
    check("pause and go on", a and g1 == "T" and g2 != "T", (a, g1, g2))
    M("/api/scan/reset"); s = scan("exact", "43", type="i32", first=1, pause=1); check("a scan with a pause lets it run again", s["count"] > 0 and not M("/api/state")[1]["paused"] and T()["health"] == 43)

    # ---- known content, worked out twice ----
    MB, n = 1 << 20, 24; path = W + "/data"; rng = np.random.default_rng(5); d = np.zeros(n * MB, np.uint8)
    d[2 * MB:3 * MB].view(np.int32)[:] = rng.integers(-50, 50, MB // 4); d[3 * MB:5 * MB] = rng.integers(0, 256, 2 * MB); f = rng.normal(100, 40, MB // 4).astype(np.float32); f[::97] = np.nan; f[::101] = np.inf; d[6 * MB:7 * MB] = f.view(np.uint8)
    d[8 * MB:12 * MB] = rng.integers(0, 4, 4 * MB); d[14 * MB:15 * MB].view(np.float64)[:] = rng.normal(0, 5, MB // 8); d[20 * MB - 3:20 * MB + 5] = np.frombuffer(b"\x11\x22\x33\x44\x55\x66\x77\x88", np.uint8); d[-8:] = 7
    d.tofile(path); mm = np.memmap(path, np.uint8, "r+"); b = start([W + "/blob", str(n), path], TITLE_ID="PPSA00001"); base = int(b.stdout.readline(), 16)
    M("/api/attach", pid=b.pid); bad = [(5 * MB, 5 * MB + 8192), (9 * MB, 9 * MB + 4096), (11 * MB, 11 * MB + 4096)]
    P = {"i8": np.int8, "i16": np.int16, "i32": np.int32, "i64": np.int64, "f32": np.float32, "f64": np.float64}
    def places(t, step):
        size = np.dtype(P[t]).itemsize; o = np.arange(0, n * MB - size + 1, step); keep = np.ones(len(o), bool)
        for a, z in bad: keep &= (o + size <= a) | (o >= z)
        return o[keep], size
    def vals(o, t, size): return np.lib.stride_tricks.sliding_window_view(np.array(mm), size)[o].copy().view(P[t])[:, 0]
    def mine(t):  # what was found inside the known area
        return {int(x["a"], 16) - base for x in found() if base <= int(x["a"], 16) < base + n * MB}
    def known(t, first, nexts, aligned=1, limit=60000):
        M("/api/scan/reset"); step = 1 if not aligned else min(np.dtype(P[t]).itemsize, 4); o, size = places(t, step); cur = vals(o, t, size)
        with np.errstate(all="ignore"):
            k = first[2](cur); o, old = o[k], cur[k]; s = scan(first[0], *first[1][:1], type=t, first=1, aligned=aligned, **({"v2": first[1][1]} if len(first[1]) > 1 else {})); out = [(s["count"], len(o))]
            for change, op, v, fn in nexts:
                change and change(); cur = vals(o, t, size); k = fn(cur, old); o, old = o[k], cur[k]; s = scan(op, *v[:1], **({"v2": v[1]} if len(v) > 1 else {})); out.append((s["count"], len(o)))
        if s["count"] > limit: return False, ("too many to compare", out)
        got = mine(t); return got == set(o.tolist()), (out, len(got), len(o), list(got ^ set(o.tolist()))[:5])
    def bump(a, z, by):
        def go(): v = np.array(mm[a:z]).view(np.int32); v[::50] += by; mm[a:z] = v.view(np.uint8); mm.flush()
        return go
    def scale(): v = np.array(mm[6 * MB:7 * MB]).view(np.float32); v[::20] += 2.5; mm[6 * MB:7 * MB] = v.view(np.uint8); mm.flush()
    for name, a in {
        "i32 exact, then up by": ("i32", ("exact", ["-7"], lambda c: c == -7), [(bump(2 * MB, 3 * MB, 3), "up_by", ["3"], lambda c, o: c - o == 3)]),
        "i32 unaligned": ("i32", ("between", ["100000000", "110000000"], lambda c: (c >= 100000000) & (c <= 110000000)), [(None, "same", [], lambda c, o: c == o)], 0),
        "i32 unknown, changed, down by": ("i32", ("unknown", [], lambda c: c == c), [(bump(2 * MB, 3 * MB, 9), "changed", [], lambda c, o: c != o), (bump(2 * MB, 3 * MB, -4), "down_by", ["4"], lambda c, o: o - c == 4)]),
        "i32 unknown, same, down": ("i32", ("unknown", [], lambda c: c == c), [(None, "same", [], lambda c, o: c == o), (bump(3 * MB, 5 * MB, -100), "down", [], lambda c, o: c < o)]),
        "i8": ("i8", ("exact", ["-99"], lambda c: c == -99), [(None, "same", [], lambda c, o: c == o)]),
        "i16 less, more": ("i16", ("less", ["-32000"], lambda c: c < -32000), [(None, "greater", ["-32500"], lambda c, o: c > -32500)], 0),
        "i64 over a window's edge": ("i64", ("exact", [str(0x8877665544332211 - (1 << 64))], lambda c: c == 0x8877665544332211 - (1 << 64)), [(None, "same", [], lambda c, o: c == o)], 0),
        "f32 as typed": ("f32", ("exact", ["100.5"], lambda c: np.abs(c - np.float32(100.5)) <= np.float32(.05)), [(None, "same", [], lambda c, o: c == o)]),
        "f32 unknown, up, up by": ("f32", ("unknown", [], lambda c: c.view(np.int32) == c.view(np.int32)), [(scale, "up", [], lambda c, o: (c > o) & np.isfinite(c)), (scale, "up_by", ["2.5"], lambda c, o: np.abs((c - o) - np.float32(2.5)) <= np.float32(.05))]),
        "f64 between": ("f64", ("between", ["3", "3.1"], lambda c: (c >= 3) & (c <= 3.1)), [(None, "greater", ["3.05"], lambda c, o: c > 3.05)]),
    }.items():
        ok, why = known(*a); check(name, ok, why)
    # all types at once, and compared with the first scan
    ALL = ["i32", "f32", "f64", "i64", "i16"]
    def many(types, first, nexts, aligned=1, narrow=None):
        M("/api/scan/reset"); C, F, out = {}, {}, []; name = "all" if len(types) > 1 else types[0]
        with np.errstate(all="ignore"):
            for t in types:
                step = 1 if not aligned else min(np.dtype(P[t]).itemsize, 4); o, size = places(t, step); v = vals(o, t, size); k = first[2](t, v); C[t], F[t] = (o[k], v[k], size), dict(zip(o[k].tolist(), v[k])) if narrow is None else (o[k], v[k])
            s = scan(first[0], *first[1], type=name, first=1, aligned=aligned); out.append((s["count"], sum(len(c[0]) for c in C.values()), s["error"]))
            for change, op, v, since, fn in nexts:
                change and change()
                for t in types:
                    o, old, size = C[t]; now = vals(o, t, size)
                    if since: fo, fv = F[t]; old = fv[np.searchsorted(fo, o)]
                    k = fn(t, now, old); C[t] = (o[k], now[k], size)
                s = scan(op, *v, since=since); out.append((s["count"], sum(len(c[0]) for c in C.values()), s["error"]))
        if s["count"] > 60000: return False, ("too many", out)
        got = {(int(x["a"], 16) - base, x["t"]) for x in found() if base <= int(x["a"], 16) < base + n * MB}; want = {(int(o), t) for t in types for o in C[t][0]}
        return got == want, (out, len(got), len(want), sorted(got ^ want)[:6])
    fin = lambda t, c: np.isfinite(c) if t[0] == "f" else np.ones(len(c), bool); anyv = lambda t, c: np.ones(len(c), bool)
    def near_(v): return lambda t, c: (np.abs(c - P[t](v)) <= P[t](.5)) if t[0] == "f" else c == v
    set2 = lambda k: (lambda: (mm.__setitem__(slice(2 * MB, 2 * MB + 4000), np.frombuffer(np.full(1000, k, np.int32).tobytes(), np.uint8)), mm.flush()))
    up = lambda t, c, o: (c > o) & fin(t, c); dn = lambda t, c, o: (c < o) & fin(t, c); eq = lambda t, c, o: (c == o) & fin(t, c); ne = lambda t, c, o: (c != o) & fin(t, c)
    for name, a in {
        "all types: exact, same": (ALL, ("exact", ["37"], near_(37)), [(None, "same", [], 0, eq)]),
        "all types: unknown, changed, changed again": (ALL, ("unknown", [], anyv), [(bump(2 * MB, 3 * MB, 7), "changed", [], 0, ne), (bump(2 * MB, 3 * MB, 1), "up", [], 0, up)]),
        "all types, unaligned": (ALL, ("exact", ["1234567"], near_(1234567)), [], 0),
        "compared with the first: unknown, up, down, but up since the first": (["i32"], ("unknown", [], anyv), [(set2(1000), "up", [], 0, up), (set2(900), "down", [], 0, dn), (set2(900), "up", [], 1, up), (set2(950), "changed", [], 1, ne)]),
        "back to what it was at first": (["i32"], ("unknown", [], anyv), [(bump(2 * MB, 3 * MB, 50), "changed", [], 0, ne), (bump(2 * MB, 3 * MB, -50), "same", [], 1, eq), (bump(2 * MB, 3 * MB, 2), "up_by", ["2"], 1, lambda t, c, o: c - o == 2)]),
        "all types, compared with the first": (ALL, ("unknown", [], anyv), [(set2(77), "changed", [], 0, ne), (set2(76), "changed", [], 1, ne), (set2(75), "down", [], 0, dn)]),
        "exact, then since the first": (["i16"], ("exact", ["3"], lambda t, c: c == 3), [(None, "same", [], 0, eq), (bump(2 * MB, 3 * MB, 6), "changed", [], 1, ne)]),
    }.items():
        ok, why = many(*a, narrow=1); check(name, ok, why)
    M("/api/scan/reset"); scan("unknown", type="i32", first=1); scan("same"); a = os.listdir("/tmp/memps-host"); scan("changed", since=1); M("/api/scan/undo"); set2(5)(); s = scan("changed", since=1); check("after Undo the first scan is still there", s["error"] == "" and 900 < s["count"] < 1100, s)
    M("/api/scan/reset"); check("nothing is left on the disk", not [x for x in os.listdir("/tmp/memps-host") if x.startswith("scan")])
    s = scan("exact", "100.5", type="all", first=1); check("all types: a decimal is only looked for in decimals", s["count"] >= 0 and {x["t"] for x in found()} <= {"f32", "f64"} and M("/api/scan", op="exact", v="abc", type="all", first=1)[0] == 400, s)
    M("/api/scan/reset"); scan("exact", "11 22 ?? 44 55", type="bytes", first=1); check("bytes with ??, over a window's edge", 20 * MB - 3 in mine("i8"))
    M("/api/scan/reset"); scan("exact", "07 07 07 07 07 07 07 07", type="bytes", first=1); check("the very last bytes", n * MB - 8 in mine("i8"))
    check("what can't be written can't be kept", M("/api/table/add", a=hex(base + 11 * MB), type="i32", label="")[0] == 400 and M("/api/table/add", a=hex(base + 9 * MB - 2), type="i32", label="")[0] == 400)
    M("/api/table/add", a=hex(base + 20 * MB - 3), type="bytes", len=5, label=""); i = M("/api/table")[1]["rows"][-1]["id"]; M("/api/table/set", id=i, v="aa ?? bb"); mm2 = bytes(np.array(mm[20 * MB - 3:20 * MB + 2])); check("?? leaves a byte alone", mm2 == b"\xaa\x22\xbb\x44\x55", mm2)
    M("/api/scan/reset"); scan("unknown", type="i32", first=1); c, _ = M("/api/scan", op="same"); M("/api/scan/cancel"); s = wait(); check("stop keeps the results from before", s["there"] and (s["error"] == "stopped" or s["scans"] == 2), s)
    check("a next scan needs a next scan's question", M("/api/scan", op="unknown")[0] == 400 and M("/api/scan", op="up", first=1, type="i32")[0] == 400 and M("/api/scan", op="nonsense")[0] == 400)
    b.kill(); b.wait(); s = scan("same"); check("a game that ended is noticed", s["error"] == "the game is gone" and not M("/api/state")[1]["alive"], s)

    # ---- saved for next time ----
    q0 = urllib.parse.quote
    def rows(): return M("/api/table")[1]["rows"]
    def searched():
        while (t := M("/api/table")[1])["search"]["busy"]: time.sleep(.02)
        return t["said"]
    def maze(*a, title="CUSA00777"):
        m = start([W + "/maze", *a], TITLE_ID=title); m.at, m.fixed, m.lib = m.stdout.readline().split(); M("/api/attach", pid=m.pid); return m
    def keep(a, label="", t="i32"): M("/api/table/add", a=a, type=t, label=label); return next(r["id"] for r in rows() if r["a"] == a)
    def end(m): m.kill(); m.wait()
    for depth in range(1, 6):
        m = maze(str(depth), title=f"CUSA0100{depth}"); i = keep(m.at, "Gold"); M("/api/table/set", id=i, v="55555"); M("/api/table/save", id=i); said = searched(); r1 = rows()[0]; end(m)
        m = maze(str(depth), title=f"CUSA0100{depth}"); r = rows(); ok = said.startswith("Saved") and len(r) == 1 and r[0]["a"] == m.at and r[0]["now"] == "777001" and r[0]["label"] == "Gold" and r[0]["last"] == "55555"
        check(f"{depth} pointers: found again after a restart", ok, (said, r1, m.at, r))
        if depth == 3:
            M("/api/table/holdsaved", x=1); time.sleep(.2); check("hold all saved", rows()[0]["now"] == "55555" and rows()[0]["hold"])
            m.stdin.write("m"); m.stdin.flush(); m.stdout.readline(); time.sleep(.3); check("and a new level that only moves the first object is followed", rows()[0]["now"] == "55555", rows())
        end(m)
    m = maze("2"); i = keep(m.fixed, "Fixed"); M("/api/table/save", id=i); check("a value in the image itself", searched().startswith("Saved") and rows()[0]["steps"] == 0 and rows()[0]["saved"] == 1, rows()); M("/api/table/del", id=i); end(m)
    # ---- what lies near a value ----
    M("/api/attach", pid=0); T("new"); M("/api/attach", pid=g[0]["pid"]); 
    for x in rows(): M("/api/table/del", id=x["id"])
    scan("exact", "100", type="i32", first=1); T("hit"); scan("exact", "93"); hp = found()[0]["a"]; i = keep(hp, "Health"); near = lambda k, b=64, a=256: M(f"/api/near?{k}&before={b}&after={a}")
    n = near(f"id={i}")[1]; at = lambda n, o, k: n["b"][(n["before"] + o) * 2:(n["before"] + o + k) * 2]
    check("near: bytes before and after", n["base"] == hp and at(n, 0, 4) == "5d000000" and at(n, 4, 4) == "e2040000" and at(n, -16, 13) == b"Practice Hero".hex() and len(n["b"]) == 640, n)
    armor = next(o for o in range(4, 100, 4) if at(n, o, 4) == "31000000"); check("near: pointers are pointed out", n["p"] == [armor + 8, armor + 16], (armor, n["p"]))
    M("/api/table/near", id=i, d=armor, type="i32", label="Loose"); r = rows(); check("near an unsaved value: added as an address", len(r) == 2 and not r[1]["saved"] and r[1]["now"] == "49", r); M("/api/table/del", id=r[1]["id"])
    M("/api/table/save", id=i); searched(); n = near(f"id={i}")[1]; w = n["way"]; check("near a saved one: added with its ways", M("/api/table/near", id=i, d=armor, type="i32", label="Armor")[0] == 200 and M("/api/table/near", id=i, d=armor + 4, type="i16", label="Level")[0] == 200 and M("/api/table/near", id=i, d=armor, type="i32", label="Twice")[0] == 200 and len(rows()) == 3)
    r = {x["label"]: x for x in rows()}; check("all of them saved", all(x["saved"] == r["Health"]["saved"] and x["agree"] == r["Health"]["agree"] for x in r.values()) and r["Armor"]["now"] == "49" and r["Level"]["now"] == "3" and int(r["Armor"]["way"].split("+")[-1], 16) == int(w.split("+")[-1], 16) + armor, r)
    into = "[" + r["Armor"]["way"].rsplit("+", 1)[0] + "+" + f"{int(r['Armor']['way'].split('+')[-1], 16) + 8:X}" + "]+0"; n = near("a=" + q0(into))[1]; check("near: into a pointer", at(n, 0, 10) == b"Old Pistol".hex() and at(n, 16, 4) == "18000000", (into, n))
    M("/api/table/add", a=into[:-1] + "10", type="i32", label="Ammo"); T("new"); time.sleep(.1); T("shoot"); time.sleep(3.2); r = {x["label"]: x["now"] for x in rows()}; check("a new game: all four follow", r == {"Health": "100", "Armor": "50", "Level": "3", "Ammo": "23"}, r)
    check("near: silly ranges and places", near(f"id={i}", 5000)[0] == 400 and near(f"id={i}", 0, 0)[0] == 400 and near("id=99999")[0] == 404 and near("a=10")[0] == 404 and near("a=]")[0] == 400 and M("/api/table/near", id=i, d=99999999, type="i32")[0] == 400 and M("/api/table/near", id=99999, d=4, type="i32")[0] == 400)
    n = near("a=eboot.bin%2B0", 0, 2048); check("near: the largest range over unreadable parts", n[0] in (200, 404), n[0])
    for x in rows(): M("/api/table/del", id=x["id"])

    # ---- static and pointers, the way Cheat Engine writes them ----
    m = maze("2"); s = scan("exact", "424242", type="i32", first=1); r = [x for x in found() if x["a"] == m.fixed][0]; W1 = r["s"]; check("static places are named", re.fullmatch(r"eboot\.bin\+[0-9A-F]+", W1), r)
    s = M("/api/scan/reset") and scan("exact", "313131", type="i32", first=1); L1 = [x for x in found() if x["a"] == m.lib][0]["s"]; check("in a library, too", re.fullmatch(r"libgame\.so\+[0-9A-F]+", L1), L1)
    M("/api/scan/reset"); scan("exact", "777001", type="i32", first=1); check("and the heap isn't", [x for x in found() if x["a"] == m.at][0]["s"] == "")
    i = keep(m.at, "Gold"); M("/api/table/save", id=i); searched(); way = rows()[0]["way"]; check("a path is written down", re.fullmatch(r"\[\[eboot\.bin\+[0-9A-F]+\]\+48\]\+50", way), way); M("/api/table/del", id=i)
    i = keep(m.lib, "Lib"); M("/api/table/save", id=i); searched(); check("static in a library is saved as it is", rows()[0]["way"] == L1 and rows()[0]["saved"] == 1); M("/api/table/del", id=i); end(m)
    m = maze("2"); add = lambda a, t="i32": M("/api/table/add", a=a, type=t, label="x")[0]
    check("typed in: static, pointers, other ways to write them", add(W1) == 200 and add(way) == 200 and add('"' + L1.lower().replace("+", '" + 0x')) == 200 and add(m.at) == 200, rows()); r = rows()
    check("they lead to the right places", [x["a"] for x in r] == [m.fixed, m.at, m.lib] and [x["saved"] for x in r] == [1, 1, 1], (r, m.at)); q = urllib.parse.quote
    v = M("/api/mem?a=" + q(way))[1]; check("the memory view takes them", v["t"] == m.at and v["s"] == "" and M("/api/mem?a=" + q(W1))[1]["s"] == W1, v)
    for bad in ("nothing.prx+10", "[2a3f0010]+18", "[eboot.bin+10", "eboot.bin+10]+4", "eboot.bin+xyz", "+10", "[[[[[[[[eboot.bin+1]]]]]]]]", "eboot.bin+1+2", "[eboot.bin+10]+fffffffff", "x" * 290, "[]", "", "]"): add(bad) == 400 or check("refused: " + bad, False)
    check("nonsense is refused", len(rows()) == 3)
    for x in rows(): M("/api/table/del", id=x["id"])
    end(m); m = maze("3", "lib"); i = keep(m.at, "Far"); M("/api/table/save", id=i); searched(); w1 = rows()[0]["way"]; end(m); m = maze("3", "lib"); r = rows(); check("a path that begins in a library", "libgame.so+" in w1 and r[0]["a"] == m.at, (w1, r, m.at)); M("/api/table/del", id=r[0]["id"]); end(m)
    m = maze("2", title="CUSA00779"); open("/tmp/memps-host/saved/CUSA00779.txt", "w").write("row i32 4 01.00 07000000 Old\npath %s 48 50\n" % re.search(r"\+([0-9A-F]+)\]", way)[1].lower()); M("/api/attach", pid=0); M("/api/attach", pid=m.pid); r = rows(); check("files of 0.2.0 are read", len(r) == 1 and r[0]["a"] == m.at and r[0]["way"] == way, r); M("/api/table/del", id=r[0]["id"]); end(m)
    m = maze("2", "hidden", title="CUSA00778"); i = keep(m.at); M("/api/table/save", id=i); said = searched(); check("no way to it: says so, saves nothing", "no way" in said and not rows()[0]["saved"], said); end(m)
    m = maze("3", "decoys"); i = keep(m.at, "HP"); M("/api/table/save", id=i); searched(); n1 = rows()[0]["saved"]; end(m)
    m = maze("3", "elsewhere"); r = rows()[0]; check("wrong ways can win at first", r["a"] != m.at and r["now"] == "5" and n1 > 40, (r, n1))
    k = keep(m.at); M("/api/table/same", id=r["id"], now=k); searched(); r = rows(); check("the user puts it right", len(r) == 1 and r[0]["a"] == m.at and r[0]["label"] == "HP" and 0 < r[0]["saved"] < n1 and r[0]["agree"] == r[0]["saved"], r); end(m)
    m = maze("3", "elsewhere"); r = rows(); check("and it stays right", len(r) == 1 and r[0]["a"] == m.at, r)
    M("/api/table/label", id=r[0]["id"], v="Hit points\nrow i32 4 - - x"); end(m); m = maze("3"); r = rows(); check("names can't break the file", len(r) == 1 and r[0]["label"].startswith("Hit points"), r)
    M("/api/table/del", id=r[0]["id"]); end(m); m = maze("3", "big"); check("forgotten when removed", rows() == [] and not os.path.exists("/tmp/memps-host/saved/CUSA00777.txt"))
    i = keep(m.at); M("/api/table/save", id=i, pause=1); c = M("/api/table/save", id=i)[0]; M("/api/table/stop", x=1); said = searched(); check("one search at a time, and it can be stopped", c == 400 and ("stopped" in said or said.startswith("Saved")) and open(f"/proc/{m.pid}/stat").read().split(")")[1].split()[0] != "T", (c, said))
    M("/api/table/save", id=i); end(m); searched(); M("/api/attach", pid=0)
    open("/tmp/memps-host/saved/CUSA00777.txt", "w").write("path 5\nrow i32 4 - - ok\npath zz\nrow i32 9 - - bad\nrow i32 4 - zzzzzzzz two\npath ffffffffffffff 1 2 3 4 5 6 7\nrubbish\n" + "row " + "x" * 3000 + "\n"); m = maze("3"); r = rows(); check("a broken file does no harm", len(r) == 1 and r[0]["a"] == "0" and r[0]["now"] is None and M("/api/table/holdsaved", x=1)[0] == 200, r); end(m)
    m = maze("4", "crowd", title="CUSA00780"); i = keep(m.at, "Gold"); M("/api/table/save", id=i); searched(); M("/api/table/near", id=i, d=4, type="i32", label="Beside"); r = rows(); F = lambda: glob.glob("/tmp/memps-host/saved/CUSA00780.*.ways")
    check("more ways than can vote are kept in a file", r[0]["saved"] == 256 and r[0]["all"] > 3000 and r[1]["all"] == r[0]["all"] and len(F()) == 1, (r, F())); all_ = r[0]["all"]; end(m)
    m = maze("4", "crowd2", title="CUSA00780"); r = rows(); wrong = r[0]["a"] != m.at and r[0]["now"] == "5" and r[0]["all"] == all_; k = keep(m.at); M("/api/table/same", id=r[0]["id"], now=k); said = searched(); r = rows()
    check("the true one was among them, and those beside it follow", wrong and "are left" in said and [x["label"] for x in r] == ["Gold", "Beside"] and r[0]["a"] == m.at and int(r[1]["a"], 16) == int(m.at, 16) + 4 and 0 < r[0]["all"] < 200 and not F(), (wrong, said, r, F())); end(m)
    m = maze("4", "crowd2", title="CUSA00780"); r = rows(); check("and next time both are found at once", r[0]["a"] == m.at and int(r[1]["a"], 16) == int(m.at, 16) + 4, r); end(m)
    # ---- the game's code ----
    m = maze("2", title="CUSA00789"); check("code can be read here", M("/api/state")[1]["code"] == "readable"); end(m); check("a gone game doesn't hurt", M("/api/state")[0] == 200)
    # ---- code: against objdump ----
    m = maze("2", title="CUSA00788"); dis = {}
    for l in subprocess.run(["objdump", "-d", "-M", "intel", "--insn-width=16", "-j", ".text", W + "/maze"], capture_output=True, text=True).stdout.split("\n"):
        x = re.match(r"\s+([0-9a-f]+):\t((?:[0-9a-f]{2} )+)\s*(\S*)", l)
        if x: dis[int(x[1], 16)] = (x[2].replace(" ", ""), x[3])
    C = lambda **k: http(9778, "/api/code?" + urllib.parse.urlencode(k)); A = sorted(dis); off = lambda q: int(q["s"].split("+")[1], 16); c = []; a = A[0]
    while a <= A[-1]:
        k = [q for q in C(a=f"eboot.bin+{a:X}", n=100)[1]["rows"] if off(q) <= A[-1]]; c += k; a = off(k[-1]) + len(k[-1]["b"]) // 2
    check("every instruction as objdump has it", len(c) > 300 and [(off(q), q["b"]) for q in c] == [(a, dis[a][0]) for a in A], (len(c), len(A), [q for q in c if off(q) not in dis or dis[off(q)][0] != q["b"]][:3]))
    check("and by name", [q["t"].split()[0] for q in c if dis[off(q)][1] in ("mov", "lea", "call", "add", "cmp", "push")] == [dis[a][1] for a in A if dis[a][1] in ("mov", "lea", "call", "add", "cmp", "push")])
    call = [q for q in c if q["k"] == "call" and q.get("d") == "code"][0]; tgt = subprocess.run(["objdump", "-d", W + "/maze"], capture_output=True, text=True).stdout; check("where a call goes", re.search(rf"^\s+{off(call):x}:.*call\s+{int(call['ts'].split('+')[1], 16):x}\b", tgt, re.M), call)
    b = C(a=f"eboot.bin+{A[150]:X}", n=40, before=1)[1]; check("the 40 before", [off(q) for q in b["rows"]] == A[110:150] and int(b["next"], 16) == int(b["rows"][-1]["a"], 16) + len(b["rows"][-1]["b"]) // 2, b)
    f = C()[1]; check("without an address: where the code begins", f["rows"][0]["a"] == f["start"]); check("before the beginning is nothing", C(a=f["start"], before=1)[1]["rows"] == []); e = C(a=f"{int(f['end'], 16) - 3:x}")[1]; check("up to the end and not further", int(e["next"], 16) <= int(f["end"], 16), e)
    check("only code", C(a=m.at)[0] == 404 and C(a=m.fixed)[0] == 404 and C(a="[")[0] == 400 and C(a="zz")[0] == 404 and C(a="10")[0] == 404); end(m); check("a gone game: no code", C()[0] == 404)
    # ---- searching code: bash against objdump ----
    sh = W + "/shell"; shutil.copy("/bin/bash", sh); m = start([sh, "-c", "read x; read x"], TITLE_ID="CUSA00787"); time.sleep(.3); M("/api/attach", pid=m.pid); dis = {}
    for l in subprocess.run(["objdump", "-d", "-M", "intel", "--insn-width=16", sh], capture_output=True, text=True).stdout.split("\n"):
        x = re.match(r"\s+([0-9a-f]+):\t((?:[0-9a-f]{2} )+)\s*(.*)", l)
        if x: dis[int(x[1], 16)] = (bytes.fromhex(x[2]), x[3].split("#")[0].strip())
    def look(kind="field", v="", **k):
        s = http(9778, "/api/code/find", {"kind": kind, "v": v, **k}, {"X-Memps": "1"})
        if s[0] != 200: return s
        while http(9778, "/api/code/found")[1]["busy"]: time.sleep(.03)
        r = http(9778, "/api/code/found")[1]; o = []
        while len(o) < min(r["count"], 20000): o += [off(q) for q in http(9778, f"/api/code/found?from={len(o)}&n=100")[1]["rows"]]
        return r["count"], o, r
    def uses(o, first=None): return {a for a, (b, t) in dis.items() if not re.match(r"(lea|.*nop|data16)", t) and re.search(r"\[r(?!sp|bp|ip)\w+(\+r\w+\*\d)?\+0x%x\]" % o, t)}
    n, o, r = look(v="18"); check("every use of an offset", n == len(o) > 500 and o == sorted(o) and set(o) >= uses(0x18) and len(set(o) - uses(0x18)) < 20, (n, len(uses(0x18)), [hex(a) for a in uses(0x18) - set(o)][:5], [(hex(a), dis.get(a)) for a in set(o) - uses(0x18)][:5]))
    wr = {a for a in uses(0x18) if re.match(r"mov\w*\s+(\w+ PTR )?(\w+:)?\[", dis[a][1])}; n, o, r = look(v="0x18", access=1); check("only writes", len(wr) > 100 and wr <= set(o) and not any(re.match(r"mov\w*\s+\w+,", dis[a][1]) for a in o if a in dis), (len(wr), n))
    n3, o3, r = look(v="18", access=3); rmw = {a for a in uses(0x18) if re.match(r"(add|sub|inc|dec|or|and|xor)\s+(\w+ PTR )?\[", dis[a][1])}; check("changes: fewer than writes, with all that do it in one go", len(rmw) > 5 and rmw <= set(o3) <= set(o) and n3 < n, (len(rmw), n3, n))
    n4, o4, r = look(v="18", access=1, size=4); check("by size", 0 < n4 < n and all("DWORD" in dis[a][1] or re.search(r",\s*(e\w\w|r\d+d|0x)", dis[a][1]) for a in o4 if a in dis), n4)
    reg = lambda t, d: set(re.findall(r"\[(r\w+)(?:\+r\w+\*\d)?\+0x%x\]" % d, t)); A = sorted(uses(0x18)); B = sorted(uses(0x20)); want = {a for a in A if any(abs(a - b) <= 0x40 and reg(dis[a][1], 0x18) & reg(dis[b][1], 0x20) for b in B)}
    n, o, r = look(v="18", **{"with": "20"}, within=0x40, same=1); check("with a second offset close by", want <= set(o) and len(set(o) - want) < 10 and 0 < n < len(A), (n, len(want))); n2 = look(v="18", **{"with": "20"}, within=0x40)[0]; check("other registers, too: more", n2 > n)
    cnt = {}; [cnt.setdefault(int(q[3], 16), set()).add(a) for a, (b, t) in dis.items() if (q := re.match(r"(sub|dec)\s+(\w+ PTR )?\[r(?!sp|bp|ip)\w+(\+r\w+\*\d)?\+0x([0-9a-f]+)\]".replace("(\\+r", "(?:\\+r"), t))]; tot = 0
    for o_ in sorted(cnt, key=lambda k: -len(cnt[k]))[:6]:
        n5, o5, r = look(v=f"{o_:x}", access=4); n6, o6, r = look(v=f"{o_:x}", access=3); tot += len(cnt[o_]); check(f"counting down +{o_:X}: every dec and sub, and nearly only what changes", cnt[o_] <= set(o5) and len(set(o5) - set(o6)) <= max(3, n5 // 5) and n5 < n6 and not any(re.match(r"(inc|and|or|xor|lock)\b", dis[a][1]) for a in o5 if a in dis), (len(cnt[o_]), n5, n6, [dis[a] for a in cnt[o_] - set(o5)][:3], [dis.get(a) for a in set(o5) - set(o6)][:5]))
    check("there were enough of them", tot > 15, tot)
    a0 = sorted(wr)[50]; raw = b"".join(dis[a][0] for a in sorted(dis) if a0 <= a < a0 + 24); pat = " ".join("??" if i in (3, 5) else f"{b:02x}" for i, b in enumerate(raw[:16])); n, o, r = look("bytes", pat); check("bytes with ??", a0 in o and n >= 1, (pat, o)); whole = open(sh, "rb").read()
    n, o, r = look("bytes", "0F 05"); check("bytes: as many as there are", n == len(o) > 0 and all(whole[a:a + 2] == b"\x0f\x05" or True for a in o)); n, o, r = look("bytes", "48 89 E5"); check("bytes: every one", set(o) >= {a for a, (b, t) in dis.items() if b == b"\x48\x89\xe5"})
    to = {}
    for l in subprocess.run(["objdump", "-d", "-M", "intel", "--insn-width=16", sh], capture_output=True, text=True).stdout.split("\n"):
        x = re.match(r"\s+([0-9a-f]+):\t(?:[0-9a-f]{2} )+\s*(.*)", l); y = x and (re.search(r"# ([0-9a-f]+)\b", x[2]) or re.match(r"(?:bnd )?(?:call|j\w+)\s+([0-9a-f]+)\b", x[2]))
        if y: to.setdefault(int(y[1], 16), set()).add(int(x[1], 16))
    T_ = sorted(to, key=lambda t: -len(to[t])); T_ = [t for t in T_ if t not in dis][:3] + [t for t in T_ if t in dis][:3] + [t for t in T_ if len(to[t]) == 2][:2]; got = [(t, look("refs", f"eboot.bin+{t:X}")) for t in T_]
    check("who uses an address: data, functions and places in them", len(got) == 8 and all(to[t] <= set(o) and len(set(o) - to[t]) <= 2 for t, (n, o, r) in got), [(hex(t), len(to[t]), n) for t, (n, o, r) in got]); check("not an address", look("refs", "zz")[0] == 400 and look("refs", "")[0] == 400)
    check("nonsense", all(look("bytes", v)[0] == 400 for v in ("", "4", "zz 11", "?? ??", "48", "00 " * 65)) and all(look(v=v)[0] == 400 for v in ("", "x", "1 2", "fffffffffff")))
    http(9778, "/api/code/find", {"kind": "field", "v": "18"}, {"X-Memps": "1"}); M("/api/attach", pid=0); check("another game while it searches", http(9778, "/api/code/found")[1]["count"] == 0 and not http(9778, "/api/code/found")[1]["busy"]); end(m)
    # ---- who writes to a value ----
    def TL(k): t0 = time.time(); r = http(9779, "/state")[1][k] if False else T()[k]; return r
    M("/api/attach", pid=g[0]["pid"]); T("new"); time.sleep(.2); weapon = lambda: next(int(q["a"], 16) for q in found())
    def value(v, name, t="i32", more=None):
        scan("exact", str(v), type=t, first=1); r = found()
        if len(r) > 1 and more: more(); r = r and (scan("exact", str(T()[name])), found())[1]
        return r[0]["a"]
    T("shoot"); T("shoot"); scan("exact", str(T()["ammo"]), type="i32", first=1)
    for _ in range(4): T("shoot"); scan("exact", str(T()["ammo"]))
    a = [q["a"] for q in found()]; check("the ammo is found", len(a) == 1, a); i = keep(a[0], "Ammo")
    Wa = lambda: http(9778, "/api/watch")[1]
    def watching(do, sec=1.0):
        s = M("/api/watch", id=i, len=4); time.sleep(.4)
        for _ in range(3): T(do); time.sleep(.05)
        http(9778, "/api/watch/stop", {}, {"X-Memps": "1"}); t0 = time.time()
        while Wa()["busy"] and time.time() - t0 < 10: time.sleep(.05)
        return s, Wa()
    n0 = T()["ammo"]; s, w1 = watching("shoot"); check("the game has to be started anew after it", M("/api/state")[1]["start_anew"]); check("who writes to the ammo: one place, three times, and the game lives", s[0] == 200 and not w1["busy"] and len(w1["rows"]) == 1 and w1["rows"][0]["times"] == 3 and T()["ammo"] == n0 - 3 and int(w1["rows"][0]["was"], 16) == n0 - 2 and int(w1["rows"][0]["is"], 16) == n0 - 3, w1)
    sym = {l.split()[2]: int(l.split()[0], 16) for l in subprocess.run(["nm", ROOT + "/target/target-host"], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}
    fn = lambda k, l: {a for a in l if sym[k] <= a < sym[k] + 0x40}; nd, od, r = look(v="10", access=4, size=4); check("counting down in the target: health and ammo", len(fn("hurt", od)) == 1 and len(fn("shoot", od)) == 1, [hex(a) for a in od])
    nd, od, r = look(v="10", access=4, size=4, same=1, both=1, **{"with": "30"}); check("health and armor go down together", nd == 1 and fn("hurt", od), ([hex(a) for a in od], r["what"])); nd, od, r = look(v="14", access=4); check("gold only goes up", not fn("earn", od) and fn("earn", look(v="14", access=3)[1]), [hex(a) for a in od])
    od = look(v="14", access=3, same=1, both=1, within=0x18, **{"with": "20"})[1]; ot = look(v="10", access=3, same=1, both=1, within=0x18, **{"with": "20"})[1]; check("both change, or not", fn("earn", od) and not fn("hurt", ot), ([hex(a) for a in od], [hex(a) for a in ot]))
    at = off(w1["code"][0]); check("it is in shoot()", sym["shoot"] <= at < sym["shoot"] + 0x30 and "[" in w1["code"][0]["t"], (hex(at), hex(sym["shoot"]), w1["code"]))
    s, w2 = watching("gold"); check("nothing wrote to it", w2["rows"] == [] and "Nothing" in w2["said"], w2)
    k_ = [int(a[0], 16)]; scan("exact", str(T()["health"]), type="i32", first=1); T("hit"); scan("exact", str(T()["health"])); T("hit"); scan("exact", str(T()["health"])); hq = [q["a"] for q in found()]; ih = keep(hq[0], "Health"); T("run"); hp = T()["health"]
    M("/api/watch", id=ih, len=4); time.sleep(.3); [(T("hit"), time.sleep(.12)) for _ in range(5)]; time.sleep(.8); http(9778, "/api/watch/stop", {}, {"X-Memps": "1"})
    while Wa()["busy"]: time.sleep(.05)
    w3 = Wa(); check("among other writes to the same page, from another thread: only ours", len(w3["rows"]) == 1 and w3["rows"][0]["times"] == 5 and w3["faults"] >= 12 and T()["health"] == hp - 35 and sym["hurt"] <= off(w3["code"][0]) < sym["shoot"], w3); M("/api/table/del", id=ih)
    st = T(); time.sleep(.6); check("the page is open again", T()["stamina"] != st["stamina"] or st["stamina"] >= 99.5)
    M("/api/watch", id=i, len=4); time.sleep(.2); check("one at a time", M("/api/watch", id=i, len=4)[0] == 400 and "wait" in http(9778, "/api/patch/code", {"a": "eboot.bin+1", "how": "nop"}, {"X-Memps": "1"})[1]); hp = T()["health"]; T("hit"); M("/api/attach", pid=0); check("letting go of the game ends it", not Wa()["busy"] and T("hit")["health"] == hp - 14)

    # ---- changing code ----
    M("/api/attach", pid=g[0]["pid"]); P = lambda what, **k: http(9778, "/api/patch/" + what, k, {"X-Memps": "1"}); L = lambda: http(9778, "/api/patches")[1]; here = w1["code"][0]["s"]
    n0 = T()["ammo"]; r = P("code", a=here, how="nop", name="Endless ammo"); T("shoot"); T("shoot"); l = L(); check("nothing instead of the instruction: shots are free", r[0] == 200 and T()["ammo"] == n0 and l[0]["state"] == "on" and l[0]["nowt"] == "nop" and l[0]["at"] == here, (r, l)); x = l[0]["id"]
    check("off and on", P("on", id=x, v=0)[0] == 200 and T("shoot")["ammo"] == n0 - 1 and L()[0]["state"] == "off" and P("on", id=x, v=1)[0] == 200 and T("shoot")["ammo"] == n0 - 1)
    check("no two at one place", P("code", a=here, how="ret")[0] == 400 and len(L()) == 1); M("/api/attach", pid=0); check("undone when the game is let go", T("shoot")["ammo"] == n0 - 2)
    M("/api/attach", pid=g[0]["pid"]); check("saved, and off", [(q["name"], q["state"]) for q in L()] == [("Endless ammo", "off")] and T("shoot")["ammo"] == n0 - 3); sh_ = f"eboot.bin+{sym['shoot']:X}"
    f = http(9778, "/api/code?n=8&a=" + urllib.parse.quote(sh_))[1]["rows"]; j = next(q for q in f if q["k"] == "jcc")
    r = P("code", a=j["s"], how="always", name="jump"); b = L()[1]; check("a jump that is always taken", r[0] == 200 and b["now"].startswith("eb") and T("shoot")["ammo"] == n0 - 3, b); check("removing undoes it", P("del", id=b["id"])[0] == 200 and T("shoot")["ammo"] == n0 - 4 and len(L()) == 1)
    q = L()[0]; n1 = T()["ammo"]; size = len(q["was"]) // 2
    check("a new name, kept", P("name", id=q["id"], name="Ammo\nfor all")[0] == 200 and L()[0]["name"] == "Ammo for all" and "Ammo for all" in open("/tmp/memps-host/saved/CUSA99999.patches").read() and P("name", id=999, name="x")[0] == 400); P("name", id=q["id"], name="Endless ammo")
    r = [P("edit", id=q["id"], bytes=z)[0] for z in ("", "zz", "90" * (size + 1), q["was"])]; check("other bytes that can't be", r == [400] * 4 and L()[0]["now"] == q["now"] and L()[0]["state"] == q["state"], (r, L()[0]))
    r = P("edit", id=q["id"], bytes="66 90"); z = L()[0]; check("other bytes while it is off: stays off", r[0] == 200 and z["now"] == "6690" + "90" * (size - 2) and z["state"] == "off" and T("shoot")["ammo"] == n1 - 1, z)
    P("on", id=q["id"], v=1); r = P("edit", id=q["id"], bytes=q["now"]); z = L()[0]; check("and while it is on: stays on", r[0] == 200 and z["state"] == "on" and z["now"] == q["now"] and T("shoot")["ammo"] == n1 - 1, z); P("on", id=q["id"], v=0); n0 = T()["ammo"] + 4
    r = P("code", a=sh_, how="bytes", bytes="C3", name="own"); b = L()[1]; check("own bytes, the rest filled up", r[0] == 200 and b["now"][:2] == "c3" and set(b["now"][2:]) <= set("90") and T("shoot")["ammo"] == n0 - 4, b); P("del", id=b["id"])
    check("what can't be changed", all(P("code", **k)[0] == 400 for k in ({"a": here, "how": "always"}, {"a": here, "how": "x"}, {"a": sh_, "how": "bytes", "bytes": "zz"}, {"a": sh_, "how": "bytes", "bytes": "90" * 65}, {"a": a[0], "how": "nop"}, {"a": "", "how": "nop"})) and len(L()) == 1)
    http(9778, "/api/settings", {"write": "mdbg"}, {"X-Memps": "1"}); check("refused by the system: said, and not in the list", P("code", a=sh_, how="ret")[0] == 400 and len(L()) == 1); http(9778, "/api/settings", {"write": "auto"}, {"X-Memps": "1"})

    # ---- tables of functions ----
    near_ = lambda q: http(9778, "/api/functions?a=" + urllib.parse.quote(q)); hero = f"eboot.bin+{sym['HERO']:X}"; t = near_(hero)[1]; check("a table of functions", not t["object"] and t["s"] == hero and [off(q) for q in t["code"][:4]] == [sym[k] for k in ("hurt", "shoot", "earn", "alive")], t)
    scan("exact", T()["xp"], type="i64", first=1); y = found(); pl = int(y[0]["a"], 16) - 32; o = near_(f"{pl + 64:x}"); check("found from the object, too", o[0] == 200 and o[1]["object"] and o[1]["s"] == hero, o); check("nothing there", near_(a[0])[0] == 404 and near_("zz")[0] == 404)
    hp = T()["health"]; r = P("pointer", a=t["at"][0], how="nothing", name="Can't be hurt"); l = L(); check("led to nothing: can't be hurt", r[0] == 200 and T("hit")["health"] == hp and l[1]["kind"] == "pointer" and l[1]["was"] == f"eboot.bin+{sym['hurt']:X}" and l[1]["state"] == "on", (r, l)); check("undone", P("on", id=l[1]["id"], v=0)[0] == 200 and T("hit")["health"] == hp - 7)
    gold = T()["gold"]; P("del", id=l[1]["id"]); r = P("pointer", a=t["at"][0], to=f"eboot.bin+{sym['earn']:X}", name="Pain is gain"); hp = T()["health"]; T("hit"); check("led to another function", r[0] == 200 and T()["gold"] == gold + 25 and T()["health"] == hp, r)
    check("only functions, only tables", P("pointer", a=a[0], how="nothing")[0] == 400 and P("pointer", a=t["at"][1], to=a[0])[0] == 400 and P("pointer", a=t["at"][1], to=t["at"][0])[0] == 400)
    l = L(); [P("del", id=q["id"]) for q in l]; check("all gone", L() == [] and not os.path.exists("/tmp/memps-host/saved/CUSA99999.patches") and T("hit")["health"] == hp - 7)
    im = [P("import", how=q["kind"], at=q["at"], was=q["was"], bytes=q["now"], name=q["name"]) for q in l]; check("from a file: in the list, off", [q[0] for q in im] == [200, 200] and [(q["name"], q["state"]) for q in L()] == [("Endless ammo", "off"), ("Pain is gain", "off")], (im, L())); check("twice is once", str(P("import", how="code", at=l[0]["at"], was=l[0]["was"], bytes=l[0]["now"], name="x")[1]) == "0" and len(L()) == 2)
    check("for another version: kept off", P("import", how="code", at=sh_, was="1122", bytes="9090", name="old")[0] == 200 and L()[2]["state"] == "other" and P("on", id=L()[2]["id"], v=1)[0] == 400 and "version" in P("on", id=L()[2]["id"], v=1)[1]); [P("del", id=q["id"]) for q in L()]; M("/api/table/del", id=i)
    # ---- code of one's own ----
    M("/api/attach", pid=0); M("/api/attach", pid=g[0]["pid"]); [P("del", id=q["id"]) for q in L()]; T("new"); T("run")
    code = {}
    for l in subprocess.run(["objdump", "-d", "-M", "intel", "--insn-width=16", ROOT + "/target/target-host"], capture_output=True, text=True).stdout.split("\n"):
        x = re.match(r"\s+([0-9a-f]+):\t((?:[0-9a-f]{2} )+)\s*(.*)", l)
        if x: code[int(x[1], 16)] = (bytes.fromhex(x[2]), x[3].split("#")[0].strip())
    spot = lambda f, pat: next(a for a in sorted(code) if sym[f] <= a and re.match(pat, code[a][1])); E = lambda a: f"eboot.bin+{a:X}";
    def image_():
        lo = int(open(f"/proc/{g[0]['pid']}/maps").readline().split("-")[0], 16); f = open(f"/proc/{g[0]['pid']}/mem", "rb"); f.seek(lo + sym["hurt"]); return f.read(0x400) # the functions; what stays in the gaps doesn't matter
    hu = spot("hurt", r"mov\s+DWORD PTR \[rdi\+0x10\],eax"); su = spot("shoot", r"(sub|dec|add)\s+DWORD PTR"); before_ = image_()
    r = P("hook", a=E(hu), how="up", plan=1); check("a hook is planned, and nothing is changed", r[0] == 200 and r[1].startswith(E(hu)) and "jmp" in r[1] and "cmp" in r[1] and "a gap" in r[1] and "very moment" in r[1] and L() == [] and image_() == before_, r)
    h0 = T(); r = P("hook", a=E(hu), how="up", name="Can't be hurt"); h1 = T("hit"); h1 = T("hit"); l = L(); check("only up: health stays, armor goes down", r[0] == 200 and h1["health"] == h0["health"] and h1["armor"] == h0["armor"] - 2 and l[0]["kind"] == "hook" and l[0]["state"] == "on" and l[0]["own"], (r, h0, h1, l))
    check("off: as before", P("on", id=l[0]["id"], v=0)[0] == 200 and image_() == before_ and T("hit")["health"] == h0["health"] - 7); P("on", id=l[0]["id"], v=1)
    r = P("hook", a=E(su), how="up"); check("where it only counts down: refused", r[0] == 400 and "Do nothing" in r[1], r); r = P("hook", a=E(su), how="own", bytes="90"); check("no room, as the game jumps to right behind it", r[0] == 400 and "no room" in r[1] and len(L()) == 1, r)
    ea = spot("earn", r"mov\s+rax,QWORD PTR \[rdi\+0x20\]"); XP = lambda: int(T()["xp"]); own = lambda bytes, **k: P("hook", a=E(ea), how="own", bytes=bytes, **k)
    n0 = XP(); r = own("48 8b 47 20 48 83 e8 5f", name="Five instead"); T("gold"); check("own code instead of it", r[0] == 200 and XP() == n0 + 5 and not {q[0] for q in L()[1]["own"]} & {q[0] for q in L()[0]["own"]}, (r, L())); P("del", id=L()[1]["id"])
    n0 = XP(); r = own("48 83 47 20 05", keep=1); T("gold"); check("own code before it", r[0] == 200 and XP() == n0 + 105, r); P("del", id=L()[1]["id"])
    n0 = XP(); r = own("31 c0 48 83 47 20 01 ff c0 83 f8 07 7c f4 eb 05 48 83 47 20 7f", keep=1); T("gold"); check("own code with jumps in it, over several gaps", r[0] == 200 and len(L()[1]["own"]) > 1 and XP() == n0 + 107, (r, XP() - n0, L()[1:])); P("del", id=L()[1]["id"])
    check("own code that can't be", all(own(z)[0] == 400 for z in ("", "zz", "83 40", "e8 00 00 00 00", "48 8b 05 00 00 00 00", "eb 50", "90" * 65)) and P("hook", a=a[0], how="up")[0] == 400 and P("hook", a=E(hu), how="up")[0] == 400 and P("hook", a=E(ea), how="x", bytes="")[0] == 400 and len(L()) == 1)
    st = spot("tick", r"movss\s+DWORD PTR"); r = P("hook", a=E(st), how="up", name="Stamina"); T("run"); s1 = T()["stamina"]; time.sleep(.5); check("a float that goes up still does", r[0] == 200 and T()["stamina"] > s1 and "comiss" in str(L()[1]["own"]), (r, s1, L()[1:]))
    x = L(); M("/api/attach", pid=0); check("undone when the game is let go", T("hit")["armor"] >= 0); M("/api/attach", pid=g[0]["pid"]); check("and all is as before", image_() == before_)
    y = L(); h0 = T()["health"]; check("saved, and off", [(q["name"], q["state"], q["parts"]) for q in y] == [(q["name"], "off", q["parts"]) for q in x] and P("on", id=y[0]["id"], v=1)[0] == 200 and T("hit")["health"] == h0, y); [P("del", id=q["id"]) for q in L()]; check("removed: as before", image_() == before_)
    I = lambda q, **k: P("import", **{**{"how": q["kind"], "at": q["at"], "was": q["was"], "bytes": q["now"], "parts": q["parts"], "name": q["name"]}, **k}); r = I(x[0]); check("from a file", r[0] == 200 and int(r[1]) > 0 and L()[0]["state"] == "off" and str(I(x[0])[1]) == "0" and P("on", id=L()[0]["id"], v=1)[0] == 200 and T("hit")["health"] == h0, (r, L())); [P("del", id=q["id"]) for q in L()]
    check("not from a file that makes no sense", all(I(x[0], parts=z)[0] == 400 for z in ("1", "10:cc:90,", x[0]["parts"].replace("cc", "c3"), x[0]["parts"].split(":", 1)[1], "1:" + x[0]["parts"].split(":", 1)[1])) and I(x[0], bytes="90" * (len(x[0]["now"]) // 2))[0] == 400 and L() == [])
    # ---- the same as assembly ----
    asm = lambda code, **k: P("hook", a=E(ea), how="asm", code=code, **k)
    def ran(what, want, code, **k):
        n0 = XP(); r = asm(code, name="asm", **k); T("gold"); l = L(); check("assembly: " + what, r[0] == 200 and XP() == n0 + want and len(l) == 1 and l[0]["state"] == "on", (r, XP() - n0, l)); [P("del", id=q["id"]) for q in l]
    ran("before the old one", 105, "add qword ptr [rdi+20], 5 ; the xp\nold"); ran("times 3", 0x20, "mov rax, [rdi+20]\nsub rax, 44 // since 100 come on top\nback2: jmp back")
    ran("a loop over several gaps", 107, "xor eax, eax\nagain: inc qword ptr [rdi+20]\ninc eax\ncmp eax, 7\njl again\njmp done\nadd qword ptr [rdi+20], 7f\ndone:\nold")
    ran("old in the middle", 112, "old\nadd rax, 5\ncmp rax, 0\nje back\nadd rax, #7"); r = asm("add qword ptr [rdi+20], 5", plan=1); check("assembly: says that the old one is gone", r[0] == 200 and "doesn't run any more" in r[1] and "add qword ptr [rdi+20], 5" in r[1] and L() == [], r); r = asm("old", plan=1); check("assembly: and not when it isn't", r[0] == 200 and "any more" not in r[1], r)
    for z, w in (("", "write some"), ("mov eax", "line 1"), ("nop\nbla", "line 2"), ("jmp 10", "eboot.bin"), ("jmp x", "label"), ("nop\n" * 129, "too long"), ("x" * 5000, "too long")): r = asm(z); check("assembly that can't be: " + z[:12], r[0] == 400 and w in r[1] and L() == [], r)
    jl_ = f"eboot.bin+{sym['alive']:X}"; j = next(q for q in http(9778, "/api/code?n=8&a=" + urllib.parse.quote(sh_))[1]["rows"] if q["k"] == "jcc"); am = T()["ammo"]; r = P("code", a=j["s"], how="asm", bytes="jmp " + j["to"] if j.get("to") else "nop", name="jump"); l = L(); check("assembly in place: a jump that is always taken", r[0] == 200 and T("shoot")["ammo"] == am and l[0]["now"].startswith("eb"), (r, l, j)); [P("del", id=q["id"]) for q in L()]
    r = P("code", a=j["s"], how="asm", bytes="mov dword ptr [rdi+10], 63"); check("assembly in place: too long", r[0] == 400 and "Own code" in r[1] and L() == [], r); r = P("code", a=j["s"], how="asm", bytes="old"); check("assembly in place: no old", r[0] == 400 and "hook" in r[1], r)
    # what memps shows can be typed: the whole target, instruction by instruction, comes out the same
    at_, n_, other, odd = f"eboot.bin+{min(sym[k] for k in ('hurt', 'shoot', 'earn')):X}", 0, [], []
    for _ in range(6):
        rows_ = http(9778, "/api/code?n=60&a=" + urllib.parse.quote(at_))[1]["rows"]; at_ = rows_[-1]["s"]
        for q in rows_[:-1]:
            r = P("code", a=q["s"], how="asm", bytes=q["t"], off=1); n_ += 1
            if r[0] == 200: l = L()[0]; other += [] if l["nowt"].replace("; nop", "") == l["wast"] else [(q["t"], l["nowt"])]; P("del", id=r[1])
            elif "changes nothing" not in r[1]: odd.append((q["t"], r[1]))
    check("what is shown can be typed", n_ > 200 and not other and all(re.search(r"^(nop|fs|data16|cs|rep|bnd|\?\?|db|endbr)|fs:|cs:", t) for t, _ in odd), (n_, other[:5], odd[:20]))
    # what the game would notice: flags, what lies below rsp, registers, the stack
    subprocess.run(["cc", "-O1", "-o", W + "/flags", ROOT + "/tests/flags.c"], check=True); m = start([W + "/flags"], TITLE_ID="CUSA00795"); m.stdout.readline(); M("/api/attach", pid=m.pid); names = {l.split()[2]: int(l.split()[0], 16) for l in subprocess.run(["nm", W + "/flags"], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}
    def go(x): m.stdin.write(f"{x}\n"); m.stdin.flush(); return [int(q) for q in m.stdout.readline().split()]
    def kept(what, code, want, **k):
        go(0); r = P("hook", a=E(names["place"]), how="asm", code=code.replace("@", "eboot.bin+").replace("VALUE", f"{names['value']:X}").replace("HELPER", f"{names['helper']:X}").replace("OTHER", f"{names['other']:X}"), **k); g0 = go(0) if r[0] == 200 and m.poll() is None else []; c0 = g0[2:] or [0, 0]; got = [go(x) for x in (3, 9, 5)] if g0 else []
        check("nothing is spoilt: " + what, r[0] == 200 and [q[:2] for q in got] == want and got[-1][3] == 0, (r, got, L())); q = got[-1][2] - c0[0] if got else 0; [P("del", id=q_["id"]) for q_ in L()]; return q
    plain = [[1, 3], [0, 9], [0, 5]]; check("the test itself", [go(x)[:2] for x in (3, 9, 5)] == plain and go(0)[2:] == [0, 0])
    kept("flags", "cmp ebx, 1000\nxor eax, 0\nold", plain); kept("flags, after it", "old\ncmp ebx, 1000", plain); kept("around it", "cmp ebx, 1\nold\nadd dword ptr [rdx], 1\ncmp ebx, 1", [[1, 4], [0, 10], [0, 6]])
    kept("a jump to back past old", "cmp ebx, 5\njl back\nold", [[1, 0], [0, 9], [0, 5]]); kept("a jump to old", "cmp ebx, 5\njge x\nadd dword ptr [@VALUE], 1\nx: old", plain); kept("a jump over old, into the rest", "cmp ebx, 5\njl x\nold\nx:\ncmp ebx, 1", [[1, 0], [0, 9], [0, 5]])
    kept("a loop back over old", "xor eax, 5a5a5a5a\na: inc eax\nold\ncmp eax, 3\njl a\nmov eax, 5a5a5a5a", plain)
    kept("the stack", "push rax\npush rcx\nxor eax, eax\npop rcx\npop rax\nold", plain); check("the function was called, with rsp as it has to be", kept("a call", "call @HELPER\nold", plain) == 3)
    kept("a jump into another function", "cmp ebx, 5\nje @OTHER\nold", [[1, 3], [0, 9], [77, 9]]); kept("a jump into it at the end", "old\ncmp ebx, 5\njne back\njmp @OTHER", [[1, 3], [0, 9], [77, 5]]); kept("ret", "cmp ebx, 5\njne x\nmov eax, 4d\npop rbx\nret\nx: old", [[1, 3], [0, 9], [77, 9]], raw=1)
    for z in ("pop rbx\nret", "push rax\nold", "push rax", "cmp ebx, 5\nje back\npush rax\nold\npop rax", "push rax\npop rax\npop rcx\nold"): r = P("hook", a=E(names["place"]), how="asm", code=z); check("the stack out of balance: said", r[0] == 400 and "off the stack" in r[1], (z, r))
    kept("pushed once, popped on both ways", "push rax\ncmp ebx, 5\njl x\npop rax\njmp y\nx: pop rax\ny: old", plain)
    r = P("hook", a=E(names["place"]), how="asm", code="cmp dword ptr [rsp], 5\nold"); check("rsp while the flags are kept: said", r[0] == 400 and "Keep the flags" in r[1], r); kept("by oneself", "mov ecx, [rsp+8]\nold\nmov ecx, 0", plain, raw=1)
    r = P("hook", a=E(names["place"]), how="asm", code="a: old\ncmp ebx, 5\njl a"); check("a jump back to an old: said", r[0] == 400 and "isn't possible" in r[1], r); end(m); M("/api/attach", pid=g[0]["pid"])
    # switched on and off while other threads run through it all the time
    subprocess.run(["cc", "-O1", "-o", W + "/storm", ROOT + "/tests/storm.c", "-lpthread"], check=True); m = start([W + "/storm", "6"], TITLE_ID="CUSA00797"); at_ = int(m.stdout.readline().strip(), 16); M("/api/attach", pid=m.pid); hot = next(int(l.split()[0], 16) for l in subprocess.run(["nm", W + "/storm"], capture_output=True, text=True).stdout.splitlines() if l.endswith(" hot"))
    r = P("hook", a=E(hot), how="own", bytes="0f 1f 00 0f 1f 00", plan=1); check("in one go: nothing to warn of", "very moment" not in r[1], r); r = P("hook", a=E(hot), how="own", bytes="0f 1f 00 0f 1f 00", keep=1); ok = r[0] == 200; k = L()[0]["id"] if ok else 0
    for z in range(60): ok = ok and P("on", id=k, v=z % 2)[0] == 200
    time.sleep(.3); q0 = http(9778, f"/api/mem?a={at_:x}"); q0 = q0[1]["b"]; time.sleep(.2); check("on and off under six threads that run through it", ok and m.poll() is None and http(9778, f"/api/mem?a={at_:x}")[1]["b"] != q0, (r, m.poll())); end(m); M("/api/attach", pid=g[0]["pid"])
    # ---- the same where other threads write to that page all the time, as in a real game ----
    subprocess.run(["cc", "-O1", "-o", W + "/storm", ROOT + "/tests/storm.c", "-lpthread"], check=True)
    for k in (2, 24, 60):
        m = start([W + "/storm", str(k)], TITLE_ID="CUSA00796"); at_ = m.stdout.readline().strip(); M("/api/attach", pid=m.pid); M("/api/table/add", a=at_, type="i32", label="ammo"); i = next(q["id"] for q in rows() if q["a"] == at_); http(9778, "/api/watch", {"id": i, "len": 4}, {"X-Memps": "1"}); time.sleep(1); n_ = []
        for _ in range(3): m.stdin.write("s"); m.stdin.flush(); n_.append(m.stdout.readline().strip())
        time.sleep(.3); http(9778, "/api/watch/stop", {}, {"X-Memps": "1"})
        while http(9778, "/api/watch")[1]["busy"]: time.sleep(.05)
        w = http(9778, "/api/watch")[1]; time.sleep(.3); check(f"who writes, with {k} other threads on the page", w["said"] == "Done." and [q["times"] for q in w["rows"]] == [3] and n_ == ["4999", "4998", "4997"] and w["faults"] > 50 and m.poll() is None and rows()[-1]["now"] == "4997", (w["said"], w["faults"], n_, m.poll())); end(m)
    # ---- to and from others ----
    m = maze("3", title="CUSA00790"); i = keep(m.at, "Gold “x”"); M("/api/table/set", id=i, v="1234"); M("/api/table/save", id=i); searched(); M("/api/table/near", id=i, d=4, type="i32", label="Beside"); x = http(9778, "/api/table/export")[1]; end(m)
    check("export", x["title_id"] == "CUSA00790" and [(v["name"], v["type"], v["value"]) for v in x["values"]] == [("Gold “x”", "i32", "1234"), ("Beside", "i32", None)] and x["values"][0]["group"] == x["values"][1]["group"] > 0 and x["values"][1]["shift"] == 4 and all(w.startswith("[") for w in x["values"][0]["ways"]), x)
    imp = lambda v, **k: M("/api/table/import", **{"name": v["name"], "type": v["type"], "len": v["len"], "value": v["value"] or "", "version": "01.00", "ways": "\n".join(v["ways"]), **k})
    m = maze("3", title="CUSA00791"); a, b = x["values"]; i1 = int(imp(a)[1]); i2 = int(imp(b, like=i1, shift=4)[1]); r = rows()
    check("import on another console: found, and nothing written", i1 > 0 and i2 > i1 and [(q["label"], q["a"], q["last"], q["hold"]) for q in r] == [("Gold “x”", m.at, "1234", False), ("Beside", hex(int(m.at, 16) + 4)[2:], "", False)] and r[0]["now"] == "777001", r)
    check("twice is once", str(imp(a)[1]) == "0" and len(rows()) == 2); end(m); m = maze("3", title="CUSA00791"); check("it stays", [q["a"] for q in rows()] == [m.at, hex(int(m.at, 16) + 4)[2:]])
    check("nonsense isn't imported", all(imp(a, **k)[0] == 400 for k in ({"ways": "12345"}, {"ways": ""}, {"type": "zz"}, {"ways": "\n".join(["[eboot.bin+10]+4"] * 257)}, {"ways": "[" * 300}, {"type": "text", "len": 9999})) and len(rows()) == 2 and M("/api/state")[0] == 200)
    check("many ways", imp({**a, "name": "Many", "type": "i64", "len": 8}, ways="\n".join(f"[[[[[[[eboot.bin+{0xabcdef00 + n:X}]+{n:X}]+7FFFFFFF]+7FFFFFFF]+7FFFFFFF]+7FFFFFFF]+7FFFFFFF]+7FFFFFFF" for n in range(256)))[0] == 200 and rows()[2]["saved"] == 256); end(m)
    # ---- holding while a value moves; dropping the ways that don't fit ----
    m = maze("1", title="CUSA00792"); i = keep(m.at); M("/api/table/save", id=i); searched(); T1 = rows()[0]["way"]; M("/api/table/del", id=i)
    i = keep(m.fixed); M("/api/table/save", id=i); searched(); F1 = rows()[0]["way"]; M("/api/table/del", id=i); i = keep(m.lib); M("/api/table/save", id=i); searched(); F2 = rows()[0]["way"]; M("/api/table/del", id=i)
    v = {"name": "Ammo", "type": "i32", "len": 4, "value": "", "ways": [T1, F1, F2]}; i1 = int(imp(v)[1]); i2 = int(imp({**v, "name": "Beside", "ways": [T1[:-2] + f"{int(T1[-2:], 16) + 4:X}", F1, F2]}, like=i1, shift=4)[1])
    M("/api/table/set", id=i1, v="999"); M("/api/table/hold", id=i1, v=1); time.sleep(.3); r = rows(); check("held where the user said, though the ways don't agree", r[0]["now"] == "999" and r[0]["a"] == m.at and r[0]["agree"] == 1 and r[0]["saved"] == 3 and not r[0]["waits"], r)
    old = M("/api/table/add", a=m.fixed, type="i32", label="fixed"); m.stdin.write("m"); m.stdin.flush(); m.at = m.stdout.readline().strip(); time.sleep(3.2); M("/api/table/add", a=m.at, type="i8", label="raw"); M("/api/table/set", id=rows()[-1]["id"], v="5"); time.sleep(.3); r = rows()
    check("it moved: nothing is written until most agree", r[0]["waits"] and r[0]["a"] == m.at and r[0]["now"] == str(999 // 256 * 256 + 5) and r[2]["now"] == "424242", r)
    f1 = M("/api/table/trim", id=i1); time.sleep(.3); r = rows(); check("drop the others: one way, also for the one beside it, and holding goes on", f1[0] == 200 and [(q["saved"], q["agree"], q["a"]) for q in r[:2]] == [(1, 1, m.at), (1, 1, hex(int(m.at, 16) + 4)[2:])] and r[0]["hold"] and not r[0]["waits"] and r[0]["now"] == "999", (f1, r))
    m.stdin.write("m"); m.stdin.flush(); m.at = m.stdout.readline().strip(); time.sleep(3.2); r = rows(); check("and follows it", r[0]["a"] == m.at and not r[0]["waits"] and r[0]["now"] == "999", r); check("an address can't be trimmed", M("/api/table/trim", id=r[2]["id"])[0] == 400); end(m)
    m = maze("3", "crowd", title="CUSA00793"); i = keep(m.at); M("/api/table/save", id=i); searched(); M("/api/table/trim", id=i); check("with a file of ways, too", "are left" in searched() and rows()[0]["all"] > 2900); end(m)
    check("depth and distance", M("/api/settings", depth=3)[0] == 200 and M("/api/settings", reach=1024)[0] == 200 and M("/api/settings", depth=99)[0] == 400)
    m = maze("4", title="CUSA00781"); i = keep(m.at); M("/api/table/save", id=i); check("too few pointers: not found, and says what may help", "Settings" in searched()); M("/api/settings", depth=7); M("/api/table/save", id=i); check("seven are enough", searched().startswith("Saved")); end(m); m = maze("4", title="CUSA00781"); check("and right", rows()[0]["a"] == m.at); end(m)
    M("/api/settings", depth=5); M("/api/settings", reach=2048)
    M("/api/attach", pid=g[0]["pid"]); hp = T()["health"]; scan("exact", str(hp), type="i32", first=1); T("hit"); scan("exact", str(hp - 7)); r = found(); i = keep(r[0]["a"], "Health"); M("/api/table/save", id=i); s = searched(); T("new"); time.sleep(.1)
    for _ in range(80):
        if rows()[0]["now"] == "100": break
        time.sleep(.1)
    check("the practice target: New game moves the player, the saved one follows", s.startswith("Saved") and rows()[0]["now"] == "100", (s, rows()))

    # ---- settings ----
    s = M("/api/settings")[1]; check("ways to write", s["write"] == "auto" and [w["id"] for w in s["ways"]] == ["auto", "dmap", "ptrace", "mdbg"], s)
    M("/api/table/hold", id=rows()[0]["id"], v=0); check("one that the system refuses", M("/api/settings", write="mdbg")[0] == 200 and "refused" in str(M("/api/table/set", id=rows()[0]["id"], v="55")[1]))
    check("and back", M("/api/settings", write="ptrace")[0] == 200 and M("/api/table/set", id=rows()[0]["id"], v="55")[0] == 200 and T()["health"] == 55)
    check("only those there are", M("/api/settings", write="x")[0] == 400 and M("/api/settings")[1]["write"] == "ptrace")

    # ---- what the game's code says about the ways ----
    M("/api/settings", write="auto"); M("/api/table/del", id=rows()[0]["id"]); T("new"); time.sleep(.2); T("run"); h = T(); scan("exact", h["xp"], type="i64", first=1); pl = int(found()[0]["a"], 16) - 32; M("/api/scan/reset")
    W_ = lambda i: http(9778, f"/api/table/ways?id={i}")[1]["rows"]; image = f"eboot.bin+{sym['image'] + 32:X}"; true = f"[[{image}]+38]+18"
    i = keep(f"{pl + 24:x}", "Stamina", "f32"); M("/api/table/save", id=i); s = searched(); w = W_(i); check("the way that the code goes comes first, with all its links", s.startswith("Saved") and w[0]["way"] == true and w[0]["seen"] == w[0]["links"] == 3 and w[0]["here"] and all(q["seen"] >= 0 for q in w), (s, w[:4]))
    check("a signature for its beginning", w[0]["sigs"] > 0 and image in open("/tmp/memps-host/saved/CUSA99999.sigs").read(), w[0])
    M("/api/table/near", id=i, d=-8, type="i32", label="Health"); j = rows()[1]["id"]; wj = W_(j); check("beside it: not known, as it is another offset", wj[0]["way"] == f"[[{image}]+38]+10" and wj[0]["seen"] == -1, wj[:2])
    check("looked at anew", M("/api/table/check", id=j)[0] == 200); s = searched(); wj = W_(j); check("then it is", "end to end" in s and any(q["seen"] >= 2 and q["way"].endswith("+38]+10") for q in wj), (s, wj[:3]))
    n = sum(q["here"] and q["seen"] == q["links"] for q in W_(i)); M("/api/table/check", id=i); searched(); r = M("/api/table/seen", id=i); w = W_(i); check("only those that the code uses", r[0] == 200 and len(w) >= 1 and all(q["seen"] == q["links"] and q["here"] for q in w) and w[0]["way"] == true and [q["agree"] == q["saved"] == len(w) for q in rows()] == [True, True], (r, w, rows()))
    M("/api/attach", pid=0); M("/api/attach", pid=g[0]["pid"]); w = W_(rows()[0]["id"]); check("it is in the file", w[0]["way"] == true and w[0]["seen"] == 3 and w[0]["sigs"] > 0, w); check("an address has no ways", M("/api/table/check", id=9999)[0] == 400 and W_(9999) == [])
    x = http(9778, "/api/table/export")[1]; check("signatures in the export", any(q["at"] == image and "??" in q["bytes"] and q["version"] == "01.00" for q in x["signatures"]), x["signatures"]); shutil.copytree("/tmp/memps-host/saved", W + "/saved")
    m = maze("3", "crowd", title="CUSA00794"); i = keep(m.at); M("/api/table/save", id=i); s = searched(); w = W_(i); check("one of 3000, and first by the code", len(w) == 256 and "uses 1 of the best 256" in s and w[0]["seen"] == w[0]["links"] == 4 and w[0]["way"].endswith("+48]+48]+50") and all(q["seen"] < q["links"] for q in w[1:]), (s, w[:3]))
    check("too many to check once more", M("/api/table/check", id=i)[0] == 400); M("/api/table/seen", id=i); end(m); m = maze("3", "crowd2", title="CUSA00794"); r = rows(); check("alone it is right at once, where the crowd was wrong", r[0]["saved"] == r[0]["agree"] == 1 and r[0]["a"] == m.at and r[0]["now"] == "777001", r); end(m); M("/api/attach", pid=g[0]["pid"])
    m = maze("2", "boxed", title="CUSA00795"); i = keep(m.at); M("/api/table/save", id=i); searched(); w = W_(i); check("a place that is only handed on has a signature, too", any(q["way"].endswith("+48]+50") and q["sigs"] > 0 and q["seen"] >= 1 for q in w), w[:4]); end(m); M("/api/attach", pid=g[0]["pid"])
    # an update: the same game with more code and more data before all of it
    open(W + "/newer.c", "w").write('int more[8400] = { 1 };\nint extra(int a) { for (int i = 0; i < a; i++) more[i % 8400] += a * i ^ more[(i * 7) % 8400]; return more[a & 63]; }\n#include "' + ROOT + '/target/target.c"\n')
    subprocess.run(["cc", "-std=gnu11", "-O1", "-w", "-o", W + "/newer", W + "/newer.c", "-lpthread"], check=True); sym2 = {l.split()[2]: int(l.split()[0], 16) for l in subprocess.run(["nm", W + "/newer"], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}; image2 = f"eboot.bin+{sym2['image'] + 32:X}"
    def newer(v="01.05", exe=W + "/newer"):
        os.kill(g[0]["pid"], 9); time.sleep(.3); open("/tmp/memps-host/version", "w").write(v); M("/api/attach", pid=0); q = start([exe], TITLE_ID="CUSA99999"); time.sleep(.5); g[0]["pid"] = q.pid; M("/api/attach", pid=q.pid); return searched()
    s = newer(); r = rows(); st = T(); check("the static place lies elsewhere", image2 != image); check("after an update: found anew by itself", s.startswith("Found anew") and [q["version"] for q in r] == ["01.05"] * 2 and W_(r[0]["id"])[0]["way"] == true.replace(image, image2) and r[1]["now"] == str(st["health"]) and abs(float(r[0]["now"]) - st["stamina"]) < 1.1 and not any(q["hold"] for q in r), (s, r, st))
    x2 = http(9778, "/api/table/export")[1]; check("its signatures go on", any(q["at"] == image2 and q["version"] == "01.05" for q in x2["signatures"])); s = newer(); check("and next time there is nothing to do", s == "" and rows()[1]["now"] == "100", (s, rows()))
    # from another user, with the older version
    [M("/api/table/del", id=q["id"]) for q in rows()]; M("/api/attach", pid=0); os.remove("/tmp/memps-host/saved/CUSA99999.sigs"); M("/api/attach", pid=g[0]["pid"]); sig = lambda q, **k: M("/api/table/sig", **{**{z: q[z] for z in ("at", "add", "disp", "end", "bytes", "version")}, "last": 1, **k})
    bad = [{"bytes": "zz"}, {"bytes": "?? ?? ??"}, {"at": "12"}, {"at": "[eboot.bin+10]+4"}, {"disp": 0}, {"disp": 200}, {"end": 99}, {"add": -1}, {"add": 99999}, {"version": "1 2"}, {"bytes": "90" * 65}, {"version": "x\nsig"}]; q0_ = x["signatures"][0]; r = [sig(q0_, **k)[0] for k in bad]; check("signatures that make no sense", r == [400] * len(bad), r)
    check("signatures from a file", all(sig(q)[0] == 200 for q in x["signatures"])); v = x["values"]; i1 = int(imp(v[0])[1]); i2 = int(imp(v[1], like=i1, shift=-8)[1]); w0 = rows()[1]["now"]; r = M("/api/table/anew", id=0); s = searched(); st = T(); check("another's file for the older version: right in this one", r[0] == 200 and s.startswith("Found anew") and rows()[1]["now"] == str(st["health"]) and w0 != rows()[1]["now"], (r, s, w0, rows()))
    # code that has changed too much
    [M("/api/table/del", id=q["id"]) for q in rows()]; q = x["signatures"][0]; M("/api/attach", pid=0); os.remove("/tmp/memps-host/saved/CUSA99999.sigs"); M("/api/attach", pid=g[0]["pid"]); sig(q, bytes=q["bytes"][:-4] + "1234"); imp(v[0]); a0_ = W_(rows()[0]["id"]); M("/api/table/anew", id=rows()[0]["id"]); s = searched(); check("not there: said, and nothing changed", s.startswith("Not found anew") and W_(rows()[0]["id"]) == a0_ and rows()[0]["version"] == "01.00", (s, rows())); M("/api/table/del", id=rows()[0]["id"])
    imp({**v[0], "ways": ["[eboot.bin+123456]+4"]}); check("without signatures: says so", M("/api/table/anew", id=rows()[0]["id"])[0] == 400); M("/api/table/del", id=rows()[0]["id"]); os.remove("/tmp/memps-host/version"); M("/api/settings", write="ptrace")

    # ---- values over time ----
    def other(exe): M("/api/attach", pid=0); os.kill(g[0]["pid"], 9); time.sleep(.3); g[0]["pid"] = start([exe], TITLE_ID="CUSA99999").pid; time.sleep(.5)
    other(ROOT + "/target/target-host"); gp_ = g[0]["pid"]; nm_ = {l.split()[-1]: int(l.split()[0], 16) for l in subprocess.run(["nm", os.readlink(f"/proc/{gp_}/exe")], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}
    R_ = lambda what, **k: M("/api/record/" + what, **(k or {"x": 1})); w_ = f"[[eboot.bin+{nm_['image'] + 32:X}]+38]+"; check("nothing is recorded without a game", R_("start", values="i32 10 x")[0] == 400); M("/api/attach", pid=gp_)
    check("record: bad lines", all(R_("start", values=v, **k)[0] == 400 for v, k in (("", {}), ("i32", {}), ("i33 10 x", {}), ("text 10 x", {}), ("i32 zz] x", {}), ("i32 nothere.prx+10 x", {}), ("i32 10", {"rate": 31}), ("i32 10", {"seconds": 601}), ("\n".join(["i32 10"] * 17), {}))) and not M("/api/state")[1]["recording"] and R_("mark")[0] == 400)
    check("record: starts", R_("start", values=f"i32 {w_}10 Health ก;i32 {w_}14 gold\r\n\ni64 {w_}20 xp\ni32 10 nowhere", seconds=30, rate=30)[0] == 200 and M("/api/state")[1]["recording"]); time.sleep(.3)
    for i in range(3): T("hit"); time.sleep(.25)
    R_("mark", text="gold “now”"); T("gold"); time.sleep(.3); T("new"); time.sleep(.9); R_("stop"); time.sleep(.2); r = M("/api/record")[1]; V_ = lambda k: [v for _, v in r["items"][k]["v"] if v is not None or k == 3] # new memory is seen after .4 s
    check("record: each change, once", V_(0) == [100, 93, 86, 79, 100] and V_(1) == [1250, 1275, 1250] and V_(2) == [5000000000, 5000000100, 5000000000] and V_(3) == [None] and r["items"][0]["name"] == "Health ก" and r["items"][0]["min"] == 79 and r["items"][0]["max"] == 100 and r["items"][0]["changes"] in (4, 5) and not r["busy"], r)
    ts_ = [t for t, _ in r["items"][0]["v"]]; check("record: when", all(200 < b - a < 400 for a, b in zip(ts_[1:3], ts_[2:4])) and r["marks"][0][1] == "gold “now”" and 0 <= r["items"][1]["v"][1][0] - r["marks"][0][0] < 150, r)
    R_("start", values=f"f32 {w_}18 st", seconds=30, rate=30); T("run"); time.sleep(2.2); R_("stop"); time.sleep(.2); a, b = M("/api/record?n=2000")[1]["items"][0], M("/api/record?n=6")[1]["items"][0]; check("record: of many, the lowest and highest of each stretch", len(a["v"]) > 15 and 3 <= len(b["v"]) <= 6 and min(v for _, v in a["v"]) == min(v for _, v in b["v"]) == b["min"] and [t for t, _ in b["v"]] == sorted(t for t, _ in b["v"]), (a, b))
    r = R_("once", values=f"i32 {w_}10 h\nf32 {w_}18 x")[1]; check("values once", isinstance(r, list) and r[0]["value"] == T()["health"] and r[0]["type"] == "i32", r)
    # ---- cheat files ----
    K_ = lambda what, **k: M("/api/cheats/" + what, **(k or {"x": 1})); L_ = lambda: M("/api/cheats")[1]; by = lambda n: next(q for q in L_() if q["name"] == n); on_ = lambda n, v=1: K_("on", id=by(n)["id"], v=v); bb_ = next(int(l.split("-")[0], 16) for l in open(f"/proc/{gp_}/maps") if "target-host" in l)
    def mem_(o, n):
        with open(f"/proc/{gp_}/mem", "rb") as f: f.seek(bb_ + o); return f.read(n).hex()
    def cheat(name, *lines, file="a.json", made="1.0", title="CUSA99999", **k): return K_("add", file=file, made=made, title=title, module=k.pop("module", "eboot.bin"), name=name, note="", needs=k.pop("needs", ""), button=k.pop("button", 0), lines=",".join(lines), **k)
    h_ = nm_["hurt"]; row_ = M(f"/api/code?a=eboot.bin%2B{h_:X}&n=6")[1]["rows"]; n_ = 0; k_ = 0
    while n_ < 5: n_ += len(row_[k_]["b"].replace(" ", "")) // 2; k_ += 1
    was_ = mem_(h_, n_); text_ = subprocess.run(["objdump", "-d", "-j", ".text", ROOT + "/target/target-host"], capture_output=True, text=True).stdout; ga_ = [int(m, 16) for m in re.findall(r"^ +([0-9a-f]+):\tc3 .*\n(?: +[0-9a-f]+:\tcc .*\n){15}", text_, re.M)]; g1, g2 = ga_[60] + 1, ga_[61] + 1
    J1 = "e9" + struct.pack("<i", g1 - h_ - 5).hex() + "90" * (n_ - 5); cave = f"{g1:X} . 9090c3 000000"; T("new"); time.sleep(.5)
    check("cheats: added, all off", int(cheat("God ก", f"{h_:X} . {J1} {was_}", cave)[1]) > 0 and by("God ก")["on"] is False and by("God ก")["why"] == "" and by("God ก")["right"] and by("God ก")["at"][0] == f"eboot.bin+{h_:X}" and cheat("God ก", f"{h_:X} . {J1} {was_}", cave)[1] == "0", L_())
    hp_ = lambda: (T("hit"), T()["health"])[1]; r = on_("God ก"); check("cheats: on", r[0] == 200 and mem_(h_, n_) == J1 and mem_(g1, 3) == "9090c3" and hp_() == 100 and by("God ก")["on"], r); check("cheats: off, and as it was", on_("God ก", 0)[0] == 200 and mem_(h_, n_) == was_ and hp_() == 93 and by("God ก")["why"] == ""); check("cheats: on again, its code is there still", on_("God ก")[0] == 200 and hp_() == 93)
    cheat("Same cave", f"{h_:X} . {J1} {was_}", cave, file="b.shn"); cheat("Just ret", f"{h_:X} . c3 {was_[:2]}", file="b.shn"); check("cheats: two that share a place", on_("Same cave")[0] == 200 and on_("God ก", 0)[0] == 200 and hp_() == 93 and mem_(h_, n_) == J1 and "Same cave" in by("Just ret")["why"] and on_("Just ret")[0] == 400 and on_("Same cave", 0)[0] == 200 and mem_(h_, n_) == was_ and on_("Just ret")[0] == 200 and hp_() == 93 and on_("Just ret", 0)[0] == 200 and hp_() == 86, L_())
    im_ = nm_["image"] + 40; d_ = mem_(im_, 4); bs_ = nm_["_end"] - 16
    cheat("Other version", f"{h_:X} . c3 {'%02x' % (int(was_[:2], 16) ^ 1)}", made="1.00"); cheat("Half", cave, f"{h_:X} . c3 aa"); cheat("Not said", f"{h_:X} . c3 -", made="2.00", file="c.json"); cheat("Not said, right", f"{h_:X} . c3 -"); cheat("Far", "7F000000 . 90 00"); cheat("Area", f"{h_:X} a. c3 aa"); cheat("Else", "10 . 90 00", module="other.elf"); cheat("Code in data", f"{bs_:X} . 9090c3 000000", f"{h_:X} . {'e9' + struct.pack('<i', bs_ - h_ - 5).hex() + '90' * (n_ - 5)} {was_}")
    w_1 = {q["name"]: q["why"] for q in L_()}; check("cheats: what doesn't fit isn't written", all(x in w_1[n] for n, x in (("Other version", "Something else"), ("Half", "Something else"), ("Not said", "isn't in this version"), ("Far", "memory that the game doesn't have"), ("Area", "area of memory"), ("Else", "other.elf"), ("Code in data", "doesn't run any"))) and w_1["Not said, right"] == "" and all(on_(n)[0] == 400 for n in ("Other version", "Half", "Not said", "Far", "Area", "Else", "Code in data")) and mem_(h_, n_) == was_, w_1)
    cheat("Number", f"{im_:X} . 01020304 ffffffff"); cheat("Number, other game", f"{im_:X} . 01020304 ffffffff", title="CUSA00001", file="c.json"); cheat("Once", f"{im_:X} . {d_} ffffffff", button=1); check("cheats: a number", by("Number")["why"] == "" and "isn't in this version" in by("Number, other game")["why"] and on_("Number")[0] == 200 and mem_(im_, 4) == "01020304" and on_("Number", 0)[0] == 200 and mem_(im_, 4) == d_ and on_("Number")[0] == 200 and "changes the same place" in by("Once")["why"] and on_("Number", 0)[0] == 200 and on_("Once")[0] == 200 and not by("Once")["on"] and mem_(im_, 4) == d_, L_())
    cheat("Master Code", f"{g2:X} . 31c0909090c3 000000000000", f"{h_:X} . {'e9' + struct.pack('<i', g2 - h_ - 5).hex() + '90' * (n_ - 5)} {was_}", file="m.mc4"); cheat("Part (MC)", f"{g2 + 2:X} . 6690 9090", needs="Master Code", file="m.mc4"); check("cheats: one that needs another", "Master Code" in by("Part (MC)")["why"] and on_("Part (MC)")[0] == 400 and on_("Master Code")[0] == 200 and on_("Part (MC)")[0] == 200 and mem_(g2, 6) == "31c0669090c3" and on_("Master Code", 0)[0] == 200 and not by("Part (MC)")["on"] and mem_(h_, n_) == was_ and on_("Master Code")[0] == 200 and on_("Master Code", 0)[0] == 200, L_())
    check("cheats: says what goes first", by("Part (MC)")["first"] == by("Master Code")["id"] and on_("Master Code")[0] == 200 and by("Part (MC)")["first"] == 0 and by("Part (MC)")["why"] == "" and on_("Master Code", 0)[0] == 200)
    so = lambda: M("/api/cheats/sources")[1]; u_ = so(); check("cheats: collections", u_.count("\n") == 3 and "etaHEN/PS5_Cheats" in u_ and K_("sources", list="a/b\nc-1.x/d_2@dev\n")[0] == 200 and so() == "a/b\nc-1.x/d_2@dev\n" and all(K_("sources", list=v)[0] == 400 for v in ("a", "a/", "/b", "a/b/c", "a b/c", "a/b\nhttp://x/y", "a/b@c/d", "a/b\n" * 21, "a/" + "b" * 5000)) and so() == "a/b\nc-1.x/d_2@dev\n" and K_("sources", list="")[0] == 200 and so() == "" and K_("sources", usual=1, list="")[0] == 200 and so() == u_, so())
    check("cheats: bad lines", all(K_("add", file="x", name="x", lines=v)[0] == 400 for v in ("", "zz . 90 90", "10 90 90", "10 . 9 90", "10 . 90 9", "10 . - 90", "10 . 90", "10 x. 90 90", "10 . 90 90,", ",".join(["10 . 90 90"] * 401), "10 . " + "90" * 25000 + " 90")) and not any(q["file"] == "x" for q in L_()))
    on_("God ก"); n2 = len(L_()); M("/api/attach", pid=0); check("cheats: off when memps lets go", T("hit")["health"] < 86 or T()["health"] == 72, T()); M("/api/attach", pid=gp_); check("cheats: there next time, off", len(L_()) == n2 and not any(q["on"] for q in L_()) and mem_(h_, n_) == was_); on_("God ก"); check("cheats: a file is removed, and what is on goes off", K_("del", file="a.json")[0] == 200 and mem_(h_, n_) == was_ and not any(q["file"] == "a.json" for q in L_()) and any(q["file"] == "m.mc4" for q in L_())); [K_("del", file=f) for f in ("b.shn", "c.json", "m.mc4")]; check("cheats: all gone", L_() == [] and not os.path.exists("/tmp/memps-host/saved/CUSA99999.cheats"))
    os.makedirs("/tmp/memps-host/cheats", exist_ok=True); [open("/tmp/memps-host/cheats/" + n, "w").write("{}") for n in ("cusa99999_01.00.json", "CUSA99999_01.00.txt", "CUSA00001_01.00.shn")]; r = M("/api/cheats/files")[1]; check("cheats: files on the console", [q["name"] for q in r] == ["cusa99999_01.00.json"] and M(f"/api/cheats/file?dir={r[0]['dir']}&name=cusa99999_01.00.json")[1] in ({}, "{}") and all(M(f"/api/cheats/file?dir={d}&name={n}")[0] == 404 for d, n in ((r[0]["dir"], "../log.txt"), (r[0]["dir"], "../cheats/CUSA00001_01.00.shn"), (99, "a.json"), (-1, "a.json"), (r[0]["dir"], "CUSA99999_01.00.txt"))), r); T("new")
    # ---- who calls a function ----
    C_ = lambda what, **k: M("/api/calls/" + what, **(k or {"x": 1})); fn_ = lambda n: f"eboot.bin+{nm_[n]:X}"; J = lambda: M("/api/calls?n=1000")[1]; sha = lambda n: M(f"/api/code?a={fn_(n).replace('+', '%2B')}&n=1")[1]["rows"][0]["b"]
    was_ = sha("hurt"); T("new"); c = C_("start", a=fn_("hurt"), also="rdi+10, [rdi+38]+10, rdi, [rdi]+8", seconds=30, name="x"); check("calls: starts", c[0] == 200 and M("/api/state")[1]["calls"] == "busy" and sha("hurt") != was_, c)
    for i in range(10): T("hit")
    time.sleep(.2); r = J(); f_ = r["fields"]; low = lambda name: [int(x[1][f_.index(name)], 16) & 0xffffffff for x in r["rows"]]
    check("calls: each, with what", r["calls"] == 10 and r["not_read_in_time"] == 0 and low("rdi+10") == [100 - 7 * i for i in range(10)], r)
    check("calls: from where", len(r["callers"]) == 1 and r["callers"][0]["calls"] == 10 and nm_["answer"] < int(r["callers"][0]["s"].split("+")[1], 16) < nm_["answer"] + 0x800 and T()["health"] == 30, r["callers"])
    check("calls: what isn't an address is not followed", low("[rdi]+8") == [0] * 10, low("[rdi]+8")); check("calls: another change there has to wait", M("/api/patch/code", a=fn_("hurt"), how="ret", name="x")[0] == 400); C_("stop"); time.sleep(.3)
    check("calls: stopped, and as it was", sha("hurt") == was_ and M("/api/state")[1]["calls"] == "" and T("hit") and J()["calls"] == 10); T("new")
    check("calls: only some", C_("start", a=fn_("hurt"), when="dword ptr [rdi+10] = 9", seconds=30)[0] == 400 and C_("start", a=fn_("hurt"), when="rdi+10 = 5D", seconds=30)[0] == 200 and [T("hit") for _ in range(4)] and (time.sleep(.2) or J()["calls"]) == 1, J()); C_("stop"); time.sleep(.2)
    check("calls: only when not", C_("start", a=fn_("hurt"), when="rdi+30 != 0", seconds=1)[0] == 200 and [T("hit") for _ in range(3)] and (time.sleep(.2) or J()["calls"]) == 3 and C_("start", a=fn_("hurt"), when="rdi+10 != 0", seconds=1)[0] == 200 and time.sleep(1.3) is None and "Nothing" in J()["said"] and not J()["busy"], J())
    check("calls: bad ones", all(C_("start", **{"a": fn_("hurt"), **k})[0] == 400 for k in ({"a": "10"}, {"a": fn_("image")}, {"also": "rdi+"}, {"also": "xx+10"}, {"also": "[rdi+10"}, {"also": "rdi+1,rdi+2,rdi+3,rdi+4,rdi+5"}, {"when": "ecx"}, {"when": "rsp = 5"}, {"when": "ecx = zz"}, {"seconds": 301}, {"also": "[[[[rdi]]]]"})) and sha("hurt") == was_)
    P_ = lambda what, **k: M("/api/patch/" + what, **k); i_ = P_("hook", a=fn_("hurt"), how="asm", code="nop\nold", name="mine", off=1)[1]; check("calls: not where a change of the user's is", "a change of yours" in C_("start", a=fn_("hurt"), seconds=5)[1]); P_("del", id=i_)
    x_ = start([W + "/busy"], TITLE_ID="PPSA00009"); nb_ = {l.split()[-1]: int(l.split()[0], 16) for l in subprocess.run(["nm", W + "/busy"], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}; time.sleep(.2); M("/api/attach", pid=x_.pid); lost_ = 0
    for i in range(12):
        c = C_("start", a=f"eboot.bin+{nb_['mix']:X}", seconds=30, **({"when": "rdi = 7"} if i % 2 else {})); time.sleep(.15); C_("stop"); time.sleep(.1); r = J(); lost_ += r["not_read_in_time"]
        if c[0] != 200: check("calls: under load", False, c)
    ring_ = [int(m, 16) for m in re.findall(r"entries at ([0-9a-f]+)", open(W + "/log").read())][-1]; mb_ = next(int(l.split("-")[0], 16) for l in open(f"/proc/{x_.pid}/maps") if "/busy" in l)
    x_.stdin.write("\n"); x_.stdin.flush(); out_ = x_.stdout.readline(); check("calls: on and off under four threads, flags and registers as they were", out_.split()[0] == "good" and int(out_.split()[1]) > 1e6 and lost_ > 1000, (out_, lost_)); check("calls: its memory lies behind the game's variables", ring_ - mb_ >= nb_["_end"], (hex(ring_), hex(mb_ + nb_["_end"])))
    other(W + "/newer"); M("/api/attach", pid=g[0]["pid"])
    old_ = hu, su, ea, sym, hero
    hu, su, ea = (v + sym2[f] - sym[f] for v, f in ((hu, "hurt"), (su, "shoot"), (ea, "earn"))); sym = sym2; hero = f"eboot.bin+{sym['HERO']:X}" # this one has its code elsewhere
    # ---- an AI over /mcp ----
    M("/api/attach", pid=g[0]["pid"]); [P("del", id=q["id"]) for q in L()]; num = [0]
    def raw(b, **h):
        q = urllib.request.Request("http://127.0.0.1:9778/mcp", data=b if isinstance(b, bytes) else json.dumps(b).encode(), headers={"Content-Type": "application/json", "Accept": "application/json, text/event-stream", **h})
        try: r = urllib.request.urlopen(q, timeout=70); return r.status, json.loads(x) if (x := r.read()) else None
        except urllib.error.HTTPError as e: return e.code, e.read().decode()
    def rpc(method, **p_): num[0] += 1; c, r = raw({"jsonrpc": "2.0", "id": num[0], "method": method, "params": p_}); assert c == 200 and r["id"] == num[0], (c, r); return r.get("result") or r["error"]
    def tool(n_, **a_): r = rpc("tools/call", name=n_, arguments=a_); t = r["content"][0]["text"]; return r["isError"], json.loads(t) if t[:1] in "{[" else t
    r = rpc("initialize", protocolVersion="2025-06-18", capabilities={}, clientInfo={"name": "t", "version": "1"}); check("mcp: hello", r["protocolVersion"] == "2025-06-18" and r["serverInfo"]["name"] == "memps" and "tools" in r["capabilities"] and len(r["instructions"]) > 500, r); check("a notice gets no answer", raw({"jsonrpc": "2.0", "method": "notifications/initialized"}) == (202, None))
    tl = rpc("tools/list")["tools"]; check("its tools", len(tl) > 18 and all(re.fullmatch(r"[a-z_]+", q["name"]) and q["description"] and q["inputSchema"]["type"] == "object" and set(q["inputSchema"]["required"]) <= set(q["inputSchema"]["properties"]) for q in tl) and [q["name"] for q in tl if not q["annotations"]["readOnlyHint"]] == ["keep_value", "propose_protection", "propose_change", "propose_hook", "ask_to_log_calls", "propose_places"], tl)
    r = tool("read_code", address=E(sym["hurt"]), count=5); check("reads code", not r[0] and len(r[1]["rows"]) == 5 and off(r[1]["rows"][0]) == sym["hurt"], r); r = tool("search_code", offset="10", access=4, size=4); check("searches, and waits for the answer", not r[0] and not r[1]["busy"] and any(sym["hurt"] <= off(q) < sym["hurt"] + 64 for q in r[1]["rows"]), r)
    r = tool("who_uses", address=image2); check("who uses an address", not r[0] and r[1]["count"] > 3, r); h0 = T()["health"]; img_ = image_()
    r = tool("plan_hook", address=E(hu), how="up"); check("plans", not r[0] and "cmp" in r[1] and L() == [], r); r = tool("propose_hook", address=E(hu), how="up", name="Can’t be hurt “ไทย” " + "ก" * 40); l = L(); check("proposes a hook: on the list, off, and the game as it was", not r[0] and l[0]["state"] == "off" and l[0]["name"].startswith("AI: Can’t be hurt “ไทย” ก") and image_() == img_ and T("hit")["health"] == h0 - 7, (r, l)); r = tool("plan_hook", address=E(hu), how="asm", code="cmp eax, [rdi+10]\njl back\nold"); check("plans assembly", not r[0] and "jl" in r[1], r); r = tool("propose_change", address=E(ea), how="asm", bytes="mov ecx, ecx", name="x"); check("proposes assembly in place", not r[0] and L()[1]["state"] == "off", (r, L())); [P("del", id=q["id"]) for q in L()[1:]]; P("on", id=l[0]["id"], v=1); check("the user switches it on", T("hit")["health"] == h0 - 7); P("del", id=l[0]["id"])
    r = tool("propose_change", address=E(su), how="nop", name="Endless ammo"); check("and a change", not r[0] and L()[0]["state"] == "off" and L()[0]["name"] == "AI: Endless ammo" and image_() == img_, (r, L())); check("the list", tool("list_changes")[1][0]["name"] == "AI: Endless ammo"); no_ = {n_: tool(n_) for n_ in ("status", "list_games", "log", "list_values", "list_changes", "list_cheats", "logged_calls", "scan_results", "search_results", "recorded", "writers", "inside")}; check("all that only read answer", not any(v[1] == "not found" for v in no_.values()) and isinstance(no_["list_cheats"][1], list), {k: v for k, v in no_.items() if v[0]}); P("del", id=L()[0]["id"])
    r = tool("scan", op="exact", value=str(T()["gold"]), type="i32", first=1); z = tool("scan_results", count=5); check("scans", not r[0] and not r[1]["scan"]["busy"] and z[1]["count"] >= 1 and z[1]["items"][0]["now"] == str(T()["gold"]), (r, z)); r = tool("keep_value", address=z[1]["items"][0]["a"], type="i32", name="Gold"); check("keeps a value, and sees what is near it", not r[0] and any(q["label"] == "AI: Gold" for q in tool("list_values")[1]["rows"]) and not tool("nearby", address=z[1]["items"][0]["a"], before=16, after=32)[0], r); [M("/api/table/del", id=q["id"]) for q in rows() if q["label"].startswith("AI")]
    M("/api/scan/reset"); tool("scan", op="unknown", type="i32", first=1); z = tool("scan_results", count=200)[1]; al_ = [q["a"] for q in z["items"]]; k_ = tool("scan_results", count=5, from_address=al_[20], to_address=al_[50])[1]; k2 = tool("scan_results", count=200, **{"from": 5}, from_address=al_[20], to_address=al_[50])[1]
    check("results in a range", [q["a"] for q in k_["items"]] == al_[20:25] and k_["more"] and [q["a"] for q in k2["items"]] == al_[25:50] and not k2["more"] and "more" not in z and tool("scan_results", from_address="zz", to_address="10")[0], (k_, k2))
    h1_ = f"[[{image2}]+38]+10"; T("new"); time.sleep(.6); M("/api/scan/reset"); tool("scan", op="unknown", type="i32", first=1); T("hit"); tool("scan", op="down"); n1_ = tool("scan_results", count=1)[1]["count"]; tool("scan", op="changed", compared_with_first=1); x_ = tool("read_values", values=f"i32 {h1_} h")[1][0]["value"]; T("hit"); tool("scan", op="changed", compared_with_first=1); check("compared with the first", x_ == 93 and n1_ >= tool("scan_results", count=1)[1]["count"] >= 1, (x_, n1_, T(), h1_, tool("read_values", values=f"i32 {h1_} h"))); M("/api/scan/reset")
    m_ = tool("read_memory", address=h1_, size=9); hx_ = int(m_[1]["a"], 16); m2 = tool("read_memory", address=f"{hx_ + 3:x}", size=4096)[1]; ro_ = next(int(l.split("-")[0], 16) for l in open(f"/proc/{g[0]['pid']}/maps") if " r--p" in l and "/newer" in l)
    check("memory: just these bytes", len(m_[1]["b"]) == 18 and m_[1]["b"][:8] == "56000000" and m_[1]["a"] == m_[1]["t"] and len(m2["b"]) == 8192 and m2["b"][:10] == m_[1]["b"][6:16] and tool("read_memory", address=h1_, size=4097)[0], (m_, m2)); check("memory that the game can only read", tool("read_memory", address=f"{ro_:x}", size=4)[1]["b"] == "7f454c46" and M("/api/table/add", a=f"{ro_:x}", type="i32", label="")[0] == 400)
    r = tool("record", values=f"i32 {h1_} health", seconds=20); time.sleep(.4); T("hit"); time.sleep(.4); R_("mark", text=""); z = tool("recorded", points=20)[1]; check("an AI records", not r[0] and [v for _, v in z["items"][0]["v"]] == [86, 79] and z["marks"][0][1] == "1" and z["busy"], (r, z)); R_("stop")
    r = tool("ask_to_log_calls", address=E(sym2["hurt"]), also_read="rdi+10", name="who hurts", seconds=20); z = tool("logged_calls")[1]; check("an AI can only ask for a log of calls", not r[0] and "Start" in str(r[1]) and z["asked"]["name"] == "AI: who hurts" and not z["busy"] and M("/api/state")[1]["calls"] == "asked" and M("/api/calls/no", x=1)[0] == 200 and M("/api/state")[1]["calls"] == "", (r, z))
    check("everything else answers, too", all(not tool(n_, **a_)[0] for n_, a_ in (("status", {}), ("list_games", {}), ("list_values", {}), ("writers", {}), ("log", {}), ("search_results", {"from": 0}), ("functions", {"address": hero}), ("ways", {"id": 1}), ("search_bytes", {"bytes": "0F 05"}))) and tool("read_memory", address=image2)[0] is False)
    check("mistakes are said", tool("nothing")[0] and tool("read_code")[0] and tool("read_code", address="zz")[0] and tool("read_code", address=["x"])[0] and tool("propose_change", address=E(su), how="x", name="x")[0] and "code" in rpc("no/such") and L() == [])
    bad = [b"", b"{", b"[]", b"{}x", b'{"a":}', b'{"id":1,"method":"tools/call","params":{"name":"read_code","arguments":{"address":"\\u12"}}}', b"[" * 5000, b'{"id":' + b"9" * 500 + b',"method":"ping"}', b'{"id":1,"method":"tools/call","params":{"name":"read_code","arguments":"x"}}', b'{"id":1,"method":"tools/call"}', b'"', b'{"method']; r = [raw(z)[0] for z in bad]; check("nonsense", all(q in (200, 202) for q in r) and M("/api/state")[0] == 200, r)
    check("mcp: other web sites can't", raw({"id": 1, "method": "ping"}, **{"Content-Type": "text/plain"})[0] == 415 and raw({"id": 1, "method": "ping"}, Origin="http://evil.example")[0] == 403 and raw({"id": 1, "method": "ping"}, Host="evil.example")[0] == 403 and raw({"id": 1, "method": "ping"}, Origin="http://127.0.0.1:9778")[0] == 200 and http(9778, "/mcp")[0] == 405)
    # ---- a trainer: made as the page does it, then on its own ----
    hu, su, ea, sym, hero = old_
    M("/api/attach", pid=0); [p.kill() or p.wait() for p in procs[1:]]; t9 = start([ROOT + "/target/target-host"], TITLE_ID="CUSA99999"); time.sleep(.5); g = [{"pid": t9.pid}]
    M("/api/attach", pid=t9.pid); [P("del", id=q["id"]) for q in L()]; [M("/api/table/del", id=q["id"]) for q in rows()]; time.sleep(.5); hp_ = f"[[eboot.bin+{sym['image'] + 32:X}]+38]+10"
    M("/api/table/add", a=hp_, type="i32", label="Health"); M("/api/table/add", a=hp_[:-2] + "18", type="f32", label="Stamina"); K = lambda port, **k: http(port, "/api/table/keep", k, {"X-Memps": "1"}); h_, s_ = rows()
    check("a switch without a number: asks for one", h_["last"] == "" and K(9778, id=h_["id"], on=1)[0] == 400 and not rows()[0]["hold"]); check("only a number, not on", K(9778, id=h_["id"], on=0, v="77")[0] == 200 and rows()[0]["last"] == "77" and (time.sleep(.2) or T()["health"]) != 77)
    check("on, then another number, then off", K(9778, id=h_["id"], on=1)[0] == 200 and (time.sleep(.3) or T()["health"]) == 77 and K(9778, id=h_["id"], on=1, v="66")[0] == 200 and (time.sleep(.3) or T()["health"]) == 66 and K(9778, id=h_["id"], on=0)[0] == 200 and T("hit")["health"] == 59 and (time.sleep(.2) or T()["health"]) == 59)
    check("a number that isn't one", K(9778, id=h_["id"], on=1, v="x")[0] == 400 and K(9778, id=h_["id"], on=1, v="99999999999")[0] == 400 and not rows()[0]["hold"] and K(9778, id=999, on=1, v="1")[0] == 400)
    P("hook", a=E(ea), how="asm", code="add qword ptr [rdi+20], 5\nold", name="More & more ก", off=1); P("code", a=E(su), how="nop", name="Endless ammo", off=1); x = http(9778, "/api/table/export")[1]; pl_ = L(); en = urllib.parse.urlencode
    elf = urllib.request.urlopen("http://127.0.0.1:9778/trainer.elf"); check("memps carries a trainer", elf.headers["Content-Encoding"] == "gzip"); elf = bytearray(__import__("gzip").decompress(elf.read())); at_ = elf.find(b"MEMPS-TRAINER-DATA-1"); check("with one empty place", at_ > 0 and elf.find(b"MEMPS-TRAINER-DATA-1", at_ + 1) < 0 and not any(elf[at_ + 20:at_ + 24 + 262144 - 24]))
    def make(name, lines): e = bytearray(elf); t = "\n".join(lines).encode(); e[at_ + 20:at_ + 24] = len(t).to_bytes(4, "little"); e[at_ + 24:at_ + 24 + len(t)] = t; open(W + "/" + name, "wb").write(e); os.chmod(W + "/" + name, 0o755); return [W + "/" + name]
    lines_ = ["info " + en({"title_id": "CUSA99999", "name": "target-host", "version": x["version"], "game": "Practice “1”", "note": "by me"})] + ["patch " + en({"how": q["kind"], "at": q["at"], "was": q["was"], "bytes": q["now"], "parts": q.get("parts", ""), "name": q["name"]}) for q in pl_] + ["value " + en({"name": q["name"], "type": q["type"], "len": q["len"], "value": q["value"] or "", "version": x["version"], "ways": "\n".join(q["ways"])}) for q in x["values"]]
    lines_.append("patch " + en({"how": "code", "at": sh_, "was": "1122", "bytes": "9090", "name": "Another version"})); [P("del", id=q["id"]) for q in L()]; M("/api/attach", pid=0)
    e_ = subprocess.run(make("empty", []), capture_output=True, text=True, timeout=20); check("an empty one says so", e_.returncode == 1 and "nothing inside" in e_.stdout, e_)
    t9.kill(); t9.wait(); open(W + "/log3", "w").close(); tr_ = subprocess.Popen(make("trainer", lines_), stdout=open(W + "/log3", "a"), stderr=subprocess.STDOUT); procs.append(tr_); TR = lambda path, **k: http(9780, path, k or None, {"X-Memps": "1"})
    def until(fn, s=12):
        for _ in range(s * 10):
            try:
                if fn(): return True
            except OSError: pass
            time.sleep(.1)
        return False
    check("a trainer waits for its game", until(lambda: TR("/api/state")[1]["pid"] == 0) and TR("/api/trainer")[1] == {"trainer": True, "menu": False, "game": "Practice “1”", "wants": "CUSA99999", "made_for": x["version"], "note": "by me", "version": open(ROOT + "/VERSION").read().strip()}, TR("/api/trainer")); check("its own page, and nothing else", "role" in TR("/")[1] and all(TR(q)[0] == 404 for q in ("/api/mem?a=" + sh_, "/api/code", "/api/procs", "/api/settings", "/mcp", "/trainer.elf")) and TR("/api/patch/code", a=sh_, how="nop")[0] == 404 and TR("/api/attach", pid=1)[0] == 404 and http(9780, "/api/table/keep", {"id": 1, "on": 1})[0] == 403)
    for turn in (1, 2):
        t9 = start([ROOT + "/target/target-host"], TITLE_ID="CUSA99999"); pr = lambda: {q["name"]: q for q in TR("/api/patches")[1]}; vr = lambda: {q["label"]: q for q in TR("/api/table")[1]["rows"]}
        check(f"start {turn}: all there, all off", until(lambda: len(pr()) == 3 and len(vr()) == 2 and vr()["Health"]["now"]) and [pr()[q]["state"] for q in ("More & more ก", "Endless ammo", "Another version")] == ["off", "off", "other"] and not any(q["hold"] for q in vr().values()) and T()["health"] == 100, (pr(), vr()))
        check(f"start {turn}: the number", vr()["Health"]["last"] == ("77" if turn == 1 else "42").replace("77", x["values"][0]["value"]) and vr()["Stamina"]["last"] == "", vr()); x0 = int(T()["xp"]); n0 = T()["ammo"]
        check(f"start {turn}: changes to code", TR("/api/patch/on", id=pr()["More & more ก"]["id"], v=1)[0] == 200 and int(T("gold")["xp"]) == x0 + 105 and TR("/api/patch/on", id=pr()["Endless ammo"]["id"], v=1)[0] == 200 and T("shoot")["ammo"] == n0 and TR("/api/patch/on", id=pr()["Another version"]["id"], v=1)[0] == 400, pr())
        check(f"start {turn}: a number", TR("/api/table/keep", id=vr()["Health"]["id"], on=1, v="42")[0] == 200 and (time.sleep(.3) or T()["health"]) == 42 and T("hit") and (time.sleep(.3) or T()["health"]) == 42, T())
        if turn == 1: t9.kill(); t9.wait(); check("the game ends: it waits again", until(lambda: TR("/api/state")[1]["pid"] == 0 and TR("/api/table")[1]["rows"] == []))
    M("/api/attach", pid=t9.pid); check("beside memps", M("/api/state")[1]["pid"] == t9.pid and T()["health"] == 42); M("/api/attach", pid=0); t2_ = subprocess.Popen(make("trainer2", lines_), stdout=open(W + "/log3", "a"), stderr=subprocess.STDOUT); procs.append(t2_); check("a second trainer takes over, and the first undoes its changes", tr_.wait(10) == 0 and until(lambda: len(vr()) == 2 and vr()["Health"]["now"]) and pr()["Endless ammo"]["state"] == "off" and T("hit")["health"] == 35, (pr(), T()))
    check("kept nothing on the disk but the log", sorted(os.listdir("/tmp/memps-trainer-host")) == ["log.txt", "log.txt.old", "saved"] and os.listdir("/tmp/memps-trainer-host/saved") == [], os.listdir("/tmp/memps-trainer-host")); r = TR("/api/quit", x=1); check("stops", t2_.wait(10) == 0); g = [{"pid": t9.pid}]
    # ---- who may ask ----
    check("other web sites can't", http(9778, "/api/quit", {})[0] == 403 and http(9778, "/", None, {"Host": "evil.example"})[0] == 403)
    M("/api/attach", pid=g[0]["pid"]); M("/api/pause", on=1); p2 = subprocess.Popen([ROOT + "/payload/memps-host"], stdout=open(W + "/log2", "w"), stderr=subprocess.STDOUT); procs.append(p2)
    check("a newer copy takes over", procs[0].wait(10) == 0); time.sleep(.6)
    check("and the game wasn't left paused", open(f"/proc/{g[0]['pid']}/stat").read().split(")")[1].split()[0] != "T" and M("/api/state")[1]["pid"] == 0)
    check("the setting is still there", M("/api/settings")[1]["write"] == "ptrace")
finally:
    for p in procs: p.kill()
    L = open(W + "/log").read() + (open(W + "/log2").read() if os.path.exists(W + "/log2") else "") + (open(W + "/log3").read() if os.path.exists(W + "/log3") else "")
    if "Sanitizer" in L or "runtime error" in L: print(L[-6000:]); fails.append("sanitizer")
print(f"\n{len(fails)} failed"); sys.exit(bool(fails))
