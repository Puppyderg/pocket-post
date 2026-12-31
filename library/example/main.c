// Parcel Test: the smallest game that uses the Pocket Post helper. Move the parcel with the
// Circle Pad, the D-Pad or the stylus; A changes its colour, X makes slow frames, START closes.
#include <3ds.h>
#include <citro2d.h>
#include "../pocketpost.h"

int main(void)
{
    gfxInitDefault();
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE); C2D_Init(C2D_DEFAULT_MAX_OBJECTS); C2D_Prepare();
    C3D_RenderTarget *top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT), *low = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    bool post = pp_start("Parcel Test");
    float x = 180, y = 100; int colour = 0, slow = 0;
    static const u32 paint[4] = { 0xFF4C8CD9, 0xFF5AB46E, 0xFFB46E5A, 0xFF9650C8 };     // ABGR
    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown(), held = hidKeysHeld(); circlePosition c; touchPosition t;
        if (down & KEY_START) break;
        if (down & KEY_A) { colour = (colour + 1) & 3; pp_log("Colour is now %d", colour); }
        if (down & KEY_X) { slow = 30; pp_log("Thirty slow frames"); }
        if (slow) { slow--; svcSleepThread(40000000LL); }
        hidCircleRead(&c);
        if (c.dx * c.dx + c.dy * c.dy > 400) { x += c.dx / 50.0f; y -= c.dy / 50.0f; }      // a resting stick is rarely exactly 0
        if (held & KEY_DRIGHT) x += 2;
        if (held & KEY_DLEFT) x -= 2;
        if (held & KEY_DDOWN) y += 2;
        if (held & KEY_DUP) y -= 2;
        if (held & KEY_TOUCH) { hidTouchRead(&t); x = t.px + 20; y = t.py - 20; }
        x = x < 0 ? 0 : x > 360 ? 360 : x; y = y < 0 ? 0 : y > 200 ? 200 : y;
        pp_value("x", x); pp_value("y", y);
        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C2D_TargetClear(top, 0xFFE8D8C0); C2D_SceneBegin(top);
        C2D_DrawRectSolid(0, 215, 0, 400, 25, 0xFF6EA078);
        C2D_DrawRectSolid(x, y, 0, 40, 40, paint[colour]);
        C2D_DrawRectSolid(x + 16, y, 0, 8, 40, 0xFFF0F0F0); C2D_DrawRectSolid(x, y + 16, 0, 40, 8, 0xFFF0F0F0);
        C2D_TargetClear(low, 0xFF403028); C2D_SceneBegin(low);
        C2D_DrawRectSolid(140, 100, 0, 40, 40, post ? 0xFF60C060 : 0xFF6060C0);        // green: ready for the PC
        C3D_FrameEnd(0);
    }
    pp_stop();
    C2D_Fini(); C3D_Fini(); gfxExit();
    return 0;
}
