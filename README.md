# memps

[ภาษาไทย](README.th.md)

Look for values in a running game's memory on your own jailbroken PS5, change them, and hold them. It works like the scanner in Cheat Engine. Everything runs on the console; you use it from a browser on your phone or PC.

<img src="docs/images/page.png" alt="memps in a browser: a value found, kept and held, with the memory around it" width="100%">

> **New (0.1).** Tested against a Linux build of the payload, where every scan is worked out a second time by another program. **It has not run on a console yet.** Save your game first.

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
4. Now the stamina, without knowing its value: type **Decimal, float**, look for **Unknown value**. Press **Run**, scan for **Has gone down**, wait, scan for **Has gone up**, and so on.

## What it does

| | |
|---|---|
| Types | whole numbers of 1, 2, 4, 8 bytes, float, double, text, bytes with `??` |
| First scan | a value, between, more, less, unknown |
| Next scan | the same, and changed, not changed, up, down, up by, down by; one step of undo |
| Kept addresses | name, change, hold (written 20 times a second) |
| Memory view | 256 bytes around an address, live |
| Pause | the game, by hand or during a scan |

A decimal counts as found when it would be shown as you typed it: `12.3` finds 12.25 to 12.35, `12` finds 11.5 to 12.5.

Results are kept in files in `/data/memps`, not in memory. An unknown value scan writes about as much as the game's data takes, often some GB, and stops before the disk gets full. **New search** deletes them.

<img src="docs/images/phone.png" alt="memps on a phone" width="300">

## Limits

- **Data only.** memps touches areas that can be read and written and hold no code. Firmware 14 keeps the code of PS5 games where nothing can read it.
- Addresses change each time a game starts, and often with each level. Pointer scans and saved tables are the next step.
- Reading goes through the system's own debug call, which answers with an error for protected pages. Reading physical memory instead would be faster, but touching protected code that way turns a console on firmware 14 off.
- Anyone on your home network can open the page while memps runs. **Log → Stop memps** ends it, lets go of held values and lets a paused game run on.
- A wrong value can crash the game or spoil a save.

## Build

```bash
export PS5_PAYLOAD_SDK=/path/to/sdk   # dfcd88c or later, for firmware 14.42
make -C payload && make -C target
python3 tests/e2e.py                  # on Linux, needs numpy
```

`payload/scan.c` is the scanner, `mem.c` says what may be touched, `sys_ps5.c` is all that talks to the console.

## Thanks

- [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk) by John Törnblom
- [ps5debug-NG](https://github.com/Pharaoh2k/ps5debug-NG): its notes on what firmware 14 protects. For breakpoints, a disassembler and more, use that one.
