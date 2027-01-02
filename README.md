# memps

[ภาษาไทย](README.th.md)

Look for values in a running game's memory on your own jailbroken PS5, change them, and hold them. It works like the scanner in Cheat Engine. Everything runs on the console; you use it from a browser on your phone or PC.

<img src="docs/images/page.png" alt="memps in a browser: a value found, kept and held, with the memory around it" width="100%">

> Tested against a Linux build of the payload, where every scan is worked out a second time by another program. On a PS5 with firmware 14.42 these work, tried with one PS5 game so far: scanning, changing and holding values, saved pointers that last over a restart, changes to code, hooks, and an AI as a helper. So do the menu over the game and a trainer with it. Save your game first.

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
| Over time | records values while you play and shows when each changed; see below |
| Who calls it | who calls a function, with what, without stopping the game; see below |
| Share | saved values as a JSON file, for others to import; see below |
| Cheat files | opens .json, .shn and .mc4 files made for other tools, or makes a trainer of them; see below |
| Trainer | a page with only switches, or a payload of its own; see below |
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

Nothing is written by itself: held values begin when you press the button. When a held value moves, as while a level loads, memps waits until more than half of its ways agree before it writes again. After an update of the game the ways may no longer fit; memps shows which version a value was saved with. The files are in `/data/memps/saved`, one for each title.

<img src="docs/images/saved.png" alt="A game opened again: the saved health was found and is held" width="100%">

<img src="docs/images/phone.png" alt="memps on a phone" width="300">

## How a pointer is found, step by step

**Why at all?** Each time a game starts, it asks the system for memory and gets it somewhere else. Your ammo was at `1034caa28c`, and next time it is at `103556eacc`. But the game finds it, too. It begins at a place that never moves, a variable inside `eboot.bin`, reads a pointer there, adds a fixed distance, reads the next pointer, and so on:

```
[[[eboot.bin+D6BAAA8]+620]+328]+C

eboot.bin + D6BAAA8   static: the same place in the game's file each time
   └─ holds a pointer to an object ──> + 620
                                         └─ pointer ──> + 328
                                                          └─ pointer ──> + C   the ammo
```

The addresses change, the distances don't. They come from the game's code, from something like `player->weapon->ammo.in_magazine`.

### 1. Find the real value

Scan until a few addresses are left. Usually one is the real value and the others are copies, for the display for example. A pointer to a copy is of no use, so find out first:

1. **Keep** one and change it by a small amount, 24 to 25.
2. Use the thing once in the game.
3. The game goes on from 25, or the other addresses follow: it is the real one. It jumps back, or the game goes on from 24: a copy. Put the old value back and try the next.

### 2. Save

Name it, pause the game, press **Save**. memps now works backwards from the value:

1. It reads all the game's data and looks for 8-byte numbers that point to the value or up to `800` bytes (hex) before it. An object begins before the things in it, so the difference is the offset.
2. Is the pointer inside `eboot.bin` or one of the game's own `.prx` files? Then a way is complete. If not, its own address is the next target, and step 1 begins anew.
3. That goes on for up to 5 pointers. For the last one only the modules are read.
4. If nothing at all was found, it tries once more with `4000` bytes.

5. If the game's code can be read (**code: readable**), it is read once from end to end, and the ways that the code itself takes come first. Below, under *Code*.

Step by step the progress is shown, and the **Log** has the numbers. Up to 400,000 ways are kept, the closest distances first if there are more.

### 3. Close the game, open it, throw out the wrong ones

Among so many numbers a lot point to the right place by chance. You can't see today which ones, all of them fit. A new start shows it:

1. **Close** the game for real, not just the home screen or rest mode. Open it, go to where the value exists, and choose the game in memps again.
2. The best 256 ways vote on where the value is now. Wait until the row has settled; while a level loads it can be yellow.
3. **The number is right:** nothing to do. **It is wrong:** find the value once more, **Keep** the real one (step 1), and at its **Save…** choose **This is "…" from last time**. Not *As a new one*, that would begin all over.
4. memps follows every way it kept and throws out those that lead elsewhere. Values added with **Nearby** come along.

Do this until the number is right by itself after two starts in a row.

### 4. Drop what is right only sometimes

Some ways lead there only while a menu is open or an enemy is near. The row then turns from green to yellow and back, though the address stays the same. While **the number is right**, press **Drop others**: only the ways that fit at this moment are kept. Do it in several situations, after loading a save, in another level, after changing weapons and back. Don't aim for a single way. A handful that always agree is best, since they check each other.

### What it looked like in a real PS5 game

| | Ways |
|---|---|
| **Save**, 5 pointers, distance 800 | 126,201 |
| First start after it: 5 of 256 agreed, the number was nonsense. Found again, *from last time* | 26 left |
| Second start | 18 of 26 agree, the number is right without a scan |

The ways that were left all ended in `+328]+C`. When many end alike, that part is most likely the game's real structure, and what differs is how it gets there. **Nearby** then showed the reserve ammo 4 bytes further, at `+328]+10`.

### What the colours say

| | |
|---|---|
| green, `18 of 26 ways agree` | more than half lead to the same place. Look whether the number is right all the same: wrong ways can agree, too |
| yellow, `5 of 256 ways agree` | they lead all over the place. Still loading, or not narrowed down yet |
| not there yet | no way leads to usable data; go on in the game |

### When it doesn't work

- **No way found, or none is left each time:** in **Settings**, take 7 pointers, or a distance of `1000`. It takes longer and finds more by chance, so narrow it down once more.
- **It is right on some days only:** the value may be in a list whose order changes, such as inventory slots. Save it while the item is in its usual place.
- **It follows the weapon you hold, or it doesn't:** both happen. Take the same weapon in your hands each time while you narrow it down. Stop holding the value before you change weapons.
- **After an update of the game** the static part moves nearly always. If the game's code can be read, memps finds it anew by itself, see *Code*. If not, save it anew.
- Some games scramble their pointers or keep numbers in their place. No pointer scan finds those.

## Share with others

**Share** next to the kept addresses writes saved values to a file, and reads the file of someone else. It is made for people who have the same game and use memps; no pointer search is needed on their side.

- **Export:** tick the values, add the game's name and a note if you like. The file has names, types, values, and the ways to them, only those that agree. Nothing about you or your console is in it. Narrow a value down first, or you pass on wrong ways.
- **Import:** open the game, press **Share → Import a file**. The values appear in the list. **Nothing is written to the game** until you change or hold one, so check the numbers first. memps says when the file is for another title or another version of the game.

It is plain JSON, so you can read it, change it, and keep it on GitHub:

```json
{
  "format": "memps",
  "format_version": 1,
  "game": "My game",
  "title_id": "PPSA01234",
  "game_version": "01.05",
  "note": "SMG only",
  "made_with": "memps 0.8.0",
  "values": [
    { "name": "SMG", "type": "i32", "value": "27", "group": 1, "shift": 0,
      "ways": ["[[[eboot.bin+D6BAAA8]+620]+328]+C"] },
    { "name": "SMG reserve", "type": "i32", "value": "174", "group": 1, "shift": 4,
      "ways": ["[[[eboot.bin+D6BAAA8]+620]+328]+10"] }
  ],
  "signatures": [
    { "at": "eboot.bin+D6BAAA8", "add": 0, "disp": 3, "end": 7,
      "bytes": "488b05????????488b8820060000488b9128030000" }
  ]
}
```

`type` is `i8`, `i16`, `i32`, `i64`, `f32`, `f64`, `text` or `bytes` (these two need `len`). `value` is what **Hold all saved** sets, and may be `null`. Up to 256 `ways` per value. `group` and `shift` tell which values lie beside each other and how many bytes apart; they can be left out. So can `signatures`: the code around each use of a static place, by which someone with another version of the game finds it there.

## Nearby: find the rest without searching

A game keeps what belongs together in one object. If the health is at offset `1A`, the armor may well be at `1C`. **Nearby** shows what lies before and after a value, as Cheat Engine's *Dissect data/structures* does.

<img src="docs/images/near.png" alt="Nearby: offsets around the health, with the armor and the level marked as changed" width="100%">

1. **Keep** a value, **Save** it, and press **Nearby**.
2. Set how far to look **Before** and **After** (hex, up to 800 each) and the **Step**. Take 2 bytes when the values lie as close as `1A` and `1C`. **Show as** sets the type for all rows, the menu in a row for that row alone; memps remembers it until the page is closed.
3. Press **Mark now**, then do one thing in the game: fire a shot, take damage, gain a level. What changed is coloured, with the value at the mark, up or down, and how many times.
4. **Only → Changed, but not all the time** leaves out timers and positions.
5. **Add** puts a row in your list, over the same pointers with the new offset, and saves it.

`→` marks a pointer. **Go in** shows the object behind it, such as the weapon that the ammo belongs to; **Back** returns. The table follows the object when a new level moves it.

## Over time: which one was it?

Several values look right, and the game has only a bar? **Over time**, above your kept addresses, records up to 16 of them at once while you play.

<img src="docs/images/time.png" alt="Over time: health, stamina and gold as lines over the same six seconds, with a mark" width="100%">

1. Keep the candidates, press **Over time**, tick them, press **Start**.
2. Play. Press **Mark this moment** when something happens, such as being hit.
3. Look which line moved then. Point at a line to see all values at that moment.

It only reads, ten times a second, for up to 10 minutes.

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

## Code

Next to the game's name stands **code: readable** or **code: locked**. The kernel decides it each time a game starts: on firmware 14 the hypervisor guards the code of PS5 games, but kstuff-ng can keep fake-signed ones off that path. memps finds out with the system's debug call, which says no where the hypervisor does, and never goes on after a no.

| | readable | locked |
|---|---|---|
| **Who writes** finds the instructions that write to a value | yes | their addresses |
| **Code** shows instructions, and searches for bytes, or for uses of an offset or of an address | yes | no |
| **Ways**: which pointer ways the code uses, and finding them again after an update | yes | no |
| Changing instructions | yes | no |
| Leading a function of an object elsewhere | yes | to another function of the game |

**Who writes.** The red button next to a kept value. **After it, close the game and start it anew**; memps shows a red note until you do. Do in the game what changes it, within 30 seconds. memps becomes the game's debugger for that time and makes the page around the value read-only, so every write to it stops the game for a moment. It can stutter badly, and it can crash: save first. While one write is let through, all other threads of the game are held (since beta.10; before that a real game ended at once). On a real PS5 game there is one more thing: a stop by a debugger pauses its reading from the disk, and letting go doesn't start it again, as others have found on 13.20. The game may run on but load nothing more until you start it anew; on 14.42 a real game became odd after **Who writes**, and was fine after a new start with the change found switched on. So try **Code → Search the code** with the value's offset first, which only reads, and don't use **Who writes** while something loads.

**Finding what counts a value down, without Who writes.** The last number of a value's way is its offset, such as `+C`. Shoot a few times with **Nearby** open: does another number go down with it, say `+10`? Then search for *instructions that count an offset down*, offset `C`, *and also uses* `10`, with *does the same to it* ticked. Few places in a game do both. It finds `dec` and `sub`, and also reading, taking away and writing back in separate instructions; counting with `lock` is left out, since that is how programs count who uses an object. Changing such a place counts for everyone in the game who uses it, enemies as well.

**Who uses an address.** In **Code**, search for *instructions that use an address*, or press **Used in code** in the memory view, or click an instruction and choose **Who comes here** or **Who else uses it**. You get every instruction that names a static address, and every jump and call to a place in the code. Calls over a table of functions don't show.

**Ways.** Next to a saved value. A pointer way is a chain of steps, such as "use `eboot.bin+D6BAAA8`, then `+620`, then `+328`, then `+C`", and if the game goes that way itself, its code has the same steps. memps reads all code once and counts them: `4 of 4` is most likely a real one, while a way that fits by chance rarely has them all. Small offsets such as `8` or `10` say less, since all code is full of them, and fewer steps prove nothing, as compilers hide some. **Save** sorts by this already. **Keep only those the code uses** drops the rest; press it while the number is right. For values saved with an older memps, press **Check with the code** once.

**After an update of the game.** With each static place memps keeps the code around up to three uses of it, with `??` for what moves: a signature. When the game's version is another one, memps looks for them on opening the game and puts the new places in. It says so above the list. Look whether the numbers are right before you hold them. If too much of the code has changed, nothing is replaced. **Share** takes the signatures along, so a file for one version can work in another.

These three only read.

**Changing code.** Click an instruction in **Code**: let it do nothing, let a jump be taken always or never, return at once, or give other bytes. With **Who writes** the first one is a button: the instruction that takes the ammo away does nothing, and shots are free.

**Hooks: code of your own.** Click an instruction in **Code**:

- **Can go up, not down** for one that writes a value, such as `mov [rdi+C], eax`. What is written there can go up but not down, so shots are free and reloading still works, which **Do nothing** can't offer.
- **Own code…** opens an editor for assembly, as Cheat Engine's Auto Assemble. **Start with…** has the usual ones written out for that very instruction: always the same number, only up, twice what comes on top, only for one of many. **Show** says what would be written and changes nothing.

```
cmp r12d, [r13+r15*4+C]
jle x                    ; not more than before
add r12d, r12d           ; what comes on top, twice
sub r12d, [r13+r15*4+C]
x: old
```

| You write | It means |
| --- | --- |
| `63`, `#99`, `(float)1.5` | a number in hex, in decimal, and as a float |
| `old` | the instruction that was there. Without it, it doesn't run any more |
| `back` | where the game goes on, as in `jl back`. The end leads there by itself |
| `x:` and `jmp x` | a place to jump to |
| `call eboot.bin+1A2B30`, `inc dword ptr [eboot.bin+C0BE420]` | places of the game, in the same module |
| `db 90` | the bytes of one instruction |

If the game still needs its flags afterwards, memps keeps them, and leaves the 128 bytes below `rsp` alone. Registers that you change stay changed, so `push` and `pop` them if need be. To work with the game's own stack, untick **Keep the flags**. **As a hook** has room for up to 48 instructions, as far as there are gaps close by. **In its place** needs no hook, but the code can't be longer than the old instruction: enough to lead a jump elsewhere. **Hex…** takes machine code, up to 64 bytes.

As on the PC, a jump of 5 bytes leads to a code cave and back. There is no `VirtualAllocEx` here: a game would have to be made to ask for memory as a debugger does it, which leaves it odd. So the code goes into gaps between functions, up to 15 bytes of `int3` each, strung together with jumps, or into the zeros after the last function. memps shows all of it before anything is written, and writes the code first and the jump last. Switched off, only the jump is taken back: the code stays in its gaps until the game is closed, since a thread of the game may just be in it. If the instruction is shorter than 5 bytes, the next ones move along; if the game jumps to one of those, memps says so and does nothing. Wrong code crashes the game, so save first.

**Functions of an object.** Objects of a C++ class with virtual functions begin with a pointer to a table of functions. Give the address of one, and lead an entry elsewhere: to nothing, to a piece of code that returns 0 or 1, or to another function. It counts for all objects of the class. No code is changed for it.

In the list a change can be named, and **Edit** puts other bytes in its place, no longer than what was there.

All changes are listed with what was there before. They are saved, but never switched on by themselves, only made where the old bytes are found, and undone when you choose another game or stop memps. **Share** takes them along; switch on only what comes from someone you trust, since a change can do anything within the game.

To practise, take `memps-target.elf`: find the ammo, **Who writes**, press **Shoot**, **Make it do nothing**. The hero's health is 16 (10 in hex) bytes into an object whose table of functions is behind a pointer at `+40`; the first function hurts him.

### What changes it: from a value to a hook

<img src="docs/images/what-changes-it.png" alt="The list for a stamina value: the first function is told by how much, was told -2.75 to 3.5, and the fitting hook is chosen" width="100%">

**What changes it** next to a saved value finds the game's own functions that change it. No reading of code, no AI, and the game isn't stopped.

1. Press it. memps reads all code once, then follows the value's ways over pointers through it: which functions get this very object, and which of them lead to the value. The most likely come first.
2. Open the game's pause menu and press **Listen** at one of the first. Go on in the game and let the value go down. memps shows what the function was told, and chooses the hook that fits.
3. **Put on the list**, then switch it on under **Changes to the code**. The hook only counts for this one object, so enemies still lose theirs.

| Leave it out | For functions that are told |
|---|---|
| when it takes something off (below 0) | by how much it changes, such as -2.75 |
| when it is told to take something off | a price or a number of shots |
| when it is told a lower value | the new value |
| always | nothing, or where the others don't fit |

On the code of one real PS5 game, on a PC, 281,423 functions came down to 20 for stamina and 28 for a second bar, each time with the right one first, and to 6 for ammo, with the right one third. It doesn't see calls over tables of functions. How it works, step by step and with a small game to practise on: [kb](kb/README.md) (in Thai).

### Who calls it, with what

Click the first instruction of a function in **Code** and choose **Who calls it, with what…**. While you play, memps writes down each call: from where, and with which registers. Unlike **Who writes** this doesn't stop the game, so it needn't be started anew. But you have to know the function already.

1. Save your game, and **open the game's own pause menu**. Then press **Start**, and go on playing. A function that runs at the very moment when the jump is put there can crash the game.
2. Each caller gets a line, with how often it came and what it brought last.
3. If too much comes through, use **Only when**: `ecx = 7C407083`, `edx != 0`, or a place in memory, `[rsi+60]+8 = 5`.
4. **Read along** adds up to four places that the registers lead to, such as `rsi+20, [rsi+60]+8`. What can't be an address is skipped. A wrong one can still crash the game.

The jump is taken back when the time is over or you press **Stop**. The notes go to the end of the last page of the game's own variables, which belongs to nobody; memps works out from the code where that begins. Not every game has room there, and memps says so then.

## Cheat files from other tools

**Cheats** at the top opens the files that etaHEN, GoldHEN and similar tools use: `.json`, `.shn` and `.mc4`.

<img src="docs/images/cheats.png" alt="Cheats from three files with switches; those that can't be used now say why" width="100%">

1. Open the game, then press **Cheats**. **Find online** looks for the game in public collections on GitHub, and **Open files…** takes files you have. Files that lie on the console in the folders of etaHEN, OnionHEN or GoldHEN, or in `/data/memps/cheats`, and begin with the game's title ID, are offered there as well.
2. Save your game, open its pause menu, and switch on what you want. Everything is off again when you choose another game or stop memps, and the files are still listed next time.

### Find cheats online

<img src="docs/images/find-online.png" alt="Search for a game with two files found, and the list of collections with Update and Remove" width="100%">

**Find online** knows the title ID of the open game; you can also write a name. Files for exactly your version come first and are marked. **Open** loads the file, with everything off.

Under **Where to look** is the list of collections. **Update** asks for the list of files again, **Remove** takes a collection out, and **Add** takes any public GitHub repository with cheat files, as `owner/name`, `owner/name@branch` or its address. The start is [HEN-Cheats-Collection](https://github.com/TeeKay87/HEN-Cheats-Collection), [etaHEN's PS5_Cheats](https://github.com/etaHEN/PS5_Cheats) and [GoldHEN's repository](https://github.com/GoldHEN/GoldHEN_Cheat_Repository); **Back to the usual ones** brings these back. memps has no part in what they hold.

Your browser asks GitHub, so the phone or PC needs internet and the console doesn't.

### Master code

Some cheats only work while another one in the same file, the *master code*, is on. memps recognises this by the arrow `↳` in front of the name, by words such as *Need MC* or *Requires Master Code*, and by the bytes. The line then says **Switches on “Master Code” with it**, and one click does both. Switching the master code off takes the others off first.

When a file has several master codes and memps can't tell which one is meant, it says so, and you switch it on yourself.

### Make a trainer of a file

**Make a trainer** turns a file into a `trainer.elf`, a payload with only these switches. That works without a game, too: open a file before you choose one.

Before a cheat is switched on, memps compares every place with what the file says was there. If one doesn't fit, nothing is written and the line says why. So:

- Another version of the game: cheats whose code didn't change still work, the others can't be switched on.
- **Something else is at one of its places**, though the version is the same: another cheat is on there, or the game isn't the version that it says. Some copies have an update worked in and still say 01.00, in the console's own information as well. Then open the file for a later version; what fits can be switched on.
- A file that only sets a number doesn't let itself be checked. It needs the right game and version.
- Some cheats need memory made executable by a debugger, or count from an area of memory that only their tool knows. memps says so and leaves them off.
- When a cheat is switched off, what was really there comes back, not what the file claims.

A cheat with more than about 12 KB of code doesn't fit. `.ShnExt` files and the `.xml` patches for GoldHEN aren't read.

## Places: save where you stand, and go back (experiment)

**Places** at the top, or the page **Places** of the [menu over the game](#a-menu-over-the-game-experiment): **Save this place**, and later press it to be there again. **Go back** brings you to where you were before the last jump. In the menu Square deletes a place, pressed twice. Places are kept for next time, in a trainer as well.

memps has to learn once for each game where it keeps the player. Two ways:

- **From a value you found.** Scan for one of the three numbers (float, unknown value; walk: has changed; stand still: has not changed), keep and save it, then choose it under **Places**. memps writes the three numbers back. Some games put you back at once, since their physics know better.
- **With the game's own function.** An AI over MCP can look for it and propose it (`propose_places`). It is a little code that the game's own thread runs, so memps has to be [in the game](#a-menu-over-the-game-experiment). Nothing is used before you press **Use it**.

Both go into a trainer, and into the file from **Export** under **Share**, with the places you saved. Whoever imports such a file has to press **Use it** as well: it holds code that runs in the game.

Save the game first. You can end up in the air or in a wall. What was made for one version of a game isn't used in another.

## Trainers

<img src="docs/images/trainer.png" alt="The trainer page on a phone: a switch for each thing, and a number beside each value" width="300">

When everything is found, playing needs only switches.

**On memps' own page:** press **Trainer** at the top, or open `http://<PS5 IP>:9778/trainer` on your phone. It shows what is saved for the game: a switch for each change to the code, and a switch with a number for each value. The number can be changed at any time.

**As a payload of its own:** under **Share**, tick what belongs in it, write the game and a note, and press **Make a trainer**. The browser puts it together out of memps itself; nothing is sent anywhere. Send the file as you sent memps, before the game or after it, and open port **9780**.

- **Make a trainer with a menu** makes one that is used in the game alone: it puts a [menu over the game](#a-menu-over-the-game-experiment) by itself, and has no page, so nobody else in your network can open it. The console's notices tell how it goes: start the game, loading, ready (usually within half a minute), or why there is no menu. Then L1 and the touchpad open it. The last tab, **Trainer**, stops it. Numbers can't be typed there, so give each value its number in memps first. It only works in the version of the game that it was made in. Try the menu in your game first.
- It doesn't need memps, and can run beside it.
- It waits for that game, by title ID, and starts with everything off. The same when the game is started anew; only the numbers you have typed stay, until the trainer is stopped.
- For another version of the game, values are looked for by their signatures. A change to the code is only offered where the old bytes are found.
- One trainer runs at a time; a new one takes the place of the old one, which undoes its changes first.
- Narrow the ways down before you make one, see above, or it may not find a value the next time.

A trainer is a program with all rights on the console, like any payload. Take one only from someone you trust. The JSON file from **Export** does the same in memps and can be read before it is used.

## PS Cheat Menu Generator, the app for Windows (beta)

<img src="docs/images/app.png" alt="The app: games on the left, the cheats of Bloodborne on the right, and a button that makes the menu" width="100%">

Turns a cheat file into one `.elf` with a menu over the game, without memps and without the page on the console. `PS-Cheat-Menu-Generator-windows-x64.exe` is in each release from 0.15 on; it needs no installation.

1. Look for a game by its name or its title ID. The app knows the same collections as [Find cheats online](#find-cheats-online); others can be added under **Settings**. **Open a cheat file…** takes a `.json`, `.shn` or `.mc4` of your own.
2. Choose the file for the version of your game (if nothing of it fits, one for a later version), and tick the cheats you want. A master code goes along by itself.
3. Choose **Menu over the game** or **Web page**. **Create** saves the file, **Send to PS5** sends it straight to the ELF loader. Then start the game: L1 and the touchpad open the menu, or open port 9780 of the PS5 in a browser. Everything is off at first.

It is for PS4 and PS5 games, and the same [limits](#a-menu-over-the-game-experiment) hold as for the menu of memps. The other kind is a **Web page**: no menu, but switches in a browser on port 9780, as in a [trainer](#trainers) of memps. That also works in games where no menu can be drawn.

No cheats are in the app: it fetches them from their authors' collections. What runs on the console is `trainer-blank.elf` of memps, a trainer with an empty place for the cheats. The app has one in it and takes the newer one when memps has a full release, so a new way to draw the menu reaches it without a new app. The file is compared with `SHA256SUMS` first. `trainer-blank.elf` alone does nothing.

New, and tested with its window on Windows and with the practice target on Linux; a menu that the app made hasn't been tried on a console yet. Windows may warn of an unknown publisher, as the app isn't signed.

## A menu over the game (experiment)

<img src="docs/images/menu.png" alt="The menu: pages for changes, values and cheats, and a switch in each row" width="420">

As trainers on a PC have it: **L1 and the touchpad** open a menu drawn over the game, with a switch for each change, value and cheat that memps has for it. It needs no HEN, no plugin and no file, and doesn't attach as a debugger. A trainer can have it, too.

1. Save, and stay in the game, not in the console's own menu.
2. Choose the game in memps, press **In the game** at the top, then **Put it in**.
3. **Show the picture** gets what the game shows from its screen. It only reads. If it is whole and sharp, memps has the right place. If it is scrambled, go no further.
4. **Use the menu**. Now L1 and the touchpad open it. Up and down choose, Cross switches, L1 and R1 turn the page, Circle closes. The game gets no buttons meanwhile, but it goes on, so open the game's pause menu first if something can hurt you.
5. **Take it out** puts everything back. So does choosing another game or stopping memps.

On the Trainer page it is one button, **Menu in the game**, and a look at the picture once for each game.

**Which games?** Nothing in it is made for one game: memps looks for everything anew each time. It needs a PS5 game that shows its pictures by `sceAgcDcbSetFlip`, in screens of four bytes a point that aren't compressed, from 1280 × 720 to 3840 × 2160. Where that isn't so, memps says it and draws nothing. In a game with HDR the colours of the menu are wrong for now. Tried in one PS5 game so far.

**PS4 games**, as played on a PS5, show their pictures in other ways, and memps watches for a moment which one it is:

- Games that wait for the graphics chip themselves and then call `sceVideoOutSubmitFlip`, such as Hotline Miami. There the processor puts the menu into the finished picture, in plain rows of points or in tiles. Plain rows work on a PS5 with 14.42.
- Most big games: `sceGnmSubmitAndFlipCommandBuffers`, and all is left to the graphics chip. There memps sends its own commands along, between the game's last drawing and the one that shows the screen. The tiles of a PS4 and of a PS4 Pro are known. Both work on a PS5 with 14.42: the plain PS4's in Bloodborne, the Pro's in Call of Duty: Black Ops.

Where the screens are, memps reads in the game's data or in the commands that it sends to the graphics chip. Some games, such as Bulletstorm, don't say there which screen is which. Then memps looks for some seconds which of them stays as it is while it is shown, so something has to move in the game. That works in Bulletstorm on a PS5 with 14.42.

Screens from 1280 × 720 to 3840 × 2160 with eight bits a colour. Where that isn't so, the Log says what it found, and nothing is drawn.

<details><summary>How it works</summary>

- The game asks for the controller all the time through a pointer in its data. That pointer is led to about 150 bytes behind the game's last function ([gate.S](payload/gate.S)), which go on to the real one.
- Through them the game's own thread does errands for memps: call this function with these arguments. So the game itself asks for memory.
- memps puts a module into it ([inside](payload/inside/inside.c)) as a loader would, with the system's functions looked up in the game's own libraries, and tells the kernel that this memory may be run. For that the game is stopped for some 20 ms by a signal.
- From then on the module sees the controller before the game does, and comes by when a picture is finished but not shown yet.
- The menu itself runs in memps, not in the game: Dear ImGui, drawn by the processor ([menu.cpp](payload/menu.cpp)), and put into the order of the screen's tiles. A game has hardly any memory left that the graphics chip can read, so only the small pieces with something in them go there, 256 to 1024 bytes each, and only when they are new. All that is plain is a command to fill.
- The module only adds these copy and fill commands to the game's own commands for the graphics chip, before the one that shows the picture. So the menu is in each picture from the start and doesn't flicker, and no shader is needed.

The idea of a game doing errands without a debugger comes from nexHEN's entry stub; the code is memps' own. [Lesson 6](kb/06-inside.md) of the course builds the first part from nothing, and [lesson 7](kb/07-drawing.md) the drawing, from a small ImGui to the commands for the graphics chip (in Thai).

</details>

## An AI as a helper (MCP)

memps speaks the Model Context Protocol at `http://<console>:9778/mcp`, so an AI program on your PC can read the running game's code and data, search them, see what you have found, and work out which instruction is behind a value.

With **record** it can watch up to 16 values while you play, so that it needn't ask after each step; press **Mark this moment** on the page to help it. It can also ask to write down who calls a function; that begins only when you press **Start** on the page.

It can't change the game. A value it can't set at all, and a change to code that it proposes is put under **Changes to the code**, named "AI: …" and switched off. Read what it says, save your game, and switch it on yourself. AIs guess wrong, too.

- **Claude Code:** `claude mcp add --transport http memps http://192.168.1.50:9778/mcp`
- **The Claude app on a PC** (needs Node.js), in `claude_desktop_config.json`:

```json
{
  "mcpServers": {
    "memps": { "command": "npx", "args": ["-y", "mcp-remote", "http://192.168.1.50:9778/mcp", "--allow-http", "--transport", "http-only"] }
  }
}
```

Put your console's address in. memps has to run and a game has to be chosen on its page. The code and data that the AI reads go to the company behind it, as with anything you give it.

## Known issues

**Who writes can leave the game odd.** It works as a debugger, and that pauses the game's reading from the disk. When memps lets go, the reading doesn't start again. The game runs on, but may load nothing more, and behaves oddly after a while. Seen on 14.42 with a real PS5 game; others have found the same on 13.20. There is no cure for it in memps yet, so:

1. Save your game first, and don't use it while something loads.
2. Press **Who writes**, do once or twice what changes the value, press **Stop**.
3. **Close the game and start it anew.** What was found, such as `eboot.bin+252E38A`, is still right then.
4. From now on only tick the change in **Changes to the code**. That doesn't stop the game, and you don't need **Who writes** again.

The practice target reads nothing from the disk, so it doesn't show this. The same goes for **Debugger (ptrace)** in **Settings** as the way to write; DMAP doesn't have the problem.

- **Who writes** can still end a game. Up to 0.9.0-beta.9 it ended a real one at once; use 0.9.0 or later. While it looks, the game can be very slow, and it stops by itself after 30 seconds.
- After a game had crashed, memps didn't answer any more once. The cause isn't known. Send the payload again; the log from before is in `/data/memps/log.txt.old`.
- A change to code counts for everyone who uses that code, enemies as well, and it isn't found again after an update of the game. memps doesn't switch it on then, since the old bytes aren't there.
- Switching a change to code on or off isn't free of risk while the game runs through that very place all the time. memps writes eight bytes at once, but the kernel does the copying, and on Linux it was seen to be read half done about once in 20,000 times, which ended the program. Not seen on a PS5 so far. Save first, and don't switch it on and off without need.
- **Cheats** is new in 0.10: about 7,700 public files were read correctly on a PC, and switching a cheat on from a file works in one real game on a PS5 with 14.42. Other games and firmwares are untested.
- **The menu over the game** is new in 0.12. It has been used in one PS5 game on 14.42, in memps and as a trainer: no flicker, no picture left out, and the same pictures a second as before. That game had 1 MB left for it, and it took 0.9. Other games aren't tried yet; the Log says how much one has. A wrong command can hang the graphics chip, and the game or the console with it. Save first.
- **The menu over PS4 games** is new in 0.14. It works in four games on a PS5 with 14.42, one of each kind: Hotline Miami, Call of Duty: Black Ops, Bloodborne and Bulletstorm. In the first three no picture was left out, and cheats from files were switched from the menu. A trainer with a menu has been tried in Bloodborne and Hotline Miami, too. In the big games a wrong command can hang the graphics chip, and the game or the console with it, so look at the picture first and go no further if it is scrambled. Save first.
- **Places** is new in 0.13. With the game's own function it works in one PS5 game on 14.42, over long ways too, in a trainer, and after starting the game anew. Writing the numbers back isn't tried on a console yet. Save first.
- **What changes it** is new in 0.11 and not tried on a console yet. Save first.
- **Who calls it** and reading memory that the game itself can only read are new in 0.10 and not tried on a console yet. Save first.
- Tried on a PS5 with 14.42: hooks on the practice target and in one real game, and MCP. A trainer with a menu was used in that game, too. A trainer with a page was tried with the practice target only.
- Tried on a console so far: firmware 14.42 with the practice target, one PS5 game and three PS4 games. Other firmwares are untested.

## Limits

- Scans and held values touch data only: areas that can be read and written and hold no code.
- Not every value can be saved. Some games move their data in ways that no chain of pointers follows.
- Reading goes through the system's own debug call, which answers with an error for protected pages. Writing has three ways, see below.
- Anyone on your home network can open the page while memps runs. **Log → Stop memps** ends it, lets go of held values and lets a paused game run on.
- A wrong value can crash the game or spoil a save.

## Learn how it's done

[`kb`](kb/README.md) is a course in Thai on finding things in a game's code: reading a file, following data, calling single functions with a made-up player in an emulator, testing a hook before it goes into a game. It has a small practice game and all scripts, and needs only Python.

## Build

```bash
git clone --recursive https://github.com/un4ckn0wl3z/memps   # --recursive: Zydis, Dear ImGui
export PS5_PAYLOAD_SDK=/path/to/sdk   # dfcd88c or later, for firmware 14.42
make -C payload && make -C target
python3 tests/e2e.py                  # on Linux, needs numpy
```

`payload/scan.c` is the scanner, `ptr.c` looks for pointers, `mod.c` knows the modules, `table.c` keeps and saves, `mem.c` says what may be touched, `sys_ps5.c` is all that talks to the console.

## Thanks

- [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk) by John Törnblom
- [Zydis](https://github.com/zyantific/zydis) by Florian Bernd and Joel Höner (MIT), which turns code into instructions
- [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut (MIT), the menu over the game
- [Sarabun](https://github.com/cadsondemak/Sarabun) by Cadson Demak (SIL OFL 1.1), its letters, Latin and Thai
- [ps5debug-NG](https://github.com/Pharaoh2k/ps5debug-NG): its notes on what firmware 14 protects. For breakpoints and more, use that one.
