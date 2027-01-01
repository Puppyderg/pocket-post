// A pretend game with the real helper library in it. usage: host_game <title id>   (in the pretend console's folder)
#include "../library/pocketpost.h"
#include <winsock2.h>
#include <windows.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef aptMainLoop
#undef hidScanInput
#undef hidKeysHeld
#undef hidKeysDown
#undef hidKeysUp
#undef hidKeysDownRepeat
#undef hidTouchRead
#undef hidCircleRead
#undef osGet3DSliderState

u8 fake_linear[1 << 20]; static u64 s_id; static CRITICAL_SECTION s_cs;
void LightLock_Lock(LightLock *l) { (void)l; EnterCriticalSection(&s_cs); }
void LightLock_Unlock(LightLock *l) { (void)l; LeaveCriticalSection(&s_cs); }
u64 osGetTime(void) { return GetTickCount64(); }
u64 svcGetSystemTick(void) { LARGE_INTEGER f, n; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&n); return n.QuadPart * 1000000 / f.QuadPart; }
void svcSleepThread(s64 ns) { Sleep(ns / 1000000); }
Result svcGetThreadPriority(s32 *p, u32 h) { (void)h; *p = 0x30; return 0; }
typedef struct { void (*f)(void *); void *a; } Job;
static unsigned __stdcall go(void *x) { Job j = *(Job *)x; free(x); j.f(j.a); return 0; }
Thread threadCreate(void (*f)(void *), void *a, size_t s, int p, int c, bool d) { (void)s; (void)p; (void)c; (void)d; Job *j = malloc(sizeof *j); j->f = f; j->a = a; return (Thread)_beginthreadex(NULL, 0, go, j, 0, NULL); }
Result threadJoin(Thread t, u64 w) { (void)w; WaitForSingleObject(t, INFINITE); return 0; }
void threadFree(Thread t) { CloseHandle(t); }
bool aptMainLoop(void) { return true; }
bool aptShouldClose(void) { return false; }
void aptSetChainloader(u64 id, u8 m) { (void)m; if (id != 0x000400000F3C3000ULL) exit(3); }
Result APT_GetProgramID(u64 *id) { *id = s_id; return 0; }
Result socInit(void *b, u32 n) { (void)b; (void)n; WSADATA w; return WSAStartup(MAKEWORD(2, 2), &w) ? -1 : 0; }
Result socExit(void) { WSACleanup(); return 0; }
Result GSPGPU_InvalidateDataCache(const void *p, u32 n) { (void)p; (void)n; return 0; }
Result GSPGPU_ReadHWRegs(u32 at, u32 *d, u8 n)
{
    bool low = at >= 0x400500; u32 base = low ? 0x20000000 + 400 * 720 : 0x20000000; (void)n;
    switch (at & 0xFF) { case 0x68: case 0x94: d[0] = 0; d[1] = base; break; case 0x70: *d = low ? 2 : 1; break; case 0x78: *d = 1; break; case 0x90: *d = low ? 480 : 720; break; default: return -1; }
    return 0;
}
u32 osConvertVirtToPhys(const void *p) { (void)p; return 0x20000000; }
u32 linearSpaceFree(void) { return 1000000; } u32 vramSpaceFree(void) { return 2000000; } u32 envGetHeapSize(void) { return 3000000; }
void hidScanInput(void) {} u32 hidKeysHeld(void) { return 0; } u32 hidKeysDown(void) { return 0; } u32 hidKeysUp(void) { return 0; } u32 hidKeysDownRepeat(void) { return 0; }
void hidTouchRead(touchPosition *p) { p->px = p->py = 0; } void hidCircleRead(circlePosition *p) { p->dx = p->dy = 0; } void irrstCstickRead(circlePosition *p) { p->dx = p->dy = 0; }
float osGet3DSliderState(void) { float v = 0; FILE *f = fopen("slider.txt", "r"); if (f) { if (fscanf(f, "%f", &v) != 1) v = 0; fclose(f); } return v; }     // the pretend slider: a number in a file
struct mallinfo mallinfo(void) { return (struct mallinfo){ 12345 }; }
void *memalign(size_t a, size_t n) { (void)a; return malloc(n); }

int main(int c, char **v)
{
    if (c < 2) return 2;
    s_id = strtoull(v[1], NULL, 16); InitializeCriticalSection(&s_cs); timeBeginPeriod(1);
    if (!pp_start("Pretend \"Game\"")) return 4;
    int x = 180, colour = 0, reads3d = GetFileAttributesA("no-3d") == INVALID_FILE_ATTRIBUTES; float depth = -1;
    while (pp_aptMainLoop()) {
        pp_hidScanInput(); touchPosition t;
        if (pp_hidKeysDown() & KEY_A) pp_log("colour %d", ++colour);
        if (pp_hidKeysDown() & KEY_TOUCH) { pp_hidTouchRead(&t); pp_log("touched %d %d", t.px, t.py); }
        circlePosition s; pp_hidCstickRead(&s);
        if (pp_hidKeysDown() & KEY_CSTICK_LEFT) pp_log("stick %d %d", s.dx, s.dy);
        if (pp_hidKeysHeld() & KEY_DRIGHT) x++;
        if (pp_hidKeysHeld() & KEY_DLEFT) x--;
        if (pp_hidKeysHeld() & KEY_Y) { pp_log("frozen"); while (GetFileAttributesA("unstick") == INVALID_FILE_ATTRIBUTES) Sleep(20); }
        if (reads3d) { float d = pp_osGet3DSliderState(); if (d != depth) pp_log("depth %.2f", depth = d); }
        pp_value("speed", 2);
        for (int i = 0; i < 400; i++) for (int j = 0; j < 240; j++) {      // B G R, bottom to top, column by column
            bool in = i >= x && i < x + 40 && j >= 120 && j < 160; u8 *p = fake_linear + i * 720 + j * 3;
            p[0] = in ? 10 : 3; p[1] = in ? 40 : 2; p[2] = in ? 200 : 1;
        }
        for (int i = 0; i < 320; i++) for (int j = 0; j < 240; j++) ((u16 *)(fake_linear + 400 * 720 + i * 480))[j] = j > 120 ? 0xF800 : 0x001F;
        Sleep(15);
    }
    pp_stop(); return 0;
}
