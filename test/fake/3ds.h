// Just enough of libctru for library/pocketpost.c to run on a PC. See test/host_game.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int32_t s32; typedef int64_t s64;
typedef int32_t Result; typedef int32_t LightLock; typedef void *Thread;
typedef struct { u16 px, py; } touchPosition; typedef struct { int16_t dx, dy; } circlePosition;
#define R_FAILED(r) ((r) < 0)
#define R_SUCCEEDED(r) ((r) >= 0)
#define CPU_TICKS_PER_MSEC 1000.0
#define CPU_TICKS_PER_USEC 1.0
#define U64_MAX UINT64_MAX
#define MEDIATYPE_SD 1
#define CUR_THREAD_HANDLE 0
enum { KEY_A = 1, KEY_START = 8, KEY_DRIGHT = 16, KEY_DLEFT = 32, KEY_X = 1024, KEY_Y = 2048, KEY_TOUCH = 1 << 20 };
#define KEY_CSTICK_RIGHT (1u << 24)
#define KEY_CSTICK_LEFT (1u << 25)
#define KEY_CSTICK_UP (1u << 26)
#define KEY_CSTICK_DOWN (1u << 27)
#define KEY_CPAD_RIGHT (1u << 28)
#define KEY_CPAD_LEFT (1u << 29)
#define KEY_CPAD_UP (1u << 30)
#define KEY_CPAD_DOWN (1u << 31)
void LightLock_Lock(LightLock *l), LightLock_Unlock(LightLock *l);
u64 svcGetSystemTick(void), osGetTime(void);
float osGet3DSliderState(void);
void svcSleepThread(s64 ns);
Result svcGetThreadPriority(s32 *p, u32 h);
Thread threadCreate(void (*f)(void *), void *a, size_t stack, int prio, int core, bool detached);
Result threadJoin(Thread t, u64 wait); void threadFree(Thread t);
bool aptMainLoop(void), aptShouldClose(void);
void aptSetChainloader(u64 id, u8 media);
Result APT_GetProgramID(u64 *id);
Result socInit(void *b, u32 n), socExit(void);
Result GSPGPU_ReadHWRegs(u32 at, u32 *d, u8 n), GSPGPU_InvalidateDataCache(const void *p, u32 n);
u32 osConvertVirtToPhys(const void *p), linearSpaceFree(void), vramSpaceFree(void), envGetHeapSize(void);
void hidScanInput(void), hidTouchRead(touchPosition *p), hidCircleRead(circlePosition *p), irrstCstickRead(circlePosition *p);
u32 hidKeysHeld(void), hidKeysDown(void), hidKeysUp(void), hidKeysDownRepeat(void);
struct mallinfo { size_t uordblks; }; struct mallinfo mallinfo(void); void *memalign(size_t a, size_t n);
