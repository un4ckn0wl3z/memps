# memps

[ภาษาไทย](README.th.md)

Look for values in a running game's memory on your own jailbroken PS5, change them, and hold them. It works like the scanner in Cheat Engine. Everything runs on the console; you use it from a browser on your phone or PC.

<img src="docs/images/page.png" alt="memps in a browser: a value found, kept and held, with the memory around it" width="100%">

> **New (0.6).** Tested against a Linux build of the payload, where every scan is worked out a second time by another program. On a PS5 with firmware 14.42, scanning and reading work, and so do changing and holding values (three ways, see below), Nearby, and saved pointers that last over a restart of the game. That was tried with one PS5 game so far. Save your game first.

Use it for games you play alone and offline. It does nothing to hide from online games, and won't.

## Start

1. Jailbreak the console and load kstuff.
2. Send `memps.elf` from the [latest release](https://github.com/un4ckn0wl3z/memps/releases/latest) to the ELF loader: `nc -w 5 <PS5 IP> 9021 < memps.elf`
3. Start a game, open `http://<PS5 IP>:9778` and pick it.

## Practise first

`memps-target.elf` is a "game" made of five numbers. Send it the same way and open `http://<PS5 IP>:9779`.

1. In memps, pick `memps-target.elf`. Search for a whole number of 4 bytes, `100`: the health.
2. Press **Take damage** on the target's page. Search for the new number with **Next scan**. Repeat until one is left.
3. Press **Keep**, type `9999`, and tick **Hold**. Damage no longer sticks.
4. Press **Save**. Then press **New game** on the target's page, or send the target again: memps finds the health by itself.
5. Press **Nearby** on the health, then **Mark now**. Press **Take damage**, **Level up** and **Shoot** on the target's page: the armor, the level and, behind a pointer, the ammo show themselves. **Add** them.
6. Now the stamina, without knowing its value: type **Decimal, float**, look for **Unknown value**. Press **Run**, scan for **Has gone down**, wait, scan for **Has gone up**, and so on.

## What it does

| | |
|---|---|
| Types | whole numbers of 1, 2, 4, 8 bytes, float, double, all of them at once, text, bytes with `??` |
| First scan | a value, between, more, less, unknown |
| Next scan | the same, and changed, not changed, up, down, up by, down by, against the last scan or the first; one step of undo |
| Kept addresses | name, change, hold (written 20 times a second) |
| Save | for the next time you play, by title; see below |
| Static and pointers | green `eboot.bin+1A2B30`, `[[eboot.bin+1A2B30]+18]+4C`, in the game's own `.prx` files too |
| Nearby | the object around a value as a table of offsets, live; see below |
| Memory view | 256 bytes around an address, live |
| Pause | the game, by hand or during a scan |

A decimal counts as found when it would be shown as you typed it: `12.3` finds 12.25 to 12.35, `12` finds 11.5 to 12.5.

**All number types** looks for whole numbers of 2, 4 and 8 bytes, float and double in one go. Single bytes are left out, since they fit nearly everywhere. A place that fits as more than one type is shown once, with a menu for the type to keep it as.

**Compared with the first scan** is for values that go up and down: take damage, heal fully, then scan for **Has not changed** against the first.

Results are kept in files in `/data/memps`, not in memory. An unknown value scan writes about as much as the game's data takes, often some GB, about a quarter more for all types, and stops before the disk gets full. While you scan on, the last results (for Undo) and the first ones stay, so it can be three times that. **New search** deletes all of it.

## Save for next time

An address is good until the game ends. **Save** looks for the way the game itself takes to the value: from a place that never moves, over a few pointers (five at most, or up to seven in **Settings**). That stays good.

1. Find the value, **Keep** it, name it, set what you want, press **Save**.
2. Next time, open the game in memps. The saved values are there. Press **Hold all saved** to set them as they were.
3. A value that isn't loaded yet, in the menu for example, shows up as soon as it is.

The first time, memps can find several ways and can't know which of them the game really uses. All are saved (up to 400,000), and next time the best 256 vote. If the wrong place wins, find the value once more, **Keep** it, and choose **Save… → This is "…" from last time**. The wrong ways are thrown out. It is the rescan of Cheat Engine: after two or three rounds only good ones are left.

Nothing is written by itself: held values begin when you press the button. After an update of the game the ways may no longer fit; memps shows which version a value was saved with. The files are in `/data/memps/saved`, one for each title.

<img src="docs/images/saved.png" alt="A game opened again: the saved health was found and is held" width="100%">

<img src="docs/images/phone.png" alt="memps on a phone" width="300">

## Nearby: find the rest without searching

A game keeps what belongs together in one object. If the health is at offset `1A`, the armor may well be at `1C`. **Nearby** shows what lies before and after a value, as Cheat Engine's *Dissect data/structures* does.

<img src="docs/images/near.png" alt="Nearby: offsets around the health, with the armor and the level marked as changed" width="100%">

1. **Keep** a value, **Save** it, and press **Nearby**.
2. Set how far to look **Before** and **After** (hex, up to 800 each) and the **Step**. Take 2 bytes when the values lie as close as `1A` and `1C`. **Show as** sets the type for all rows, the menu in a row for that row alone; memps remembers it until the page is closed.
3. Press **Mark now**, then do one thing in the game: fire a shot, take damage, gain a level. What changed is coloured, with the value at the mark, up or down, and how many times.
4. **Only → Changed, but not all the time** leaves out timers and positions.
5. **Add** puts a row in your list, over the same pointers with the new offset, and saves it.

`→` marks a pointer. **Go in** shows the object behind it, such as the weapon that the ammo belongs to; **Back** returns. The table follows the object when a new level moves it.

## If you know Cheat Engine

- **Green** is a static address, module + offset, in `eboot.bin` or in a library the game loaded. **Save** keeps it as it is.
- Any other address is on the heap. **Save** runs a pointer scan, and the path is shown below the address.
- **Add by hand** takes both, and the quotes that Cheat Engine puts around names: `"eboot.bin"+1A2B30`, `[[eboot.bin+1A2B30]+18]+4C`. Offsets are in hex, up to seven pointers. What you add this way is saved at once.
- The memory view takes them, too.
- *Dissect data/structures* is **Nearby**.

## Three ways to write

Since firmware 8.40 the system's debug call reads but no longer writes. **Settings** has all the ways memps knows, to compare them. The Log says whether one works and how long the first write took.

| | How | Good | Bad |
|---|---|---|---|
| **DMAP** ([write_dmap.c](payload/write_dmap.c)), automatic from 8.40 on | finds the place in physical memory through the game's page tables, as ps5debug-NG does | the game keeps running | touching protected code this way turns a console on firmware 14 off. memps writes only to pages the game itself may write to, and only after both ways of reading show the same content |
| **ptrace** ([write_ptrace.c](payload/write_ptrace.c)) | attaches as a debugger, writes, detaches, as etaHEN does | the kernel checks every address | the game stops for a moment each time; one PS5 game behaved oddly afterwards |
| **mdbg** (in [sys_ps5.c](payload/sys_ps5.c)), automatic before 8.40 | the system's debug call | the simplest | refused from firmware 8.40 on |

## Limits

- **Data only.** memps touches areas that can be read and written and hold no code. Firmware 14 keeps the code of PS5 games where nothing can read it.
- Not every value can be saved. Some games move their data in ways that no chain of pointers follows.
- Reading goes through the system's own debug call, which answers with an error for protected pages. Writing has three ways, see below.
- Anyone on your home network can open the page while memps runs. **Log → Stop memps** ends it, lets go of held values and lets a paused game run on.
- A wrong value can crash the game or spoil a save.

## Build

```bash
export PS5_PAYLOAD_SDK=/path/to/sdk   # dfcd88c or later, for firmware 14.42
make -C payload && make -C target
python3 tests/e2e.py                  # on Linux, needs numpy
```

`payload/scan.c` is the scanner, `ptr.c` looks for pointers, `mod.c` knows the modules, `table.c` keeps and saves, `mem.c` says what may be touched, `sys_ps5.c` is all that talks to the console.

## Thanks

- [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk) by John Törnblom
- [ps5debug-NG](https://github.com/Pharaoh2k/ps5debug-NG): its notes on what firmware 14 protects. For breakpoints, a disassembler and more, use that one.
