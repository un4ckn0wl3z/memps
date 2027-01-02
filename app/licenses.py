#!/usr/bin/env python3
"""The licences of everything that is built into the Windows app, from cargo's own copies."""
import json, os, re, subprocess, sys
meta = json.loads(subprocess.run(["cargo", "metadata", "--format-version", "1", "--locked", "--filter-platform", "x86_64-pc-windows-msvc"], check=True, stdout=subprocess.PIPE, cwd=os.path.dirname(os.path.abspath(__file__))).stdout)
texts, out = {}, []
for p in sorted(meta["packages"], key=lambda p: p["name"]):
    if p["source"] is None: continue
    d = os.path.dirname(p["manifest_path"])
    out.append(f"{p['name']} {p['version']}  {p['license'] or '-'}  {p['repository'] or ''}")
    for f in sorted(os.listdir(d)):
        if re.match(r"(licen[sc]e|copying|notice|unlicense)", f, re.I) and os.path.isfile(f"{d}/{f}"):
            texts.setdefault(open(f"{d}/{f}", encoding="utf-8", errors="replace").read().strip(), []).append(p["name"])
sys.stdout.reconfigure(encoding="utf-8")
print("PS Cheat Menu Generator contains these Rust packages:\n\n" + "\n".join(out))
for t, names in texts.items(): print("\n" + "=" * 78 + "\n" + ", ".join(dict.fromkeys(names)) + "\n" + "=" * 78 + "\n" + t)
