// Pocket Post Updater: an app can't replace itself while it runs, so Pocket Post starts this,
// which installs the version waiting on the SD card and starts Pocket Post again.
// Pocket Post removes it afterwards.
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>

#define POST_ID 0x000400000F3C3000ULL
#define FILE_ "sdmc:/3ds/PocketPost/update.cia"
#define CHUNK (256 * 1024)

static Result put(FILE *f, long size, bool over, void *buf)
{
    Handle h; u32 wrote; long at = 0; Result r;
    rewind(f);
    if (R_FAILED(r = over ? AM_StartCiaInstallOverwrite(&h, MEDIATYPE_SD) : AM_StartCiaInstall(MEDIATYPE_SD, &h))) return r;
    while (at < size) {
        size_t n = fread(buf, 1, CHUNK, f);
        r = n ? FSFILE_Write(h, &wrote, at, buf, n, 0) : -1;
        if (R_SUCCEEDED(r) && wrote != n) r = -1;
        if (R_FAILED(r)) { AM_CancelCIAInstall(h); return r; }
        at += n;
        printf("\x1b[8;4HWrapping the new version: %3ld%%", at * 100 / size);
        gfxFlushBuffers();
    }
    return AM_FinishCiaInstall(h);
}

static Result update(void)
{
    FILE *f = fopen(FILE_, "rb"); void *buf = malloc(CHUNK); Result r = -1;
    if (f && buf) {
        fseek(f, 0, SEEK_END); long size = ftell(f);
        r = put(f, size, true, buf);
        if (r == (Result)0xC8E083FC) {      // "already exists": it won't overwrite, so the old one has to go first. Any other error leaves it alone
            AM_DeleteTitle(MEDIATYPE_SD, POST_ID);
            r = put(f, size, false, buf);
        }
    }
    if (f) fclose(f);
    free(buf);
    return r;
}

int main(void)
{
    gfxInitDefault(); consoleInit(GFX_TOP, NULL);
    printf("\x1b[4;4HPocket Post is being updated.\x1b[6;4HPlease leave the 3DS open.");
    aptSetHomeAllowed(false); aptSetSleepAllowed(false);
    Result r = amInit(); bool am = R_SUCCEEDED(r);
    while (aptMainLoop()) {
        if (am) r = update();
        if (R_SUCCEEDED(r)) {
            // The HOME Menu can fail to start an app installed a moment ago, so give it time to settle
            remove(FILE_); consoleClear();
            for (int left = 10 * 60; left > 0 && aptMainLoop(); left--) { printf("\x1b[4;4HUpdated! Starting Pocket Post in %2d...", (left + 59) / 60); gspWaitForVBlank(); }
            aptSetChainloader(POST_ID, MEDIATYPE_SD); break;
        }
        consoleClear(); aptSetHomeAllowed(true);
        printf("\x1b[4;4HThe update didn't work (error %08lX).\x1b[6;4HA      try again\x1b[7;4HSTART  close\n\n", (unsigned long)r);
        printf("   If Pocket Post is gone, install this with FBI:\n   /3ds/PocketPost/update.cia\n");
        u32 k = 0;
        while (aptMainLoop() && !k) { hidScanInput(); k = hidKeysDown() & (KEY_A | KEY_START); gspWaitForVBlank(); }
        if (!(k & KEY_A)) break;
        consoleClear(); aptSetHomeAllowed(false);
    }
    aptSetHomeAllowed(true); aptSetSleepAllowed(true);
    if (am) amExit();
    gfxExit();
    return 0;
}
