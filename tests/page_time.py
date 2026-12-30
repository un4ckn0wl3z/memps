#!/usr/bin/env python3
"""Over time, and Who calls it, in a real browser, by hand (needs playwright). Leaves pictures in the folder given."""
import json, os, shutil, subprocess, sys, time, urllib.request
from playwright.sync_api import sync_playwright
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); out = sys.argv[1]
shutil.rmtree("/tmp/memps-host", ignore_errors=True); t = subprocess.Popen([R + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999"}); h = subprocess.Popen([R + "/payload/memps-host"], stdout=subprocess.DEVNULL); time.sleep(.6)
sym = {l.split()[-1]: int(l.split()[0], 16) for l in subprocess.run(["nm", R + "/target/target-host"], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}
do = lambda x: urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9779/do/" + x, data=b"")).read()
def ai(name, /, **a): return json.loads(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:9778/mcp", data=json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": name, "arguments": a}}).encode(), headers={"Content-Type": "application/json"})).read())["result"]
try:
    with sync_playwright() as p:
        b = p.chromium.launch(); w = b.new_page(viewport={"width": 1180, "height": 900}); m = b.new_page(viewport={"width": 390, "height": 800}, device_scale_factor=2); errs = []
        for q in (w, m): q.on("pageerror", lambda e: errs.append(str(e))); q.on("console", lambda x: x.type == "error" and "status of 40" not in x.text and errs.append(x.text)); q.on("dialog", lambda d: d.accept())
        w.goto("http://127.0.0.1:9778"); w.click(".proc"); w.wait_for_selector("#byhand:visible"); hp = f"[[eboot.bin+{sym['image'] + 32:X}]+38]+"
        for a, ty, n in (("10", "i32", "Health"), ("18", "f32", "Stamina"), ("14", "i32", "Gold")):
            w.click("#byhand") if not w.is_visible("#hand") else None; w.fill("#ha", hp + a); w.select_option("#ht", ty); w.click("#hand .p"); w.wait_for_timeout(900); w.fill("#t .lb >> nth=-1", n); w.press("#t .lb >> nth=-1", "Tab"); w.wait_for_timeout(300)
        w.click("#ovb"); w.wait_for_selector("#ovl input"); w.select_option("#ovs", "20"); w.click("#ovg"); w.wait_for_selector("#ovm:visible")
        for i in range(4): do("hit"); w.wait_for_timeout(700)
        w.click("#ovm"); do("run"); w.wait_for_timeout(1500); do("run"); do("gold"); w.wait_for_timeout(800); m.goto(w.url); m.wait_for_selector("#ov:visible svg path"); m.wait_for_timeout(300); w.click("#ovg"); w.wait_for_selector("text=/^Recorded/"); w.wait_for_timeout(1200)
        w.hover("#ovc svg >> nth=1"); s = w.inner_text("#ovc"); assert "at " in s and "Stamina" in s, s; w.locator("#ov").screenshot(path=out + "/time.png"); w.mouse.move(5, 5); s = w.inner_text("#ovc"); assert "72   72 to 100" in s and "1275   1250 to 1275" in s, s
        w.click("#ovc summary"); w.wait_for_timeout(1300); assert w.locator("#ovc details[open]").count() == 1 and "→ 1275" in w.inner_text("#ovc")
        m.wait_for_timeout(1200); assert m.evaluate("document.documentElement.scrollWidth") <= 390; m.locator("#ov").screenshot(path=out + "/time-phone.png")
        w.uncheck("#ovl input >> nth=2"); w.click("#ovg"); w.wait_for_timeout(1500); assert w.locator("#ovc svg[role=img]").count() == 2; w.click("#ovg"); w.wait_for_timeout(500); w.click("#ovx")
        # who calls hurt
        w.click("#codeb"); w.wait_for_selector("#cl tr"); w.fill("#ca", f"eboot.bin+{sym['hurt']:X}"); w.press("#ca", "Enter"); w.wait_for_timeout(500); w.click("#cl b >> nth=0"); w.click("text=Who calls it, with what…"); assert w.input_value("#calw") == f"eboot.bin+{sym['hurt']:X}"
        w.select_option("#cals", "10"); w.click("#calg"); w.wait_for_function("document.querySelector('#calg').textContent === 'Stop'"); do("hit"); do("hit"); w.wait_for_selector("#calt tbody tr"); w.wait_for_timeout(1100); assert "eboot.bin+" in w.inner_text("#calt") and "2 calls" in w.inner_text("#calm"), w.inner_text("#cal")
        w.click("#calt summary"); w.locator("#cal").screenshot(path=out + "/calls.png"); w.click("#calg"); w.wait_for_function("document.querySelector('#calg').textContent === 'Start'"); w.click("#calt a >> nth=0"); w.wait_for_timeout(500); w.click("#calx"); w.click("#cx")
        w.wait_for_timeout(1200); r = ai("ask_to_log_calls", address=f"eboot.bin+{sym['earn']:X}", also_read="rdi+14", only_when="rdi != 0", name="who gives gold", seconds=20); assert not r["isError"], r; w.wait_for_selector("#cala:visible"); w.wait_for_timeout(600); m.wait_for_timeout(1200)
        assert "who gives gold" in w.inner_text("#cala") and w.input_value("#calr") == "rdi+14" and w.input_value("#cals") == "20"; w.locator("#cal").screenshot(path=out + "/asked.png"); m.locator("#cal").screenshot(path=out + "/asked-phone.png"); assert m.evaluate("document.documentElement.scrollWidth") <= 390
        w.click("#calg"); w.wait_for_function("document.querySelector('#calg').textContent === 'Stop'"); do("gold"); w.wait_for_timeout(1500); c = json.loads(ai("logged_calls", rows=5)["content"][0]["text"]); k = 1 + c["fields"].index("rdi+14"); assert c["calls"] == 1 and c["asked"] is None and int(c["rows"][0][1][k - 1][-8:], 16) == 1275, c
        w.fill("#calw", "eboot.bin+1"); w.click("#calg"); w.wait_for_timeout(900); w.click("#calg"); w.wait_for_selector("#say:visible"); assert not errs, errs; print("ok"); b.close()
finally: t.kill(); h.kill()
