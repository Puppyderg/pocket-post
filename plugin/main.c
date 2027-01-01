// Pocket Post inside any game: a Luma plugin that lets a paired PC see both screens.
// It reads the picture the display hardware is showing, presses buttons, and closes the game to go back to Pocket Post.
// Nothing on the card changes. In memory, it changes where the running game exits, because the network has to be closed before that,
// and, only while pressing, where the console's button services read from.
// A game whose exit can't be found is left alone, without a network.
#include <3ds.h>
#include <stdio.h>
#include <string.h>

typedef struct { u32 magic, version, heap, heap_size, size; } Header;      // what Luma tells a plugin
#define HEADER ((Header *)0x07000000)

bool pp_start(const char *name); void pp_stop(void); void pp_log(const char *fmt, ...); bool pp_save_shot(int which, const char *path); bool pp_closing(void); bool pp_next_keys(u32 *keys, int stick[4], int touch[2]);
extern bool pp_soc_failed; extern char *fake_heap_start, *fake_heap_end; extern u32 __bss_start__[], __bss_end__[];
void __sync_init(void), __system_initSyscalls(void);
void *__service_ptr; u32 __system_runflags, __apt_appid = 0x300;       // normally set by the start-up code this plugin does without
static u8 s_stack[0x6000] __attribute__((aligned(8)));

static void note(const char *what, Result r)
{
    FILE *f = fopen("sdmc:/3ds/PocketPost-logs/plugin.txt", "a");
    if (f) { fprintf(f, "%s %08lX\n", what, (unsigned long)r); fclose(f); }
}

static volatile bool s_leave, s_gone; static int s_exits, s_others, s_asks; static u32 s_seen[4][3];
static bool pause_for(int ms) { for (; ms > 0 && !s_leave; ms -= 50) svcSleepThread(50000000LL); return !s_leave; }

// The game's own exit comes here, on one of its threads, so only plain system calls. Once a process really starts exiting its
// other threads are stopped at once, and an open network then leaves the console stuck on "closing software".
void __attribute__((used)) leave_now(void)
{
    s_leave = true;
    for (int i = 0; i < 250 && !s_gone; i++) svcSleepThread(20000000LL);
}
static void __attribute__((noreturn)) before_exit(void) { leave_now(); svcExitProcess(); __builtin_unreachable(); }

// Homebrew first asks the system to close it, and the system may then end it on the spot, before it gets to its own exit. With the
// network still open such a game stays in memory, and the next start of it fails. So its "svc 0x32; bx lr", which sends every
// request, leads here, and we leave before that one goes out. Everything else goes straight through.
#define CLOSE_ME 0x00270044                                             // APT:CloseApplication
void before_ask(void);
__asm__(".text\n.arm\n.balign 4\n"
    "before_ask:\n mrc p15, 0, r1, c13, c0, 3\n ldr r1, [r1, #0x80]\n ldr r2, =0x00270044\n cmp r1, r2\n beq 2f\n"
    "1: svc 0x32\n bx lr\n"
    "2: push {r0, lr}\n bl leave_now\n pop {r0, lr}\n b 1b\n .ltorg\n");

// "svc 3; bx lr" in the game's code becomes a jump to before_exit. A lone "svc 3" only has room for a short jump, so it goes to
// the first of those. Neither ever returns, so nothing after them matters.
static void find_exits(void)
{
    MemInfo m; PageInfo p; u32 *first = NULL, *c, *end;
    if (R_FAILED(svcQueryMemory(&m, &p, 0x00100000)) || m.base_addr > 0x00100000) return;
    end = (u32 *)(m.base_addr + m.size) - 1;
    for (c = (u32 *)0x00100000; c < end; c++)
        if (c[0] == 0xEF000003 && c[1] == 0xE12FFF1E) { c[0] = 0xE51FF004; c[1] = (u32)before_exit; if (!first) first = c; s_exits++; }
    for (c = (u32 *)0x00100000; c < end; c++)
        if ((c[0] & 0x0FFFFFFF) == 0x0F000003 && c[0] < 0xF0000000) {
            if (s_others < 4) { s_seen[s_others][0] = (u32)c; s_seen[s_others][1] = c[0]; s_seen[s_others][2] = c[1]; }
            s_others++;
            if (first && (c[0] >> 28 == 14 || c[1] >> 28 == 14)) c[0] = (c[0] & 0xF0000000) | 0x0A000000 | ((u32)(first - c - 2) & 0x00FFFFFF);     // a conditional one only among code
        }
    bool asks = false;
    for (c = (u32 *)0x00100000; c < end && !asks; c++) asks = *c == CLOSE_ME;
    for (c = (u32 *)0x00100000; c < end && asks && first; c++)
        if (c[0] == 0xEF000032 && c[1] == 0xE12FFF1E) { c[0] = 0xE51FF004; c[1] = (u32)before_ask; s_asks++; }
    __asm__ volatile("svc 0x92\n svc 0x94" ::: "r0", "r1", "r2", "r3", "r12", "lr", "memory", "cc");     // Luma's: flush data, forget old instructions
}

// ---------------------------------------------------------------- pressing buttons
// Two system programs read the controls: "hid" the buttons, Circle Pad and touch screen, "ir" the C-Stick, ZL and ZR.
// While something is being played, a few words of their code in memory lead here instead, where ours is put in place of what the
// hardware said. Everything is put back as soon as the presses end. Luma shows all physical memory to every program, uncached,
// from 0x80000000, so that is where the code below runs from.
#define PHYSICAL(p) ((vu32 *)((p) | 0x80000000))
#define PAD_VA 0x1EC46000
#define PAD_REG (*PHYSICAL(0x10146000))
#define HOME_KEY (1u << 16)
#define TOUCH_KEY (1u << 20)
#define COUNT(a) (sizeof (a) / sizeof *(a))

// hid and ir keep running while we change them, and may be anywhere in the code at that moment. So every change is one word, and
// makes sense whether they see the old word or the new one. Each call we take over goes through three spare words of theirs:
//   [0] either "jump to [2]" or what the original did, [1] how the original goes on, [2] our function
// Taking over and letting go are then just a change of [0], and someone already inside our function still returns to the right place.
typedef struct { u32 start, size, text; const vu32 *seen; Handle handle; } Prog;       // a system program, while we look through it
typedef struct { vu32 *at[8]; u32 was[8], now[8]; int n, ready; bool on; } Patch;      // ready: 0 not looked, 1 yes, -1 can't
static Patch s_buttons, s_stick;
static vu32 s_pad __attribute__((aligned(32)));
#define LOOK_AT 0x07600000                                              // free addresses above the plugin and below the game's heap
#define JUMP 0xE59FF000                                                 // ldr pc, [pc]: goes to the address two words on

// Luma's own system calls. They change r1-r3 and r12, so the compiler has to see them as ordinary functions.
Result map_ex(Handle to, u32 at, Handle from, u32 what, u32 size); Result unmap_ex(Handle p, u32 at, u32 size);
u32 to_physical(const volatile void *p, u32 write); void flush_all(void);
__asm__(".text\n.arm\n.balign 4\n"
    "map_ex:\n push {r4, r5, lr}\n ldr r4, [sp, #12]\n svc 0xA0\n pop {r4, r5, pc}\n"
    "unmap_ex:\n svc 0xA1\n bx lr\n"
    "to_physical:\n svc 0x90\n bx lr\n"
    "flush_all:\n svc 0x92\n svc 0x94\n bx lr\n");
static vu32 *own(const volatile void *p) { u32 pa = to_physical(p, 0); return pa ? PHYSICAL(pa) : NULL; }

// These run inside hid and ir, so they only use what is next to them. The words after each are filled in by us; 0 means "leave it".
void hook_touch(void), hook_stick(void), hook_wait(void);
extern u32 hole_touch[2], hole_stick[2];
__asm__(".text\n.arm\n.balign 256\n"
    "hook_touch:\n"                     // instead of a whole function: asks for the touch screen and Circle Pad. r0 where the handle is, r1 where the answer goes
    " push {r3-r5, lr}\n mov r5, r1\n mrc p15, 0, r4, c13, c0, 3\n mov r1, #0x10000\n str r1, [r4, #0x80]!\n ldr r0, [r0]\n svc 0x32\n"
    " cmp r0, #0\n popne {r3-r5, pc}\n ldr r1, [r4, #8]\n ldr r2, [r4, #12]\n"
    " ldr r3, hole_touch\n cmp r3, #0\n movne r1, r3\n ldr r3, hole_touch + 4\n cmp r3, #0\n movne r2, r3\n"
    " str r1, [r5]\n str r2, [r5, #4]\n ldr r0, [r4, #4]\n pop {r3-r5, pc}\n"
    "hole_touch: .word 0, 0\n"
    "hook_stick:\n"                     // instead of a call: makes it, then changes the answer, which is where r5 says
    " push {r4, lr}\n ldr r12, hole_stick\n blx r12\n pop {r4, lr}\n"
    " ldr r12, hole_stick + 4\n cmp r12, #0\n bxeq lr\n str r12, [r5]\n mov r0, #0\n bx lr\n"
    "hole_stick: .word 0, 0\n"
    "hook_wait:\n"                      // instead of waiting until the C-Stick moves: 6 ms at most
    " mov r2, #0x600000\n mov r3, #0\n svc 0x24\n mov r0, #0\n bx lr\n .balign 256\n");

static vu32 *u_pad, *u_touch, *u_stick;             // s_pad and the words to fill in, where hid and ir see them

static void close_prog(Prog *g)
{
    if (g->seen) unmap_ex(CUR_PROCESS_HANDLE, LOOK_AT, g->size);
    if (g->handle) svcCloseHandle(g->handle);
    g->seen = NULL; g->handle = 0;
}

static Result open_prog(Prog *g, u32 title)
{
    static u32 ids[128]; s32 n = 0; Handle p = 0; s64 v; Result r = svcGetProcessList(&n, ids, 128);
    memset(g, 0, sizeof *g);
    if (R_FAILED(r)) return r;
    for (int i = 0; i < n && !p; i++) {
        if (R_FAILED(r = svcOpenProcess(&p, ids[i]))) { p = 0; continue; }
        if (R_FAILED(svcGetProcessInfo(&v, p, 0x10001)) || (u64)v >> 32 != 0x00040130 || ((u32)v & 0x0FFFFFFF) != title) { svcCloseHandle(p); p = 0; }
    }
    if (!p) return R_FAILED(r) ? r : -10;
    g->handle = p;
    for (int i = 0; i < 3; i++) if (R_SUCCEEDED(svcGetProcessInfo(&v, p, 0x10002 + i))) { g->size += (u32)v; if (!i) g->text = (u32)v; }
    if (R_FAILED(r = svcGetProcessInfo(&v, p, 0x10005))) return r;
    g->start = (u32)v;
    if (!g->text || g->text % 0x1000 || g->size % 0x1000 || g->size > 0x200000) return -11;
    if (R_SUCCEEDED(r = map_ex(CUR_PROCESS_HANDLE, LOOK_AT, p, g->start, g->size))) g->seen = (const vu32 *)LOOK_AT;
    return r;
}

// Where these words are in the program, if they're there exactly `times` times.
static bool look(Prog *g, const u32 *want, u32 n, u32 *at, int times)
{
    int found = 0;
    for (u32 i = 0; (i + n) * 4 <= g->size; i++) {
        u32 k = 0; while (k < n && g->seen[i + k] == want[k]) k++;
        if (k == n) { if (found < times) at[found] = i; found++; }
    }
    return found == times;
}

static u32 branch(u32 kind, u32 from, u32 to) { return kind | ((to - from - 2) & 0xFFFFFF); }      // kind: 0xEA000000 b, 0xEB000000 bl
static vu32 *place(Prog *g, u32 i) { return own(&g->seen[i]); }

static bool change(Patch *p, vu32 *at, u32 was, u32 now)
{
    if (!at || *at != was) return false;
    p->at[p->n] = at; p->was[p->n] = was; p->now[p->n++] = now; return true;
}

// Sends the instruction at `at` through spare words `spare`. first, then: what the original did and how it goes on.
static bool divert(Prog *g, Patch *p, u32 spare, u32 at, u32 kind, u32 first, u32 then, void (*to)(void))
{
    vu32 *a = place(g, spare), *b = place(g, spare + 1), *c = place(g, spare + 2), *to_ = own((const void *)to);
    if (!a || !b || !c || !to_) return false;
    *a = first; *b = then; *c = (u32)to_;
    return change(p, a, first, JUMP) && change(p, place(g, at), g->seen[at], branch(kind, at, spare));
}

// The end of a program's last code page is unused. A game that ran earlier may have left our words there, resting.
static u32 spare_words(Prog *g, u32 n, const u32 *ours)
{
    u32 at = g->text / 4 - n; bool zero = true, left = true;
    for (u32 i = 0; i < n; i++) { u32 w = g->seen[at + i]; if (w) zero = false; if (i % 3 != 2 && w != ours[i]) left = false; }
    for (u32 i = 1; i <= 4; i++) if (g->seen[at - i]) return 0;         // clear of whatever comes before
    return zero || left ? at : 0;
}

static Result prepare_buttons(Patch *p, Prog *g)
{
    static const u32 pad[] = { PAD_VA, 0x4001 }, ask[] = { 0xE92D4070, 0xE1A05001, 0xEE1D4F70, 0xE3A01801, 0xE5A41080 };
    u32 at[2], in, free_; Result r = open_prog(g, 0x1D02);
    if (R_FAILED(r)) return r;
    u_pad = own(&s_pad); u_touch = own(hole_touch);
    if (!u_pad || !u_touch || !look(g, pad, 2, at, 2)) return -20;
    if (!look(g, ask, COUNT(ask), &in, 1) || in * 4 >= g->text) return -21;
    u32 rest[3] = { ask[0], branch(0xEA000000, g->text / 4 - 2, in + 1), 0 };
    if (!(free_ = spare_words(g, 3, rest))) return -22;
    if (!divert(g, p, free_, in, 0xEA000000, rest[0], rest[1], hook_touch)) return -23;
    *u_pad = PAD_REG;
    return change(p, place(g, at[0]), PAD_VA, (u32)u_pad) && change(p, place(g, at[1]), PAD_VA, (u32)u_pad) ? 0 : -24;
}

static Result prepare_stick(Patch *p, Prog *g)
{
    static const u32 read[] = { 0xE5940000, 0xE1A01005, 0xE3A03005, 0xE3A02011 }, wait[] = { 0xE5900000, 0xEF000024, 0xE1B01FA0, 0xE1A0A000 };
    u32 in, w, bl, call, up, free_; Result r = open_prog(g, 0x3302);
    if (R_FAILED(r)) return r;
    if (!(u_stick = own(hole_stick)) || !look(g, read, COUNT(read), &in, 1)) return -30;
    if (!look(g, wait, COUNT(wait), &w, 1)) return -31;
    in += 4; bl = g->seen[in]; call = in + 2 + (u32)((s32)(bl << 8) >> 8);
    if (bl >> 24 != 0xEB || call * 4 >= g->text || in * 4 >= g->text || w * 4 >= g->text) return -32;
    for (up = 1; up < 0x400 && up <= w && (g->seen[w - up] & 0xFFFF4400) != 0xE92D4400; up++) ;       // a call here is only safe in a function that has saved r10 and lr
    if (up == 0x400 || up > w) return -33;
    u32 at = g->text / 4 - 6, rest[6] = { branch(0xEA000000, at, call), 0xE12FFF1E, 0, wait[1], 0xE12FFF1E, 0 };
    if (!(free_ = spare_words(g, 6, rest))) return -34;
    u_stick[0] = g->start + call * 4; u_stick[1] = 0x80800081;       // in the middle, nothing held
    return divert(g, p, free_, in, 0xEB000000, rest[0], rest[1], hook_stick) && divert(g, p, free_ + 3, w + 1, 0xEB000000, rest[3], rest[4], hook_wait) ? 0 : -35;
}

static void learn_touch(void);

static bool put(Patch *p)
{
    if (p->on || p->ready < 0) return p->on;
    if (!p->ready) {
        static Prog g; bool pad = p == &s_buttons; Result r = pad ? prepare_buttons(p, &g) : prepare_stick(p, &g);
        flush_all(); close_prog(&g);
        if (pad) learn_touch();
        note(pad ? "buttons, Circle Pad and touch" : "C-Stick, ZL and ZR", r);
        if (R_FAILED(r)) { p->ready = -1; pp_log("This console's %s can't be pressed from here (%ld).", pad ? "buttons" : "C-Stick", (long)r); return false; }
        p->ready = 1;
    }
    for (int i = 0; i < p->n; i++) *p->at[i] = p->now[i];               // the spare words first, then the way to them
    flush_all(); return p->on = true;
}

static void put_back(void)
{
    bool any = s_buttons.on || s_stick.on;
    for (Patch *p = &s_buttons; p; p = p == &s_buttons ? &s_stick : NULL) {
        for (int i = p->n; p->on && i--; ) {
            *p->at[i] = p->was[i];
            // The C-Stick reads as fully down when it is asked without having moved. So ir goes back to waiting for it first,
            // with "in the middle" as the last thing it heard, and only then reads the real one again.
            if (p == &s_stick && i == 2) { flush_all(); svcSleepThread(40000000LL); }
        }
        p->on = false;
    }
    if (any) { flush_all(); svcSleepThread(50000000LL); }               // until neither can still be in our code
}

// Each console's touch screen is measured in the factory and in System Settings: two points, as raw numbers and as pixels.
typedef struct { s16 x, y, px, py; } Point;
static Point s_touch[2] = { { 0, 0, 0, 0 }, { 4095 * 200 / 320, 4095 * 200 / 240, 200, 200 } };      // close enough if they can't be read

static void learn_touch(void)
{
    static u8 b[16] __attribute__((aligned(4))); Point p[2]; Result r = cfguInit();
    if (R_SUCCEEDED(r)) { r = CFGU_GetConfigInfoBlk2(sizeof b, 0x00040000, b); if (R_FAILED(r)) r = CFG_GetConfigInfoBlk4(sizeof b, 0x00040000, b); cfguExit(); }
    memcpy(p, b, sizeof p);
    int w = p[1].px - p[0].px, h = p[1].py - p[0].py, rw = p[1].x - p[0].x, rh = p[1].y - p[0].y;
    if (R_SUCCEEDED(r) && w && h && rw / w >= 10 && rw / w <= 16 && rh / h >= 13 && rh / h <= 21) memcpy(s_touch, p, sizeof p);       // about 12.8 and 17 a pixel
    else note("touch settings not read", r);
}

static u32 clamp(int v, int most) { return v < 0 ? 0 : v > most ? most : v; }

static void press(u32 keys, const int stick[4], const int touch[2])     // for a sixtieth of a second
{
    static bool home; bool h = keys & HOME_KEY, tap = keys & TOUCH_KEY, pad = stick[0] || stick[1], more = stick[2] || stick[3] || keys & (KEY_ZL | KEY_ZR);
    if (keys & 0xFFF || tap || pad) put(&s_buttons);
    if (more) put(&s_stick);
    if (s_buttons.on) {
        *u_pad = PAD_REG & ~(keys & 0xFFF);               // the register has a 0 for each button held
        u_touch[0] = tap ? 1 << 24 | clamp(s_touch[0].y + (touch[1] - s_touch[0].py) * (s_touch[1].y - s_touch[0].y) / (s_touch[1].py - s_touch[0].py), 4095) << 12
                                 | clamp(s_touch[0].x + (touch[0] - s_touch[0].px) * (s_touch[1].x - s_touch[0].x) / (s_touch[1].px - s_touch[0].px), 4095) : 0;
        u_touch[1] = pad ? clamp(2048 + stick[1] * 1488 / 156, 4095) << 12 | clamp(2048 + stick[0] * 1488 / 156, 4095) : 0;
    }
    if (s_stick.on) {                   // this stick's own axes are turned by an eighth
        int x = (stick[2] + stick[3]) * 181 * 127 / (256 * 156), y = (stick[3] - stick[2]) * 181 * 127 / (256 * 156);
        u_stick[1] = more ? clamp(128 + y, 255) << 24 | clamp(128 + x, 255) << 16 | (keys & KEY_ZR ? 0x200 : 0) | (keys & KEY_ZL ? 0x400 : 0) | 0x81 : 0x80800081;
    }
    if (h != home) { srvPublishToSubscriber(h ? 0x204 : 0x205, 0); home = h; }
    for (u64 until = svcGetSystemTick() + SYSCLOCK_ARM11 / 60; svcGetSystemTick() < until; svcSleepThread(1000000LL))
        if (s_buttons.on) *u_pad = PAD_REG & ~(keys & 0xFFF);     // the person can still press buttons too
}

static void let_go(void) { static const int none[4]; press(0, none, none); put_back(); }

// ---------------------------------------------------------------- going back to Pocket Post

static Result apt(u32 *b, int words)    // one call to the system's app manager, which takes one at a time
{
    static const char *const names[] = { "APT:U", "APT:S", "APT:A" }; Handle h = 0; Result r = -1; u32 *c = getThreadCommandBuffer();
    for (int i = 0; i < 3 && R_FAILED(r); i++) r = srvGetServiceHandleDirect(&h, names[i]);
    if (R_FAILED(r)) return r;
    memcpy(c, b, words * 4);
    if (R_SUCCEEDED(r = svcSendSyncRequest(h))) { r = c[1]; memcpy(b, c, 6 * 4); }
    svcCloseHandle(h); return r;
}

static Result back_to_post(void)
{
    static u8 none[4]; Handle lock; Result r;
    u32 ask[8] = { IPC_MakeHeader(0x1, 1, 0), 0 }, ready[8] = { IPC_MakeHeader(0x31, 4, 0), 0, 0x0F3C3000, 0x00040000, MEDIATYPE_SD };
    u32 go[8] = { IPC_MakeHeader(0x32, 2, 4), 0, 0, IPC_Desc_StaticBuffer(0, 0), (u32)none, IPC_Desc_StaticBuffer(0, 2), (u32)none };
    if (R_FAILED(r = apt(ask, 2))) return r;
    lock = ask[5];
    if (R_FAILED(r = svcWaitSynchronization(lock, 5000000000LL)) || r) return r ? r : -1;
    r = apt(ready, 5); svcReleaseMutex(lock);
    if (R_SUCCEEDED(r)) { svcWaitSynchronization(lock, 5000000000LL); r = apt(go, 7); svcReleaseMutex(lock); }
    svcCloseHandle(lock); return r;
}

static void run(void *x)
{
    bool on = false, sd = false; Result r; (void)x;
    __sync_init(); __system_initSyscalls();
    if (pause_for(3000)) {                              // let the game get going first
        if (R_SUCCEEDED(r = srvInit()) && R_SUCCEEDED(r = fsInit())) sd = R_SUCCEEDED(r = archiveMountSdmc());
        if (sd) {
            note("--- exits found", s_exits); note("other exits", s_others); note("closing requests", s_asks);
            for (int i = 0; i < s_others && i < 4; i++) { note("  at", s_seen[i][0]); note("  is", s_seen[i][1]); note("  then", s_seen[i][2]); }
            on = s_exits && pp_start("A game with the Pocket Post plugin");
            note(on ? pp_soc_failed ? "running, network not opened" : "running" : "not running", r);
            if (on) pp_log("A paired PC can see its screens, press buttons and close it. Its files aren't changed.");
            if ((!on || pp_soc_failed) && pause_for(15000)) {
                bool a = pp_save_shot(0, "sdmc:/3ds/PocketPost-logs/plugin-top.bin"), b = pp_save_shot(1, "sdmc:/3ds/PocketPost-logs/plugin-bottom.bin");
                note("saved pictures", a << 4 | b);
            }
        }
    }
again:
    for (u32 keys; !s_leave && !pp_closing(); ) {
        int stick[4], touch[2];
        if (on && pp_next_keys(&keys, stick, touch)) press(keys, stick, touch);
        else { let_go(); pause_for(50); }
    }
    let_go();
    bool back = !s_leave;
    if (sd) note("the game is exiting", 0);
    if (on) pp_stop();
    if (sd) { note("closed the network", 0); }
    if (back) {
        Result b = back_to_post();
        if ((u32)b == 0xC8A0CC04) {                      // the game is paused behind the HOME Menu, so go back to it first
            for (int i = 0; i < 15; i++) press(HOME_KEY, (const int[4]){ 0 }, (const int[2]){ 0 });
            let_go(); svcSleepThread(2500000000LL); b = back_to_post();
        }
        if (sd) note("back to Pocket Post", b);
        if (R_FAILED(b)) { on = pp_start("A game with the Pocket Post plugin"); goto again; }        // stay reachable
    }
    if (sd) archiveUnmountAll();
    s_gone = true;
    if (back) svcExitProcess();
    svcExitThread();
}

void begin(void)            // on the game's own first thread, before the game: do as little as possible
{
    Handle t; for (u32 *p = __bss_start__; p < __bss_end__; p++) *p = 0;
    fake_heap_start = (char *)HEADER->heap; fake_heap_end = fake_heap_start + HEADER->heap_size;
    find_exits();
    if (R_SUCCEEDED(svcCreateThread(&t, run, 0, (u32 *)(s_stack + sizeof s_stack), 0x20, -2))) svcCloseHandle(t);
}

__asm__(".section .start, \"ax\"\n.arm\n.global _start\n_start:\n push {r0-r12, lr}\n mrs r4, cpsr\n mov r5, sp\n bic sp, sp, #7\n bl begin\n mov sp, r5\n msr cpsr_f, r4\n pop {r0-r12, lr}\n bx lr\n.text\n");
