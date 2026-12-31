// Pocket Post inside any game: a Luma plugin that lets a paired PC see both screens.
// It only looks. It reads the picture the display hardware is showing.
// It can also press buttons, and close the game to go back to Pocket Post.
// The one thing it changes in the running game (never on the card) is where it exits: the network has to be closed before that.
// A game whose exit can't be found is left alone, without a network.
#include <3ds.h>
#include <stdio.h>
#include <string.h>

typedef struct { u32 magic, version, heap, heap_size, size; } Header;      // what Luma tells a plugin
#define HEADER ((Header *)0x07000000)

bool pp_start(const char *name); void pp_stop(void); void pp_log(const char *fmt, ...); bool pp_save_shot(int which, const char *path); bool pp_closing(void); bool pp_next_keys(u32 *keys);
extern bool pp_soc_failed; extern char *fake_heap_start, *fake_heap_end; extern u32 __bss_start__[], __bss_end__[];
void __sync_init(void), __system_initSyscalls(void);
void *__service_ptr; u32 __system_runflags, __apt_appid = 0x300;       // normally set by the start-up code this plugin does without
static u8 s_stack[0x6000] __attribute__((aligned(8)));

static void note(const char *what, Result r)
{
    FILE *f = fopen("sdmc:/3ds/PocketPost-logs/plugin.txt", "a");
    if (f) { fprintf(f, "%s %08lX\n", what, (unsigned long)r); fclose(f); }
}

static volatile bool s_leave, s_gone; static int s_exits, s_others; static u32 s_seen[4][3];
static bool pause_for(int ms) { for (; ms > 0 && !s_leave; ms -= 50) svcSleepThread(50000000LL); return !s_leave; }

// The game's own exit comes here, on one of its threads, so only plain system calls. Once a process really starts exiting its
// other threads are stopped at once, and an open network then leaves the console stuck on "closing software".
static void __attribute__((noreturn)) before_exit(void)
{
    s_leave = true;
    for (int i = 0; i < 250 && !s_gone; i++) svcSleepThread(20000000LL);
    svcExitProcess(); __builtin_unreachable();
}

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
    __asm__ volatile("svc 0x92\n svc 0x94" ::: "r0", "r1", "r2", "r3", "r12", "lr", "memory", "cc");     // Luma's: flush data, forget old instructions
}

// ---------------------------------------------------------------- pressing buttons
// The system's hid program reads the buttons from a hardware register, whose address it keeps in two places. While buttons are
// being played both point at s_pad instead, which gets the real buttons plus ours. They're put back as soon as the presses end.
#define PHYSICAL(p) ((vu32 *)((p) | 0x80000000))
#define PAD_VA 0x1EC46000
#define PAD_REG (*PHYSICAL(0x10146000))
#define HOME_KEY (1u << 16)
static vu32 s_pad __attribute__((aligned(32))); static vu32 *s_where[2]; static bool s_ours;

static Result __attribute__((naked, noinline, noclone)) control_process(__attribute__((unused)) Handle p, __attribute__((unused)) u32 op, __attribute__((unused)) void *out, __attribute__((unused)) u32 in) { __asm__("svc 0xB3\n bx lr"); }       // Luma's; 4 finds a physical address
static void __attribute__((naked, noinline, noclone)) flush_data(void) { __asm__("svc 0x92\n bx lr"); }
static u32 physical(Handle p, u32 va) { u32 pa = 0; return R_SUCCEEDED(control_process(p, 4, &pa, va)) ? pa : 0; }

static Result find_pad(void)
{
    static u32 ids[128]; s32 n = 0; Handle p = 0; s64 title, start, part; u32 size = 0; int found = 0;
    Result r = svcGetProcessList(&n, ids, 128);
    if (R_FAILED(r)) return r;
    for (int i = 0; i < n && !p; i++) {
        if (R_FAILED(r = svcOpenProcess(&p, ids[i]))) { p = 0; continue; }
        if (R_FAILED(svcGetProcessInfo(&title, p, 0x10001)) || (u64)title >> 32 != 0x00040130 || ((u32)title & 0x0FFFFFFF) != 0x1D02) { svcCloseHandle(p); p = 0; }
    }
    if (!p) return R_FAILED(r) ? r : -10;
    for (int i = 0; i < 3; i++) if (R_SUCCEEDED(svcGetProcessInfo(&part, p, 0x10002 + i))) size += (u32)part;
    if (R_FAILED(r = svcGetProcessInfo(&start, p, 0x10005)) || size > 0x100000) { svcCloseHandle(p); return R_FAILED(r) ? r : -11; }
    flush_data();
    for (u32 at = 0; at < size; at += 0x1000) {
        u32 pa = physical(p, (u32)start + at);
        if (pa) for (int i = 0; i < 1023; i++) {
            vu32 *w = PHYSICAL(pa) + i;
            if (w[0] == PAD_VA && w[1] == 0x4001) { if (found < 2) s_where[found] = w; found++; }
        }
    }
    svcCloseHandle(p);
    if (found != 2) { s_where[0] = NULL; return -20 - found; }
    return 0;
}

static vu32 *pad_uncached(void) { static vu32 *u; if (!u) { u32 pa = physical(CUR_PROCESS_HANDLE, (u32)&s_pad); if (pa) u = PHYSICAL(pa); } return u; }

static bool take_buttons(void)
{
    if (!s_where[0]) {
        Result r = find_pad(); note("buttons found", r);
        if (R_FAILED(r)) return false;
    }
    if (!pad_uncached()) { note("no address for the buttons", 0); return false; }
    *pad_uncached() = PAD_REG; flush_data();
    for (int i = 0; i < 2; i++) *s_where[i] = (u32)pad_uncached();
    flush_data(); return s_ours = true;
}

static void give_back_buttons(void)
{
    if (!s_ours) return;
    for (int i = 0; i < 2; i++) *s_where[i] = PAD_VA;
    flush_data(); s_ours = false;
}

static void press(u32 keys)             // for a sixtieth of a second. The register has a 0 for each button held.
{
    static bool home; bool h = keys & HOME_KEY;
    if (h != home) { srvPublishToSubscriber(h ? 0x204 : 0x205, 0); home = h; }
    for (u64 until = svcGetSystemTick() + SYSCLOCK_ARM11 / 60; svcGetSystemTick() < until; svcSleepThread(1000000LL))
        if (s_ours) *pad_uncached() = PAD_REG & ~(keys & 0xFFF);
}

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
            note("--- exits found", s_exits); note("other exits", s_others);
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
        if (!on || !pp_next_keys(&keys)) { press(0); give_back_buttons(); pause_for(50); }
        else { if (!s_ours && keys & 0xFFF) take_buttons(); press(keys); }
    }
    press(0); give_back_buttons();
    bool back = !s_leave;
    if (sd) note("the game is exiting", 0);
    if (on) pp_stop();
    if (sd) { note("closed the network", 0); }
    if (back) {
        Result b = back_to_post();
        if ((u32)b == 0xC8A0CC04) {                      // the game is paused behind the HOME Menu, so go back to it first
            for (int i = 0; i < 15; i++) press(HOME_KEY);
            press(0); svcSleepThread(2500000000LL); b = back_to_post();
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
