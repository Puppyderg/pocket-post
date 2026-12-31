// Pocket Post inside any game: a Luma plugin that lets a paired PC see both screens.
// It only looks. It reads the picture the display hardware is showing and never touches the game's memory or buttons.
#include <3ds.h>
#include <stdio.h>
#include <string.h>

typedef struct { u32 magic, version, heap, heap_size, size, everywhere; vs32 *event, *reply; } Header;      // what Luma tells a plugin
#define HEADER ((Header *)0x07000000)
enum { WAITING = -1, FINE = 0, LEAVING = 4 };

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

// Luma waits for this before it takes the plugin's memory away, so the network has to be closed first.
static void leave(void)
{
    Handle port = 0; u32 *b = getThreadCommandBuffer();
    for (int i = 0; i < 50 && *HEADER->reply != WAITING; i++) svcSleepThread(10000000LL);
    *HEADER->reply = FINE;
    if (R_FAILED(svcConnectToPort(&port, "plg:ldr"))) return;
    b[0] = IPC_MakeHeader(9, 0, 0);
    if (R_SUCCEEDED(svcSendSyncRequest(port)) && R_SUCCEEDED((Result)b[1])) { Handle arbiter = b[3]; svcArbitrateAddress(arbiter, (u32)HEADER->reply, ARBITRATION_SIGNAL, 1, 0); svcCloseHandle(arbiter); }
    svcCloseHandle(port);
}

static bool leaving(void) { return HEADER->event && *HEADER->event == LEAVING; }
static bool pause_for(int ms) { for (; ms > 0 && !leaving(); ms -= 50) svcSleepThread(50000000LL); return !leaving(); }

static void run(void *x)
{
    bool on = false, sd = false; Result r; (void)x;
    __sync_init(); __system_initSyscalls();
    if (pause_for(3000)) {                              // let the game get going first
        if (R_SUCCEEDED(r = srvInit()) && R_SUCCEEDED(r = fsInit())) sd = R_SUCCEEDED(r = archiveMountSdmc());
        if (sd) {
            on = pp_start("A game with the Pocket Post plugin");
            note(on ? pp_soc_failed ? "running, network not opened" : "running" : "not running", r);
            if (on) pp_log("The game itself isn't changed. Only its screens can be seen.");
            if ((!on || pp_soc_failed) && pause_for(15000)) {
                bool a = pp_save_shot(0, "sdmc:/3ds/PocketPost-logs/plugin-top.bin"), b = pp_save_shot(1, "sdmc:/3ds/PocketPost-logs/plugin-bottom.bin");
                note("saved pictures", a << 4 | b);
            }
        }
    }
    while (pause_for(1000)) {}
    if (on) pp_stop();
    if (sd) archiveUnmountAll();
    leave();
    svcExitThread();
}

void begin(void)            // on the game's own first thread, before the game: do as little as possible
{
    Handle t; for (u32 *p = __bss_start__; p < __bss_end__; p++) *p = 0;
    fake_heap_start = (char *)HEADER->heap; fake_heap_end = fake_heap_start + HEADER->heap_size;
    if (R_SUCCEEDED(svcCreateThread(&t, run, 0, (u32 *)(s_stack + sizeof s_stack), 0x20, -2))) svcCloseHandle(t);
}

__asm__(".section .start, \"ax\"\n.arm\n.global _start\n_start:\n push {r0-r12, lr}\n mrs r4, cpsr\n mov r5, sp\n bic sp, sp, #7\n bl begin\n mov sp, r5\n msr cpsr_f, r4\n pop {r0-r12, lr}\n bx lr\n.text\n");
