/* An AI as a helper: the Model Context Protocol, over HTTP at /mcp. The AI's program asks which tools there
 * are and calls them; each is one of the calls that the page makes, too, so nothing is done twice here.
 *
 * What it may do is on purpose less than what the page can: it reads, searches, and adds to lists. It can't
 * change a value, and a change to code that it proposes is put on the list switched OFF. Whether the game
 * is touched is up to the person in front of it.
 *
 * One request, one answer in JSON; no streams and no sessions, which the protocol leaves open. */
#include "mcp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ---------- as much JSON as is needed ---------- */

static const char *space(const char *s) { while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++; return s; }

/* Behind the value at s, or NULL when it isn't one. */
static const char *skip(const char *s, int deep) {
    s = space(s);
    if (deep > 32) return NULL;
    if (*s == '"') {
        for (s++; *s != '"'; s++) { if ((unsigned char)*s < 0x20) return NULL; if (*s == '\\' && !*++s) return NULL; }
        return s + 1;
    }
    if (*s == '{' || *s == '[') {
        char end = *s == '{' ? '}' : ']';
        s = space(s + 1);
        if (*s == end) return s + 1;
        for (;;) {
            if (end == '}') { s = space(s); if (*s != '"' || !(s = skip(s, deep + 1))) return NULL; s = space(s); if (*s++ != ':') return NULL; }
            if (!(s = skip(s, deep + 1))) return NULL;
            s = space(s);
            if (*s == end) return s + 1;
            if (*s++ != ',') return NULL;
        }
    }
    size_t n = strspn(s, "+-0123456789.eEtrufalsn");
    return n ? s + n : NULL;
}

/* A string without its quotes. -1 when it isn't one or is too long. */
static int text(const char *s, char *out, size_t cap) {
    size_t o = 0;
    if (*s++ != '"') return -1;
    for (; *s && *s != '"'; s++) {
        unsigned c = (unsigned char)*s;
        if (o + 5 > cap) return -1;
        if (c != '\\') { out[o++] = (char)c; continue; }
        switch (*++s) {
            case 'n': out[o++] = '\n'; break;
            case 't': out[o++] = '\t'; break;
            case 'r': case 'b': case 'f': out[o++] = ' '; break;
            case 'u': {
                unsigned v = 0;
                for (int i = 0; i < 4; i++) { int h = *++s; h = h >= '0' && h <= '9' ? h - '0' : (h | 32) >= 'a' && (h | 32) <= 'f' ? (h | 32) - 'a' + 10 : -1; if (h < 0) return -1; v = v << 4 | (unsigned)h; }
                if (!v) return -1;
                if (v < 0x80) out[o++] = (char)v;
                else if (v < 0x800) { out[o++] = (char)(0xc0 | v >> 6); out[o++] = (char)(0x80 | (v & 63)); }
                else if (v >= 0xd800 && v < 0xe000) out[o++] = '?'; /* one half of an emoji, say */
                else { out[o++] = (char)(0xe0 | v >> 12); out[o++] = (char)(0x80 | (v >> 6 & 63)); out[o++] = (char)(0x80 | (v & 63)); }
            } break;
            case 0: return -1;
            default: out[o++] = *s;
        }
    }
    out[o] = 0;
    return (int)o;
}

/* The value of a member of the object at s, which skip() has approved of. */
static const char *member(const char *s, const char *name) {
    char k[64];
    if (!s) return NULL;
    s = space(s);
    if (*s++ != '{') return NULL;
    for (s = space(s); *s == '"'; s = space(s + 1)) {
        int n = text(s, k, sizeof k);
        s = space(skip(s, 0)) + 1;
        if (n >= 0 && !strcmp(k, name)) return space(s);
        s = space(skip(s, 0));
        if (*s != ',') break;
    }
    return NULL;
}

/* ---------- the tools ---------- */

/* Each argument: the name for the AI, the name in the page's call, its type, whether it is needed. */
typedef struct { const char *name, *as, *type; int needed; const char *about; } arg_t;
enum { ONCE, SEARCH, SCAN, CODE };
typedef struct { const char *name; int post, changes, how; const char *path, *fixed; const char *about; arg_t a[8]; } tool_t;

#define VALUES "A line for each: type, place without spaces, name. Such as: f32 [[eboot.bin+1A2B30]+18]+4C health. Types: i8 i16 i32 i64 f32 f64. The number at the place itself is read, so [eboot.bin+1A2B30]+4C is what lies 4C behind where the pointer at eboot.bin+1A2B30 leads."
#define ADDRESS "Module and offset (eboot.bin+1A2B30), a way over pointers ([[eboot.bin+1A2B30]+18]+4C), or a plain address. All numbers in hex."
static const tool_t TOOLS[] = {
    { "status", 0, 0, ONCE, "/api/state", "", "Which game is open in memps, whether it still runs, and whether its code can be read. If none is open, ask the user to choose it on memps' page.", { { 0 } } },
    { "list_games", 0, 0, ONCE, "/api/procs", "", "The running games and programs. Choosing one is up to the user.", { { 0 } } },
    { "read_code", 0, 0, ONCE, "/api/code", "", "Disassembles the running game's code. In each row: a address, s module+offset, b bytes, t instruction, to/ts where it leads.",
      { { "address", "a", "string", 1, ADDRESS }, { "count", "n", "integer", 0, "How many instructions, up to 100. 40 if left out." }, { "before", "before", "integer", 0, "1: the instructions that end at the address, instead of those from it on." } } },
    { "search_code", 1, 0, SEARCH, "/api/code/find", "kind=field", "Searches all code of the game for instructions that use an offset of an object, such as [reg+9C]. Give a second offset of the same object to narrow it down. access 4 (counts down) follows the value from reading to writing. Takes up to a minute.",
      { { "offset", "v", "string", 1, "In hex, such as 9C" }, { "access", "access", "integer", 0, "0 any use, 1 writes, 2 reads, 3 changes what was there, 4 counts it down" }, { "size", "size", "integer", 0, "Bytes: 1, 2, 4, 8; 0 any" }, { "with", "with", "string", 0, "A second offset that is used close by, in hex" }, { "within", "within", "integer", 0, "How close, in bytes (decimal); 256 if left out" }, { "same_register", "same", "integer", 0, "1: the second offset of the same register" }, { "same_way", "both", "integer", 0, "1: the second offset is used in the same way (access), too" } } },
    { "search_bytes", 1, 0, SEARCH, "/api/code/find", "kind=bytes", "Searches all code of the game for bytes, ?? for any.", { { "bytes", "v", "string", 1, "Such as 48 8B 05 ?? ?? ?? ?? 48 85 C0" } } },
    { "who_uses", 1, 0, SEARCH, "/api/code/find", "kind=refs", "All instructions that use a static address or lead to a place in the code (xrefs). Calls over a table of functions don't show.", { { "address", "v", "string", 1, ADDRESS } } },
    { "search_results", 0, 0, ONCE, "/api/code/found", "", "More rows of the last code search.", { { "from", "from", "integer", 0, "The first row, from 0" }, { "count", "n", "integer", 0, "Up to 100" } } },
    { "read_memory", 0, 0, ONCE, "/api/mem", "", "The game's data at an address, as it is now, also what the game itself can only read. b: hex from address a on, -- where nothing is. Without size, 256 bytes around it.", { { "address", "a", "string", 1, ADDRESS }, { "size", "n", "integer", 0, "Bytes from the address on, in decimal, up to 4096" } } },
    { "read_values", 1, 0, ONCE, "/api/record/once", "", "Up to 16 numbers from different places, as they are now.", { { "values", "values", "string", 1, VALUES } } },
    { "record", 1, 0, ONCE, "/api/record/start", "", "Reads up to 16 numbers again and again for a while and remembers each change. Then tell the user what to do in the game, and that he can press Mark on memps' page at the moments that matter, so that you needn't ask after each step. It runs from now on, so give him enough time. A new one replaces the last.",
      { { "values", "values", "string", 1, VALUES }, { "seconds", "seconds", "integer", 0, "Up to 600; 60 if left out" }, { "times_a_second", "rate", "integer", 0, "Up to 30; 10 if left out" } } },
    { "recorded", 0, 0, ONCE, "/api/record", "", "What record has seen so far or saw: for each value the changes as [milliseconds since the start, new value], null when it wasn't there, and the marks of the user. Of many changes, the lowest and highest of each stretch.", { { "points", "n", "integer", 0, "At most so many for each value; 600 if left out. 60 is enough to see the shape." } } },
    { "nearby", 0, 0, ONCE, "/api/near", "", "Raw bytes before and after a value, and which of them are pointers. Call it before and after something happens in the game to see what changes together.",
      { { "id", "id", "integer", 0, "Of a kept value, from list_values" }, { "address", "a", "string", 0, "Or: " ADDRESS }, { "before", "before", "integer", 0, "Bytes before, in decimal, up to 2048" }, { "after", "after", "integer", 0, "Bytes after, in decimal, up to 2048" } } },
    { "list_values", 0, 0, ONCE, "/api/table", "", "The values that the user has kept: name (label), address, value now, and the way over pointers to each.", { { 0 } } },
    { "ways", 0, 0, ONCE, "/api/table/ways", "", "All ways over pointers to a kept value. seen of links: how many of its steps the game's own code has. All of them: most likely a way the game goes itself.", { { "id", "id", "integer", 1, "From list_values" } } },
    { "functions", 0, 0, ONCE, "/api/functions", "", "The table of virtual functions of a C++ object, or at an address.", { { "address", "a", "string", 1, ADDRESS } } },
    { "writers", 0, 0, ONCE, "/api/watch", "", "What the last \"Who writes\" found: the instructions that wrote to a value, with registers. Only the user can start one, as it stops the game again and again; after it a real game should be started anew.", { { 0 } } },
    { "scan", 1, 0, SCAN, "/api/scan", "", "Looks for values in the game's data. Begin with first=1, let the user change the value in the game, then scan again without first to narrow it down. This replaces a scan of the user's, so ask before the first one.",
      { { "op", "op", "string", 1, "exact, between, greater, less, unknown (first scan); next scans also changed, same, up, down, up_by, down_by" }, { "value", "v", "string", 0, "In decimal" }, { "value2", "v2", "string", 0, "For between" }, { "type", "type", "string", 0, "First scan: i8 i16 i32 i64 f32 f64, or all" }, { "first", "first", "integer", 0, "1 for a new scan" }, { "compared_with_first", "since", "integer", 0, "Next scans, for changed, same, up, down: 1 compares with the first scan instead of the last one. Such as same, when a bar is full again" }, { "pause", "pause", "integer", 0, "1 to pause the game while scanning" } } },
    { "scan_results", 0, 0, ONCE, "/api/results", "", "What the scan has left, sorted by address, with the values now. With to_address only those in a range, such as an object you know; from then counts within it, and more says whether there are others.", { { "from", "from", "integer", 0, "The first one, from 0" }, { "count", "n", "integer", 0, "Up to 200" }, { "from_address", "lo", "string", 0, "Only from this address on" }, { "to_address", "hi", "string", 0, "Only before this address" } } },
    { "keep_value", 1, 1, ONCE, "/api/table/add", "", "Puts an address on the user's list of kept values. Changes nothing in the game.", { { "address", "a", "string", 1, ADDRESS }, { "type", "type", "string", 1, "i8 i16 i32 i64 f32 f64" }, { "name", "label", "string", 0, "What it is" } } },
    { "code_of_value", 1, 0, CODE, "/api/buddy/start", "", "Which functions change a kept value? Begin with this rather than reading code yourself: memps follows the value's ways over pointers through all of the game's code by rule, in some seconds, and gives the functions that get this very object, best first. object: the argument that has it; value_at: how far behind it the value is (pointer 0), or the next pointer on the way; amount: the argument that says how much; told: what it was told, if the user has pressed Listen on the page, and suggest: which hook fits that. Needs a saved value that is there now.", { { "id", "id", "integer", 1, "Of a kept value, from list_values" } } },
    { "code_of_value_result", 0, 0, ONCE, "/api/buddy", "", "The last answer of code_of_value once more, with what the functions were told since.", { { 0 } } },
    { "propose_protection", 1, 1, ONCE, "/api/buddy/hook", "", "Puts a hook on the list, switched off, that keeps one of these functions from lowering the value, only for this one object: others that use the function are left alone. Tell the user to save, to open the game's pause menu and to switch it on himself.",
      { { "row", "i", "integer", 1, "i of the row in code_of_value" }, { "function", "f", "string", 1, "f of the same row" }, { "how", "how", "string", 1, "below: leave it out when the amount is below 0; above: when it is above 0, for functions that take off what they are told; lower: when it is a new value and lower than now; always: leave it out in any case" }, { "name", "name", "string", 1, "What it does for the player, in a few words" } } },
    { "list_changes", 0, 0, ONCE, "/api/patches", "", "The changes to code on the list, with the old and the new bytes, and whether each is on.", { { 0 } } },
    { "propose_change", 1, 1, ONCE, "/api/patch/code", "off=1", "Puts a change of an instruction on the list, switched off. Read the code around it first and say what else may use it. Tell the user to save the game and to switch it on himself.",
      { { "address", "a", "string", 1, ADDRESS }, { "how", "how", "string", 1, "nop (does nothing), never or always (for a jump that depends on something), ret (the function ends here), bytes, asm" }, { "bytes", "bytes", "string", 0, "For how=bytes, in hex; for how=asm, assembly, see plan_hook, but without old and only as long as the instruction there. What is left becomes nop." }, { "name", "name", "string", 1, "What it does for the player, in a few words" } } },
    { "plan_hook", 1, 0, ONCE, "/api/patch/hook", "plan=1", "Shows what a hook would look like: the game jumps to code of one's own in a gap between functions, and back. Changes nothing.",
      { { "address", "a", "string", 1, ADDRESS " The instruction where the jump is put." }, { "how", "how", "string", 1, "up: the value written there can only go up, never down. asm: the assembly in code. own: the bytes given" }, { "code", "code", "string", 0, "For how=asm: Intel syntax, a line for each instruction. Numbers are in hex (#99 is decimal, (float)1.5 the bits of a float). A line \"old\" is the instruction that was there; without it, it is gone. Labels are written x: and jumped to with jmp x; \"back\" is where the game goes on. Addresses such as eboot.bin+1A2B30 work for call, jmp and in brackets. Flags are kept by themselves, registers aren't. ; begins a comment." }, { "raw", "raw", "integer", 0, "For how=asm: 1 to not keep the flags, which is needed to use rsp" }, { "bytes", "bytes", "string", 0, "For how=own: machine code in hex, up to 64 bytes. No calls and no addresses relative to rip. It has to leave all registers and flags as the code after it needs them." }, { "keep", "keep", "integer", 0, "For how=own: 1 to run the old instruction after it" } } },
    { "propose_hook", 1, 1, ONCE, "/api/patch/hook", "off=1", "Puts such a hook on the list, switched off. Use plan_hook first, and tell the user what it does.",
      { { "address", "a", "string", 1, "As for plan_hook" }, { "how", "how", "string", 1, "up, asm or own" }, { "code", "code", "string", 0, "For asm" }, { "raw", "raw", "integer", 0, "For asm" }, { "bytes", "bytes", "string", 0, "For own" }, { "keep", "keep", "integer", 0, "For own" }, { "name", "name", "string", 1, "What it does for the player, in a few words" } } },
    { "ask_to_log_calls", 1, 1, ONCE, "/api/calls/ask", "", "Asks the user to let memps write down who calls a function and with what, while he plays. It doesn't stop the game, unlike Who writes, but puts a jump there for that time. He has to press Start on the page, under Calls. The address should be the first instruction of a function, since the caller is read from the stack there. Kept are the registers and the caller of each call.",
      { { "address", "a", "string", 1, ADDRESS }, { "only_when", "when", "string", 0, "To leave out the rest where much comes through: ecx = 7C407083, edx != 0, or a place: [rsi+60]+8 = 5 (4 bytes there). Numbers in hex" }, { "also_read", "also", "string", 0, "Up to 4 places to read along (8 bytes each), with commas: rsi+20, [rsi+60]+8. They come in place of r12 to r15. What can't be an address is skipped, but a wrong one can still crash the game; so read the code first" }, { "seconds", "seconds", "integer", 0, "Up to 300; 30 if left out" }, { "name", "name", "string", 1, "What you want to find out, for the user" } } },
    { "logged_calls", 0, 0, ONCE, "/api/calls", "", "What was written down: callers, by where each call goes back to (the call is right before it), with the last call of each, and the last rows: [back to, ms, registers in the order of fields]. asked: it still waits for the user to press Start.",
      { { "rows", "n", "integer", 0, "How many of the last rows; 100 if left out, up to 1000" }, { "only_caller", "only", "string", 0, "Only rows that go back to this address (back_to, in hex)" } } },
    { "places", 0, 0, ONCE, "/api/places", "", "Where the player is now and the places he has saved, and how memps does it in this game (recipe; null: not known yet). proposed: what you have proposed and the user hasn't agreed to yet.", { { 0 } } },
    { "propose_places", 1, 1, ONCE, "/api/places/ask", "", "Teaches memps how to save where the player is in this game and how to bring him back there (teleport). The user has to agree on the page. If there is a recipe already, a better one takes its place then, and the places stay if position and size are the same. Find the place where the game keeps the player's position first (floats that change as he walks; read_memory around them, record while he walks), and then the function with which the game itself puts him elsewhere.",
      { { "position", "way", "string", 1, "A way that leads there after each start of the game, such as [eboot.bin+1A2B30]+40" }, { "size", "size", "integer", 1, "How many bytes to save and bring back, in decimal, up to 256: 12 for three floats, 64 for a matrix with the direction" }, { "code", "code", "string", 0, "Left out: the bytes are written back, which many games undo at once. Else assembly as for plan_hook (no old, no back), a function that the game's own thread runs: rdi has the saved bytes, rsi where eboot.bin begins. It runs far away from the game's code, so: lea rax, [rsi+1A2B30], then call rax. It has to keep rbx, rbp, r12 to r15, align the stack for calls, answer eax = 1 when it is done and 0 when it can't be done just now (not the right thread, no player); then it is tried again. End with ret" }, { "xyz", "xyz", "integer", 0, "Where in these bytes x, y and z are (floats), in decimal, to show how far away a place is" }, { "grid", "grid", "integer", 0, "If the game divides its map into cells: where the two numbers of 2 bytes are that say which one, in decimal" }, { "cell", "cell", "integer", 0, "How big a cell is, in decimal" }, { "name", "name", "string", 1, "What it does, in a few words" } } },
    { "list_cheats", 0, 0, ONCE, "/api/cheats", "", "The cheats that the user has opened from files of other tools, with the places they change. Where someone else's cheat for the same game goes shows which code matters. why: the reason that one can't be switched on; on: it is on now. Only the user switches them.", { { 0 } } },
    { "inside", 0, 0, ONCE, "/api/overlay", "", "Whether memps' own code runs in the game, which a menu over the game will need. beats: how often its thread came by in the last second; pads: how often the game asked for the controller; buttons: held now; frames: pictures the game finished in the last second; screens: how many it draws into in turn; drawn: pictures our box or menu went into; menu: off, ready, open or failed. Only the user puts it in and takes it out.", { { 0 } } },
    { "log", 0, 0, ONCE, "/api/log", "", "What memps has done, with errors.", { { 0 } } },
};
#define NTOOLS ((int)(sizeof TOOLS / sizeof *TOOLS))

static const char GUIDE[] =
    "memps is a memory tool for games on the user's own PS5, for games played alone. You see the running game: its code, its data now, and what the user has found. "
    "You can't change the game. What you propose is put on a list switched off, and the user switches it on on memps' page.\n"
    "To find what lowers a value: save it, then code_of_value and propose_protection; that needs no reading of code. Only if this finds nothing go on by hand:\n"
    "How to find the instruction behind a value: 1. list_values, and nearby to see the fields around it; ask the user to do something in the game and look again, to see which change together. "
    "2. The last number of its way is the offset in its object. search_code for it with access 4, and with a second field that changes along. If nothing is found try access 3: a function may add a negative number. "
    "The code may count offsets from an inner part of the object, so try smaller offsets as well. 3. read_code around each candidate, before and after. Counting with lock is how programs count who uses an object: never change that. "
    "Loops of or/andn are flags, runs of cmp/mov over many fields copy an object. 4. Say what else may go through the instruction: other weapons, enemies, reloading. "
    "Prefer a hook that only lets the value go up over a nop, since then reloading still works. 5. If the code doesn't tell, ask_to_log_calls on a function you suspect shows who calls it with what. As a last resort the user can press Who writes on the page; he should save first and start the game anew afterwards. "
    "To tell which of several values is the right one, record them all at once while the user plays, rather than asking him to report after each step. "
    "For teleporting: places and propose_places. "
    "Say plainly what is a guess.";

/* ---------- answers ---------- */

typedef struct { char *b; size_t n, cap; int bad; } out_t;
static void add(out_t *o, const char *s, size_t n) {
    if (o->n + n + 1 > o->cap) {
        size_t cap = (o->n + n + 1) * 2;
        char *b = realloc(o->b, cap);
        if (!b) { o->bad = 1; return; }
        o->b = b;
        o->cap = cap;
    }
    memcpy(o->b + o->n, s, n);
    o->b[o->n += n] = 0;
}
static void say(out_t *o, const char *s) { add(o, s, strlen(s)); }
static void quote(out_t *o, const char *s) {
    say(o, "\"");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        char e[8];
        if (c == '"' || c == '\\') { e[0] = '\\'; e[1] = (char)c; add(o, e, 2); }
        else if (c == '\n') say(o, "\\n");
        else if (c < 0x20) { snprintf(e, sizeof e, "\\u%04x", c); say(o, e); }
        else add(o, s, 1);
    }
    say(o, "\"");
}
static void encode(out_t *o, const char *s) {
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        char e[4];
        if ((c | 32) >= 'a' && (c | 32) <= 'z') { add(o, s, 1); continue; }
        if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_') { add(o, s, 1); continue; }
        snprintf(e, sizeof e, "%%%02X", c);
        say(o, e);
    }
}

static void list(out_t *o) {
    say(o, "{\"tools\":[");
    for (int i = 0; i < NTOOLS; i++) {
        const tool_t *t = &TOOLS[i];
        say(o, i ? ",{\"name\":" : "{\"name\":");
        quote(o, t->name);
        say(o, ",\"description\":");
        quote(o, t->about);
        say(o, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{");
        for (int k = 0; k < 8 && t->a[k].name; k++) {
            say(o, k ? "," : "");
            quote(o, t->a[k].name);
            say(o, ":{\"type\":");
            quote(o, t->a[k].type);
            say(o, ",\"description\":");
            quote(o, t->a[k].about);
            say(o, "}");
        }
        say(o, "},\"required\":[");
        for (int k = 0, n = 0; k < 8 && t->a[k].name; k++) if (t->a[k].needed) { say(o, n++ ? "," : ""); quote(o, t->a[k].name); }
        say(o, "]},\"annotations\":{\"readOnlyHint\":");
        say(o, t->changes ? "false,\"destructiveHint\":false,\"openWorldHint\":false}}" : "true,\"openWorldHint\":false}}");
    }
    say(o, "]}");
}

/* Waits until a search or a scan is done; the page asks again and again, too. */
static char *wait_for(mcp_call_t call, void *me, const char *path, const char *busy, int *status) {
    char *b = NULL;
    for (int i = 0; i < 250; i++) { /* 50 seconds; programs give up after a minute */
        free(b);
        b = call(me, 0, path, "n=50", status);
        if (!b || *status != 200 || !strstr(b, busy)) break;
        usleep(200 * 1000);
    }
    return b;
}

static void run(out_t *o, const char *params, mcp_call_t call, void *me) {
    char name[64] = "", v[8192];
    const char *n = member(params, "name"), *args = member(params, "arguments"), *why = NULL;
    const tool_t *t = NULL;
    out_t form = { 0 };
    if (n) text(n, name, sizeof name);
    for (int i = 0; i < NTOOLS; i++) if (!strcmp(TOOLS[i].name, name)) t = &TOOLS[i];
    if (!t) why = "there is no such tool";
    else say(&form, t->fixed);
    for (int k = 0; !why && k < 8 && t->a[k].name; k++) {
        const char *s = member(args, t->a[k].name);
        if (!s || !strncmp(s, "null", 4)) { if (t->a[k].needed) why = "an argument that is needed is missing"; continue; }
        if (*s == '"') { if (text(s, v, sizeof v) < 0) { why = "an argument is too long or can't be read"; break; } }
        else if (!strncmp(s, "true", 4)) strcpy(v, "1");
        else if (!strncmp(s, "false", 5)) strcpy(v, "0");
        else { size_t l = strspn(s, "+-0123456789.eE"); if (!l || l > 30) { why = "an argument has to be a text or a number"; break; } memcpy(v, s, l); v[l] = 0; }
        if (form.n) say(&form, "&");
        say(&form, t->a[k].as);
        say(&form, "=");
        if (t->changes && !strcmp(t->a[k].name, "name")) { /* so that it is seen whose it is */
            say(&form, "AI%3A%20");
            size_t l = strlen(v);
            if (l > 55) { l = 55; while (l && ((unsigned char)v[l] & 0xc0) == 0x80) l--; v[l] = 0; } /* not in the middle of a letter */
        }
        encode(&form, v);
    }
    int status = 400;
    char *b = why || form.bad ? NULL : call(me, t->post, t->path, form.n ? form.b : "", &status);
    if (b && status == 200 && t->how == CODE) { free(b); b = wait_for(call, me, "/api/buddy", "\"busy\":true", &status); }
    if (b && status == 200 && t->how == SEARCH) { free(b); b = wait_for(call, me, "/api/code/found", "\"busy\":true", &status); }
    if (b && status == 200 && t->how == SCAN) { free(b); b = wait_for(call, me, "/api/state", "\"scan\":{\"busy\":true", &status); }
    free(form.b);
    say(o, "{\"content\":[{\"type\":\"text\",\"text\":");
    quote(o, why ? why : b ? b : "out of memory");
    say(o, status == 200 ? "}],\"isError\":false}" : "}],\"isError\":true}");
    free(b);
}

char *mcp_answer(const char *body, mcp_call_t call, void *me) {
    char method[64] = "", id[80] = "", v[32] = "";
    const char *end = skip(body, 0), *m, *i, *p;
    out_t o = { 0 };
    int ok = end && !*space(end) && *space(body) == '{';
    m = ok ? member(body, "method") : NULL;
    i = ok ? member(body, "id") : NULL;
    p = ok ? member(body, "params") : NULL;
    if (m) text(m, method, sizeof method);
    if (i) { size_t n = (size_t)(skip(i, 0) - i); if (n < sizeof id && (*i == '"' || *i == '-' || (*i >= '0' && *i <= '9'))) { memcpy(id, i, n); id[n] = 0; } }
    if (ok && m && !i) return NULL; /* only told us something */
    if (ok && !m && i) return NULL;
    say(&o, "{\"jsonrpc\":\"2.0\",\"id\":");
    say(&o, *id ? id : "null");
    if (!ok) say(&o, ",\"error\":{\"code\":-32700,\"message\":\"this isn't one JSON object\"}");
    else if (!strcmp(method, "initialize")) {
        const char *w = member(p, "protocolVersion");
        if (w) text(w, v, sizeof v);
        say(&o, ",\"result\":{\"protocolVersion\":");
        quote(&o, !strcmp(v, "2024-11-05") || !strcmp(v, "2025-03-26") ? v : "2025-06-18");
        say(&o, ",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"memps\",\"version\":\"" APP_VERSION "\"},\"instructions\":");
        quote(&o, GUIDE);
        say(&o, "}");
    } else if (!strcmp(method, "ping")) say(&o, ",\"result\":{}");
    else if (!strcmp(method, "tools/list")) { say(&o, ",\"result\":"); list(&o); }
    else if (!strcmp(method, "tools/call")) { say(&o, ",\"result\":"); run(&o, p, call, me); }
    else say(&o, ",\"error\":{\"code\":-32601,\"message\":\"no such method\"}");
    say(&o, "}");
    if (o.bad) { free(o.b); o.b = NULL; }
    return o.b ? o.b : strdup("{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32603,\"message\":\"out of memory\"}}");
}
