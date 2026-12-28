#!/usr/bin/env python3
"""The page in a real browser, by hand (needs playwright): the practice target from the first scan
to a held value. Leaves pictures in the folder given."""
import json, os, shutil, subprocess, sys, time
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
        w.click("#go"); w.wait_for_function("document.querySelector('#go').textContent=='Next scan' && !document.querySelector('#go').disabled"); w.wait_for_timeout(600); w.click("button:text-is('More')"); w.wait_for_timeout(500); assert "51 to 100" in w.inner_text("#res")
        w.fill("#ma", "2]"); w.press("#ma", "Enter"); w.wait_for_timeout(500); assert "not an address" in w.inner_text("#hex")
        t.kill(); t.wait(); t = game(); time.sleep(.5); w.click("#leave"); w.wait_for_selector(".proc"); w.click(".proc"); w.wait_for_selector("#t tbody tr"); w.wait_for_timeout(1300)
        assert w.input_value("#t .ed") == "100" and w.input_value("#t .lb") == "Health", w.inner_text("#tab"); w.click("#hs"); w.wait_for_timeout(1300); assert w.input_value("#t .ed") == "9999" and w.is_checked("#t input[type=checkbox]")
        w.fill("#v", "1250"); w.select_option("#op", "exact"); w.fill("#v", "1250"); w.click("#go"); w.wait_for_selector("#res button:has-text('Keep')"); w.click("#res button:has-text('Keep')"); w.wait_for_selector("#t select"); assert "This is “Health”" in w.inner_text("#t select"); w.screenshot(path=out + "/saved.png")
        w.fill("#ma", "eboot.bin+0") if w.is_visible("#ma") else None; way = w.inner_text("#t .pt >> nth=0"); assert way.startswith("[["), way
        w.click("#byhand"); w.fill("#ha", way.split("]+")[0].strip("[")); w.select_option("#ht", "i64"); w.screenshot(path=out + "/hand.png"); w.click("#hand .p"); w.wait_for_selector("#t a.g"); w.click("#t a.g"); w.wait_for_selector("#ms.g"); w.wait_for_timeout(1200); w.mouse.move(5, 5); w.screenshot(path=out + "/static.png")
        w.select_option("#t select", "0"); w.wait_for_timeout(2500); assert "Saved" in w.inner_text("#t tbody tr >> nth=1"); m.wait_for_timeout(1500); m.screenshot(path=out + "/phone.png"); assert m.evaluate("document.documentElement.scrollWidth") <= 390, "too wide for a phone"
        w.click("#mx"); w.click("#t tbody tr >> nth=0 >> text=Nearby"); w.wait_for_selector("#nl tr.me"); w.wait_for_timeout(500); g.click("text=New game"); w.wait_for_timeout(1500); w.click("#nm"); w.wait_for_timeout(500)
        for x in ("Take damage", "Take damage", "Level up"): g.click(f"text={x}"); w.wait_for_timeout(1000)
        w.wait_for_timeout(700); nl = w.inner_text("#nl"); assert "×2" in nl and "“Prac”" in nl and "→ " in nl, nl; w.select_option("#nf", "ch"); w.wait_for_timeout(500); assert 3 <= len(w.query_selector_all("#nl tbody tr")) <= 4, w.inner_text("#nl")
        row = w.locator("#nl tbody tr", has_text="↓ 50"); row.locator(".add").click(); w.wait_for_timeout(1300); assert not row.locator(".add").is_visible(); w.fill("#t tbody tr >> nth=-1 >> .lb", "Armor"); w.press("#t tbody tr >> nth=-1 >> .lb", "Tab"); w.select_option("#nf", "nz"); w.fill("#n1", "20"); w.fill("#n2", "50"); w.press("#n2", "Tab"); w.wait_for_timeout(1200); assert "Armor" in w.inner_text("#nl"); w.mouse.move(5, 5)
        # one row shown as something else, while all others stay as they are
        R = lambda o: w.locator(f'#nl tbody tr[data-o="{o}"]'); V = lambda o: R(o).locator("td").nth(1).inner_text(); assert V(36) == "327684" and V(32) == "48", w.inner_text("#nl")
        R(36).locator("select").select_option("i16"); w.wait_for_timeout(600); assert V(36) == "4" and "↑ 3" in R(36).inner_text() and V(32) == "48" and V(8) == "100", R(36).inner_text()
        R(16).locator("select").select_option("i64"); w.wait_for_timeout(600); assert V(16) == "5000000000" and R(20).count() == 0; R(24 - 8).locator("select").select_option(""); w.wait_for_timeout(600); assert V(16) == "705032704" and R(20).count() == 1
        R(28).locator("select").select_option("f64") ; R(40).locator("select").select_option("i32"); w.wait_for_timeout(600); assert not R(40).locator(".go").is_visible(); R(40).locator("select").select_option("ptr"); w.wait_for_timeout(600); assert R(40).locator(".go").is_visible(); R(28).locator("select").select_option("")
        w.select_option('#nf', ''); w.wait_for_timeout(500); R(24).locator("select").select_option("f64"); w.wait_for_timeout(900); assert V(24) == "12.25", V(24); w.click("#nx"); w.click("#t tbody tr >> nth=0 >> text=Nearby"); w.wait_for_timeout(900); assert V(24) == "12.25" and V(36) == "4", "types are remembered"; w.select_option("#nf", "nz"); w.wait_for_timeout(500)
        R(36).locator(".add").click(); w.wait_for_timeout(1300); assert "i16" in w.inner_text("#t tbody tr >> nth=-1"); g.click("text=Level up"); w.wait_for_timeout(900); w.mouse.move(5, 5)
        w.evaluate("window.scrollTo(0, 0)"); w.set_viewport_size({"width": 1180, "height": 1250}); w.wait_for_timeout(400); w.screenshot(path=out + "/near.png"); m.click("#t tbody tr >> nth=0 >> text=Nearby"); m.wait_for_selector("#nl tr.me"); m.wait_for_timeout(1200); assert m.evaluate("document.documentElement.scrollWidth") <= 390, "too wide for a phone"; m.screenshot(path=out + "/near-phone.png")
        w.click("#nl .go:visible"); w.wait_for_timeout(1200); w.screenshot(path=out + "/in.png"); assert "“Old ”" in w.inner_text("#nl"), w.inner_text("#near") + w.inner_text("#say"); w.select_option("#nf", ""); g.click("text=Shoot"); w.wait_for_timeout(900); w.screenshot(path=out + "/in.png"); assert "↓ 24" in w.inner_text("#nl"), w.inner_text("#nl"); w.locator("#nl tbody tr", has_text="↓ 24").locator(".add").click(); w.wait_for_timeout(1200); assert "]+10" in w.inner_text("#t"), w.inner_text("#t"); w.click("#nb"); w.wait_for_selector("#nl tr.me"); w.select_option("#ns", "2"); w.wait_for_timeout(600); assert "i16" in w.inner_text("#nl")
        w.click("#nx"); w.click("#reset"); w.wait_for_timeout(600); w.select_option("#type", "all"); w.select_option("#op", "exact"); w.fill("#v", "1250"); w.click("#go"); w.wait_for_selector("text=/found in/"); w.wait_for_timeout(900)
        assert not w.is_visible("#sl"); w.select_option("#op", "same"); w.click("#go"); w.wait_for_timeout(1500); row = w.locator("#res tbody tr", has_text="also"); assert row.count() >= 1, w.inner_text("#res"); row.first.locator("select").select_option("i16"); w.wait_for_timeout(1500); assert row.first.locator("select").input_value() == "i16"
        w.select_option("#op", "up"); assert w.is_visible("#sl"); w.check("#si"); w.select_option("#op", "exact"); assert not w.is_visible("#sl"); w.select_option("#op", "same"); w.evaluate("window.scrollTo(0, 0)"); w.mouse.move(5, 5); w.wait_for_timeout(300); w.screenshot(path=out + "/all.png"); row.first.locator("text=Keep").click(); w.wait_for_timeout(1300); assert "i16" in w.inner_text("#t tbody tr >> nth=-1"), w.inner_text("#t")
        w.click("#shb"); w.wait_for_selector("#shl input"); w.fill("#shg", "Practice, EU"); w.fill("#shn", "by me"); w.locator("#tab").screenshot(path=out + "/share.png")
        with w.expect_download() as d: w.click("#shd")
        f = d.value; assert f.suggested_filename == "CUSA99999_Practice_EU.memps.json", f.suggested_filename; f.save_as(out + "/x.memps.json"); j = json.load(open(out + "/x.memps.json")); assert j["format"] == "memps" and "Health" in [v["name"] for v in j["values"]], j
        w.on("dialog", lambda q: q.accept())
        while w.locator("#t tbody tr").count(): w.locator("#t tbody tr >> nth=0 >> button >> nth=-1").click(); w.wait_for_timeout(900)
        w.set_input_files("#shf", out + "/x.memps.json"); w.wait_for_selector("text=/imported/"); assert "Note: by me" in w.inner_text("#shm") and " 0 values" not in " " + w.inner_text("#shm") and "there already" not in w.inner_text("#shm"), w.inner_text("#shm"); w.wait_for_timeout(1200); assert "Health" in [x.input_value() for x in w.query_selector_all("#t .lb")]; w.locator("#tab").screenshot(path=out + "/share2.png")
        hw = next(v for v in j["values"] if v["name"] == "Health")["ways"][0]; fx = next(v for v in j["values"] if v["type"] == "i64")["ways"][0]; j["values"] = [{"name": "Mixed", "type": "i8", "value": None, "ways": [hw, hw.replace("]+10", "]+10"), fx]}]; json.dump(j, open(out + "/y.json", "w"))
        w.set_input_files("#shf", out + "/y.json"); w.wait_for_selector("button:text-is('Drop others')"); w.wait_for_timeout(1200); assert "2 of 3 ways" in w.inner_text("#t"); w.locator("#tab").screenshot(path=out + "/drop.png"); w.click("button:text-is('Drop others')"); w.wait_for_timeout(1500); assert not w.is_visible("button:text-is('Drop others')") and "2 of 2 ways" in w.inner_text("#t"), w.inner_text("#t")
        open(out + "/bad.json", "w").write("{}"); w.set_input_files("#shf", out + "/bad.json"); w.wait_for_selector("text=/isn.t a file from memps/"); w.click("#shx"); w.click("#sayx")
        w.click("#codeb"); w.wait_for_selector("#cl tr"); f = w.input_value("#ca"); w.click("#cd"); w.wait_for_function("f => document.querySelector('#ca').value !== f", arg=f); w.click("#cu"); w.wait_for_function("f => document.querySelector('#ca').value === f", arg=f)
        for _ in range(12):
            if w.locator("#cl .call a").count() > 2: break
            f = w.input_value("#ca"); w.click("#cd"); w.wait_for_function("f => document.querySelector('#ca').value !== f", arg=f)
        w.mouse.move(5, 5); w.locator("#code").screenshot(path=out + "/code.png"); f = w.input_value("#ca"); w.click("#cl .call a >> nth=0"); w.wait_for_function("f => document.querySelector('#ca').value !== f", arg=f); w.click("#cb"); w.wait_for_function("f => document.querySelector('#ca').value === f", arg=f); w.click("#cx")
        w.click("#setb"); w.wait_for_selector(".way"); assert w.is_checked(".way >> nth=0 >> input") and "now dmap" in w.inner_text("#ways"); w.click("text=Debugger (ptrace)"); w.wait_for_timeout(400); assert w.is_checked(".way >> nth=2 >> input"); w.reload(); w.wait_for_timeout(500); w.click("#setb"); w.wait_for_selector(".way"); assert w.is_checked(".way >> nth=2 >> input"); w.locator("#set").screenshot(path=out + "/set.png")
        m.reload(); m.click("#setb"); m.wait_for_selector(".way"); m.wait_for_timeout(300); m.locator("#set").screenshot(path=out + "/set-phone.png"); assert m.evaluate("document.documentElement.scrollWidth") <= 390; w.click("#setx"); w.wait_for_timeout(300)
        w.click("#leave"); w.wait_for_selector(".proc"); errs = [e for e in errs if "status of 40" not in e]; assert not errs, errs; print("ok"); b.close()
finally: t.kill(); h.kill()
