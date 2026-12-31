#!/usr/bin/env python3
"""Cheat files in a real browser, by hand (needs playwright and pycryptodome): opened, switched, and made into a
trainer, which is run. Leaves pictures in the folder given."""
import base64, json, os, re, shutil, struct, subprocess, sys, time, urllib.request
from Crypto.Cipher import AES
from playwright.sync_api import sync_playwright
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); out = sys.argv[1]; T = "/tmp/cheat-files"; shutil.rmtree(T, ignore_errors=True); os.makedirs(T)
[shutil.rmtree(d, ignore_errors=True) for d in ("/tmp/memps-host", "/tmp/memps-trainer-host")]; exe = R + "/target/target-host"
sym = {l.split()[-1]: int(l.split()[0], 16) for l in subprocess.run(["nm", exe], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}; hurt = sym["hurt"]
f = open(exe, "rb").read(); sec = [l.split() for l in subprocess.run(["objdump", "-h", exe], capture_output=True, text=True).stdout.splitlines() if " .text " in l][0]; code = lambda a, n: f[a - int(sec[3], 16) + int(sec[5], 16):][:n].hex().upper()
text = subprocess.run(["objdump", "-d", "-j", ".text", exe], capture_output=True, text=True).stdout; gap = [int(m, 16) for m in re.findall(r"^ +([0-9a-f]+):\tc3 .*\n(?: +[0-9a-f]+:\tcc .*\n){15}", text, re.M)][50] + 1
n = 0
for m in re.finditer(r"^ +([0-9a-f]+):\t((?:[0-9a-f]{2} )+)", text[text.index("<hurt>:"):], re.M):
    n += len(m[2].split())
    if n >= 5: break
jump = ("E9" + struct.pack("<i", gap - hurt - 5).hex() + "90" * (n - 5)).upper(); dash = lambda h: "-".join(re.findall("..", h))
json.dump({"name": "Practice", "id": "CUSA99999", "version": "01.00", "process": "eboot.bin", "credits": ["Someone"], "mods": [{"name": "No damage", "type": "checkbox", "description": "Nothing hurts you", "memory": [{"offset": "%X" % gap, "on": "9090C3", "off": "000000"}, {"offset": "%X" % hurt, "on": jump, "off": code(hurt, n)}]}, {"name": "From another version", "type": "checkbox", "memory": [{"offset": "%X" % hurt, "on": "C3", "off": "AB"}]}]}, open(T + "/CUSA99999_01.00.json", "w"))
shn = f'<?xml version="1.0" encoding="utf-16"?>\r\n<Trainer Game="Practice" Moder="A &amp; B" Cusa="CUSA99999" Version="1.0" Process="eboot.bin">\r\n<Genres Name="x" /><Items /><Cheat Text="No damage &amp; no fear" Description=""><Cheatline><Offset>{hurt:X}</Offset><Section>0</Section><ValueOn>C3</ValueOn><ValueOff>{dash(code(hurt, 1))}</ValueOff></Cheatline></Cheat></Trainer>'
open(T + "/CUSA99999_01.00.shn", "wb").write(shn.encode("utf-16")); pad = lambda b: b + bytes([16 - len(b) % 16]) * (16 - len(b) % 16)
mc = lambda t: base64.b64encode(AES.new(b"304c6528f659c766110239a51cl5dd9c", AES.MODE_CBC, b"u@}kzW2u[u(8DWar").encrypt(pad(t.encode())))
open(T + "/CUSA99999_01.00.mc4", "wb").write(mc(shn.replace("no fear", "from mc4"))); open(T + "/broken.json", "w").write('{"mods": [')
do = lambda x: json.loads(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9779/do/" + x, data=b"")).read()); P = [subprocess.Popen([R + "/payload/memps-host"], stdout=subprocess.DEVNULL)]; time.sleep(.6)
try:
    with sync_playwright() as p:
        b = p.chromium.launch(); w = b.new_page(viewport={"width": 1100, "height": 900}); errs = []
        w.on("pageerror", lambda e: errs.append(str(e))); w.on("console", lambda x: x.type == "error" and "status of 40" not in x.text and errs.append(x.text)); w.on("dialog", lambda d: d.accept())
        w.goto("http://127.0.0.1:9778"); w.wait_for_timeout(500); w.click("#cheb"); w.wait_for_selector("#che:visible") # no game yet
        w.set_input_files("#chf", [T + "/CUSA99999_01.00.json", T + "/broken.json"]); w.wait_for_selector("text=Make a trainer"); s = w.inner_text("#che"); assert "2 cheats" in s and "Nothing hurts you" in s and "complete JSON" in s, s
        with w.expect_download() as d: w.click("text=Make a trainer")
        assert d.value.suggested_filename == "CUSA99999_01.00_trainer.elf"; d.value.save_as(T + "/trainer"); os.chmod(T + "/trainer", 0o755)
        P.append(subprocess.Popen([exe], env={**os.environ, "TITLE_ID": "CUSA99999"})); time.sleep(.5); w.click("#again"); w.click(".proc"); w.wait_for_selector("text=No cheats for this game yet.")
        w.set_input_files("#chf", [T + "/CUSA99999_01.00" + e for e in (".json", ".shn", ".mc4")]); w.wait_for_selector("text=No damage & from mc4"); w.wait_for_timeout(300); s = w.inner_text("#che"); assert "No damage & no fear" in s and "Something else is at one of its places" in s and s.count("added, all off") == 3, s
        w.click(".che input >> nth=0"); w.wait_for_timeout(500); assert do("hit")["health"] == 100; s = w.inner_text("#chl"); assert s.count("“No damage” is on") == 3, s; w.locator("#che").screenshot(path=out + "/cheats.png")
        w.click(".che input >> nth=0"); w.wait_for_timeout(500); assert do("hit")["health"] == 93; assert w.is_disabled(".che input >> nth=1"); w.click(".che input >> nth=3"); w.wait_for_timeout(500); assert do("hit")["health"] == 93
        m = b.new_page(viewport={"width": 390, "height": 800}); m.goto("http://127.0.0.1:9778"); m.wait_for_selector("#cheb"); m.click("#cheb"); m.wait_for_selector(".che"); assert m.evaluate("document.documentElement.scrollWidth") <= 390; m.goto("http://127.0.0.1:9778/trainer"); m.wait_for_selector("li"); assert m.locator("li").count() == 4, m.inner_text("body"); m.close()
        w.click("text=Remove >> nth=0"); w.wait_for_timeout(500); assert w.locator(".che").count() == 2
        with w.expect_download() as d: w.click("#chl >> text=Make a trainer >> nth=1")
        assert d.value.path() and "from mc4" in open(d.value.path(), "rb").read().decode("latin1").replace("+", " "); w.click(".che input >> nth=1"); w.wait_for_timeout(400); w.click("#leave"); w.wait_for_timeout(600); assert do("hit")["health"] == 86
        P.append(subprocess.Popen([T + "/trainer"], stdout=subprocess.DEVNULL)); time.sleep(2.5); t = b.new_page(viewport={"width": 390, "height": 700}, device_scale_factor=2); t.goto("http://127.0.0.1:9780"); t.wait_for_selector("li"); s = t.inner_text("body"); assert "No damage" in s and "Practice" in s and "Someone" in s and "Something else" in s, s
        t.click(".sw >> nth=0"); t.wait_for_timeout(700); assert do("hit")["health"] == 86; t.screenshot(path=out + "/cheat-trainer.png"); t.click(".sw >> nth=0"); t.wait_for_timeout(700); assert do("hit")["health"] == 79; assert not errs, errs; print("ok"); b.close()
finally: [q.kill() for q in P]
