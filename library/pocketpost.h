// Pocket Post helper for your own 3DS homebrew: lets a paired PC read your game's log, measure
// its speed, take pictures, press buttons, set the 3D depth and close it, then reopens Pocket Post for the next build.
//
//   #include <3ds.h>
//   #include "pocketpost.h"          after 3ds.h, in every file that reads buttons or calls aptMainLoop
//
//   pp_start("My Game");             after gfxInitDefault
//   while (aptMainLoop()) { ... }    as before, once per frame
//   pp_stop();                       before gfxExit
//
// Compile with -DPOCKETPOST for test builds. Without it all of this turns into nothing,
// so the copy you give to players has no network code in it.
#pragma once
#include <3ds.h>

#ifdef POCKETPOST
#ifdef __cplusplus
extern "C" {
#endif

bool pp_start(const char *name);        // false if there is no network or no paired PC; the game runs either way
void pp_stop(void);
void pp_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));      // from any thread
void pp_value(const char *name, double value);      // a number to watch, such as things on screen (up to 16)

bool pp_aptMainLoop(void);
void pp_hidScanInput(void);
u32 pp_hidKeysHeld(void), pp_hidKeysDown(void), pp_hidKeysUp(void), pp_hidKeysDownRepeat(void);
void pp_hidTouchRead(touchPosition *p);
void pp_hidCircleRead(circlePosition *p);
void pp_hidCstickRead(circlePosition *p);       // New 3DS, after irrstInit
float pp_osGet3DSliderState(void);      // the 3D slider, or the depth a paired PC has set for a while; moving the real slider takes it back

#ifdef __cplusplus
}
#endif
#ifndef PP_INSIDE
#define aptMainLoop pp_aptMainLoop
#define hidScanInput pp_hidScanInput
#define hidKeysHeld pp_hidKeysHeld
#define hidKeysDown pp_hidKeysDown
#define hidKeysUp pp_hidKeysUp
#define hidKeysDownRepeat pp_hidKeysDownRepeat
#define hidTouchRead pp_hidTouchRead
#define hidCircleRead pp_hidCircleRead
#undef hidCstickRead
#define hidCstickRead pp_hidCstickRead
#define osGet3DSliderState pp_osGet3DSliderState
#endif

#else
static inline bool pp_start(const char *name) { (void)name; return false; }
#define pp_stop() ((void)0)
#define pp_log(...) ((void)0)
#define pp_value(name, value) ((void)(value))
#endif
