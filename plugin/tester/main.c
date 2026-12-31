// Input Test: shows exactly what the controls report, and writes each change to the SD card. For checking the screen plugin.
#include <3ds.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    gfxInitDefault(); consoleInit(GFX_TOP, NULL); irrstInit();
    FILE *f = fopen("sdmc:/3ds/PocketPost-logs/input-test.txt", "w"); char last[128] = "", now[128]; int frame = 0;
    while (aptMainLoop()) {
        circlePosition c, s; touchPosition t; hidScanInput(); irrstScanInput();
        u32 keys = hidKeysHeld() & 0xFFF, more = irrstKeysHeld() & (KEY_ZL | KEY_ZR);
        hidCircleRead(&c); irrstCstickRead(&s); hidTouchRead(&t); frame++;
        #define REST(v) ((v) > -12 && (v) < 12 ? 0 : (v))             // a resting stick is rarely exactly 0
        snprintf(now, sizeof now, "keys %03lX  zl/zr %04lX  circle %4d %4d  cstick %4d %4d  touch %3d %3d", keys, more, REST(c.dx), REST(c.dy), REST(s.dx), REST(s.dy), t.px, t.py);
        if (strcmp(now, last)) { printf("%s\n", now); if (f) fprintf(f, "%6d  %s\n", frame, now), fflush(f); strcpy(last, now); }
        gfxFlushBuffers(); gfxSwapBuffers(); gspWaitForVBlank();
    }
    if (f) fclose(f);
    irrstExit(); gfxExit(); return 0;
}
