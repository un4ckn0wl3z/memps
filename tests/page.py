#!/usr/bin/env python3
"""The page in a real browser, by hand (needs playwright): the practice target from the first scan
to a held value. Leaves pictures in the folder given."""
import os, shutil, subprocess, sys, time
from playwright.sync_api import sync_playwright
R = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); out = sys.argv[1]
game = lambda: subprocess.Popen([R + "/target/target-host"], env={**os.environ, "TITLE_ID": "CUSA99999"})
shutil.rmtree("/tmp/memps-host", ignore_errors=True); t = game(); h = subprocess.Popen([R + "/payload/memps-host"], stdout=subprocess.DEVNULL); time.sleep(.6)
try:
    with sync_playwright() as p:
        b = p.chromium.launch(); g = b.new_page(viewport={"width": 460, "height": 480}); g.goto("http://127.0.0.1:9779")
        w = b.new_page(viewport={"width": 1180, "height": 760}); errs = []; w.on("pageerror", lambda e: errs.append(str(e))); w.on("console", lambda m: m.type == "error" and errs.append(m.text))
        w.goto("http://127.0.0.1:9778"); w.wait_for_selector(".proc"); w.screenshot(path=out + "/pick.png"); w.click(".proc")
        w.wait_for_selector("#scan:visible"); w.fill("#v", "100"); w.click("#go"); w.wait_for_selector("text=/found in/")
        g.click("text=Take damage"); g.wait_for_selector("text=93"); w.fill("#v", "93"); w.click("#go"); w.wait_for_function("document.querySelector('#go').textContent=='Next scan' && document.querySelectorAll('#res tbody tr').length==1")
        w.click("#res button:has-text('Keep')"); w.fill("#t .lb", "Health"); w.press("#t .lb", "Tab"); w.wait_for_timeout(300)
        w.fill("#t .ed", "9999"); w.press("#t .ed", "Enter"); w.wait_for_timeout(300); w.check("#t input[type=checkbox]"); w.wait_for_timeout(300)
        g.click("text=Take damage"); g.wait_for_timeout(900); assert "9999" in g.inner_text("#v"), g.inner_text("#v")
        w.click("#t button:has-text('Save')"); w.wait_for_selector("text=/^Saved, with/"); w.wait_for_timeout(1200)
        w.click("#res a.m"); w.wait_for_selector("#hex .h"); w.wait_for_timeout(1300); w.mouse.move(5, 5); w.screenshot(path=out + "/page.png")
        g.screenshot(path=out + "/target.png")
        m = b.new_page(viewport={"width": 390, "height": 800}, device_scale_factor=2); m.goto("http://127.0.0.1:9778"); m.wait_for_selector("#t tbody tr"); m.screenshot(path=out + "/phone.png")
        assert m.evaluate("document.documentElement.scrollWidth") <= 390, "too wide for a phone"
        w.select_option("#op", "between"); assert w.is_visible("#v2"); w.click("#undo"); w.wait_for_timeout(500); w.click("#reset"); w.wait_for_timeout(500); w.select_option("#op", "unknown"); assert not w.is_visible("#v")
        w.click("#go"); w.wait_for_function("document.querySelector('#go').textContent=='Next scan' && !document.querySelector('#go').disabled"); w.wait_for_timeout(600); w.click("text=More >> nth=-1"); w.wait_for_timeout(500); assert "51 to 100" in w.inner_text("#res")
        w.fill("#ma", "2]"); w.press("#ma", "Enter"); w.wait_for_timeout(500); assert "not an address" in w.inner_text("#hex")
        t.kill(); t.wait(); t = game(); time.sleep(.5); w.click("#leave"); w.wait_for_selector(".proc"); w.click(".proc"); w.wait_for_selector("#t tbody tr"); w.wait_for_timeout(1300)
        assert w.input_value("#t .ed") == "100" and w.input_value("#t .lb") == "Health", w.inner_text("#tab"); w.click("#hs"); w.wait_for_timeout(1300); assert w.input_value("#t .ed") == "9999" and w.is_checked("#t input[type=checkbox]")
        w.fill("#v", "1250"); w.select_option("#op", "exact"); w.fill("#v", "1250"); w.click("#go"); w.wait_for_selector("#res button:has-text('Keep')"); w.click("#res button:has-text('Keep')"); w.wait_for_selector("#t select"); assert "This is “Health”" in w.inner_text("#t select"); w.screenshot(path=out + "/saved.png")
        w.fill("#ma", "eboot.bin+0") if w.is_visible("#ma") else None; way = w.inner_text("#t .pt >> nth=0"); assert way.startswith("[["), way
        w.click("#byhand"); w.fill("#ha", way.split("]+")[0].strip("[")); w.select_option("#ht", "i64"); w.screenshot(path=out + "/hand.png"); w.click("#hand .p"); w.wait_for_selector("#t a.g"); w.click("#t a.g"); w.wait_for_selector("#ms.g"); w.wait_for_timeout(1200); w.mouse.move(5, 5); w.screenshot(path=out + "/static.png")
        w.select_option("#t select", "0"); w.wait_for_timeout(2500); assert "Saved" in w.inner_text("#t tbody tr >> nth=1"); m.wait_for_timeout(1500); m.screenshot(path=out + "/phone.png"); assert m.evaluate("document.documentElement.scrollWidth") <= 390, "too wide for a phone"
        w.click("#leave"); w.wait_for_selector(".proc"); errs = [e for e in errs if "status of 400" not in e]; assert not errs, errs; print("ok"); b.close()
finally: t.kill(); h.kill()
