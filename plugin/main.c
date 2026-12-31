// Pocket Post inside any game: a Luma plugin that lets a paired PC see both screens.
// It only looks. It reads the picture the display hardware is showing.
// The one thing it changes in the running game (never on the card) is where it exits: the network has to be closed before that.
// A game whose exit can't be found is left alone, without a network.
#include <3ds.h>
#include <stdio.h>
#include <string.h>

typedef struct { u32 magic, version, heap, heap_size, size; } Header;      // what Luma tells a plugin
#define HEADER ((Header *)0x07000000)

bool pp_start(const char *name); void pp_stop(void); void pp_log(const char *fmt, ...); bool pp_save_shot(int which, const char *path);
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
            if (first && c[0] == 0xEF000003) c[0] = 0xEA000000 | ((u32)(first - c - 2) & 0x00FFFFFF);
        }
    __asm__ volatile("svc 0x92\n svc 0x94" ::: "r0", "r1", "r2", "r3", "r12", "lr", "memory", "cc");     // Luma's: flush data, forget old instructions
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
            if (on) pp_log("The game itself isn't changed. Only its screens can be seen.");
            if ((!on || pp_soc_failed) && pause_for(15000)) {
                bool a = pp_save_shot(0, "sdmc:/3ds/PocketPost-logs/plugin-top.bin"), b = pp_save_shot(1, "sdmc:/3ds/PocketPost-logs/plugin-bottom.bin");
                note("saved pictures", a << 4 | b);
            }
        }
    }
    while (pause_for(1000)) {}
    if (sd) note("the game is exiting", 0);
    if (on) pp_stop();
    if (sd) { note("closed the network", 0); archiveUnmountAll(); }
    s_gone = true;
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
