// Pocket Post on the 3DS: start-up, buttons, drawing, and the console's title service.
#include "app.h"
#include <3ds.h>
#include <arpa/inet.h>
#include <citro2d.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

extern const u8 mascot_t3x[], scene_t3x[];
extern const u32 mascot_t3x_size, scene_t3x_size;
extern const u8 updater_cia[], plugin_bin[]; extern const u32 updater_cia_size, plugin_bin_size;

// ---------------------------------------------------------------- platform

static LightLock s_lock;
void pl_lock(void) { LightLock_Lock(&s_lock); }
void pl_unlock(void) { LightLock_Unlock(&s_lock); }
uint64_t pl_ms(void) { return svcGetSystemTick() * 1000 / SYSCLOCK_ARM11; }    // time since the 3DS started: it never jumps when the clock is changed
time_t pl_time(time_t *t) { return time(t); }
int64_t pl_clock(void) { return (int64_t)osGetTime() - 3155673600000LL; }
int32_t pl_clock_set(int64_t ms)        // the same three steps Luma's own time setting takes
{
    Result r = ptmSysmInit(); if (R_FAILED(r)) return r;
    if (R_SUCCEEDED(r = ptmSetsInit())) {
        if (R_SUCCEEDED(r = PTMSYSM_SetUserTime(ms))) r = PTMSETS_SetSystemTime(ms);
        ptmSetsExit();
    }
    ptmSysmExit();
    if (R_SUCCEEDED(r) && R_SUCCEEDED(r = cfguInit())) { r = CFG_UpdateConfigSavegame(); cfguExit(); }    // or it is forgotten if the 3DS loses power
    return R_FAILED(r) ? r : 0;
}
void pl_sleep(int ms) { svcSleepThread(ms * 1000000LL); }
void *pl_task(void (*run)(void *), void *arg) { return threadCreate(run, arg, 16 * 1024, 0x2F, -2, false); }
void pl_task_wait(void *t) { threadJoin(t, U64_MAX); threadFree(t); }
const char *pl_root(void) { return "sdmc:"; }
bool pl_random(void *out, size_t n) { return R_SUCCEEDED(PS_GenerateRandomBytes(out, n)); }

bool pl_net_ready(char ip[16])
{
    u32 wifi = 0; struct in_addr a;
    ip[0] = 0;
    if (R_FAILED(ACU_GetWifiStatus(&wifi)) || !wifi) return false;
    a.s_addr = gethostid();
    if (!a.s_addr || a.s_addr == htonl(INADDR_LOOPBACK) || a.s_addr == 0xFFFFFFFF) return false;
    snprintf(ip, 16, "%s", inet_ntoa(a));
    return true;
}

uint64_t pl_free_space(void)
{
    FS_ArchiveResource r;
    if (R_FAILED(FSUSER_GetSdmcArchiveResource(&r))) return 0;
    return (u64)r.freeClusters * r.clusterSize;
}

static u64 *s_ids; static u32 s_count;
int pl_title_count(void)
{
    u32 n = 0;
    free(s_ids); s_ids = NULL; s_count = 0;
    if (R_FAILED(AM_GetTitleCount(MEDIATYPE_SD, &n))) return -1;
    if (!n) return 0;
    if (!(s_ids = malloc(n * sizeof *s_ids)) || R_FAILED(AM_GetTitleList(&s_count, MEDIATYPE_SD, n, s_ids))) return -1;
    return s_count;
}

static void utf8(char *out, size_t n, const u16 *in, size_t units)
{
    u16 tmp[0x81]; memcpy(tmp, in, units * 2); tmp[units] = 0;
    ssize_t k = utf16_to_utf8((u8 *)out, tmp, n - 1);
    out[k < 0 || (size_t)k >= n ? 0 : k] = 0;
    for (char *c = out; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
}

static void read_brief(FS_MediaType media, uint64_t id, Title *t)
{
    AM_TitleInfo info;
    memset(t, 0, sizeof *t); t->id = id;
    if (R_SUCCEEDED(AM_GetTitleInfo(media, 1, &t->id, &info))) { t->size = info.size; t->version = info.version; }
}

static bool read_title(FS_MediaType media, uint64_t id, Title *t)
{
    static struct { u32 magic, version; struct { u16 brief[0x40], full[0x80], publisher[0x40]; } lang[16]; u8 rest[0x36C0 - 0x2008]; } smdh;     // read whole: the console checks its hash
    _Static_assert(sizeof smdh == 0x36C0, "icon size");
    Handle f; u32 got = 0;
    read_brief(media, id, t);
    AM_GetTitleProductCode(media, t->id, t->code); t->code[16] = 0;
    u32 where[4] = { (u32)t->id, (u32)(t->id >> 32), media, 0 };
    static const u32 icon[5] = { 0, 0, 2, 0x6E6F6369, 0 };     // the "icon" part of the title
    FS_Path ap = { PATH_BINARY, sizeof where, where }, fp = { PATH_BINARY, sizeof icon, icon };
    Result r = FSUSER_OpenFileDirectly(&f, ARCHIVE_SAVEDATA_AND_CONTENT, ap, fp, FS_OPEN_READ, 0);
    if (R_SUCCEEDED(r)) {
        r = FSFILE_Read(f, &got, 0, &smdh, sizeof smdh);
        if (R_SUCCEEDED(r) && (got != sizeof smdh || smdh.magic != 0x48444D53)) r = 1;      // read, but not an icon
        if (R_SUCCEEDED(r) && r != 1) {
            int l = smdh.lang[1].brief[0] ? 1 : 0;      // English, else Japanese
            utf8(t->name, sizeof t->name, smdh.lang[l].brief, 0x40);
            utf8(t->publisher, sizeof t->publisher, smdh.lang[l].publisher, 0x40);
        }
        FSFILE_Close(f);
    }
    t->name_error = r;
    return true;
}

bool pl_title_brief(int i, Title *t) { if (i < 0 || (u32)i >= s_count) return false; read_brief(MEDIATYPE_SD, s_ids[i], t); return true; }
bool pl_title(int i, Title *t) { return i >= 0 && (u32)i < s_count && read_title(MEDIATYPE_SD, s_ids[i], t); }

const uint8_t *pl_plugin(size_t *n) { *n = plugin_bin_size; return plugin_bin; }

int pl_loader(void)
{
    Handle h; if (R_FAILED(svcConnectToPort(&h, "plg:ldr"))) return -1;
    u32 *c = getThreadCommandBuffer(); c[0] = IPC_MakeHeader(2, 0, 0);
    Result r = svcSendSyncRequest(h); int on = R_FAILED(r) || R_FAILED((Result)c[1]) ? -1 : (c[2] & 0xFF) != 0;
    svcCloseHandle(h); return on;
}

int pl_card(Title *t)
{
    bool in = false; FS_CardType type; u64 id; u32 n = 0;
    if (R_FAILED(FSUSER_CardSlotIsInserted(&in)) || !in) return 0;
    if (R_FAILED(FSUSER_GetCardType(&type))) return -1;
    if (type != CARD_CTR) return 2;
    if (R_FAILED(AM_GetTitleList(&n, MEDIATYPE_GAME_CARD, 1, &id)) || !n) return -1;
    return read_title(MEDIATYPE_GAME_CARD, id, t) ? 1 : -1;
}

bool pl_title_installed(uint64_t id)
{
    AM_TitleInfo info;
    return R_SUCCEEDED(AM_GetTitleInfo(MEDIATYPE_SD, 1, &id, &info));
}

static Handle s_cia;
int32_t pl_install_begin(bool over) { return over ? AM_StartCiaInstallOverwrite(&s_cia, MEDIATYPE_SD) : AM_StartCiaInstall(MEDIATYPE_SD, &s_cia); }
int32_t pl_install_write(uint64_t at, const void *d, uint32_t n)
{
    u32 wrote = 0;
    Result r = FSFILE_Write(s_cia, &wrote, at, d, n, 0);
    return R_FAILED(r) ? r : wrote == n ? 0 : -1;
}
// The HOME Menu starts apps for us, and it can fail ("the SD card was removed") on one installed a moment ago.
// So a start waits until the newest install is this old.
#define SETTLE_MS 10000
static uint64_t s_installed_at;
int32_t pl_install_finish(void) { Result r = AM_FinishCiaInstall(s_cia); if (R_SUCCEEDED(r)) s_installed_at = pl_ms(); return r; }
static bool settled(void) { return !s_installed_at || pl_ms() - s_installed_at >= SETTLE_MS; }
void pl_install_cancel(void) { AM_CancelCIAInstall(s_cia); }

int32_t pl_uninstall(uint64_t id)
{
    Result r = AM_DeleteTitle(MEDIATYPE_SD, id);
    if (R_SUCCEEDED(r)) AM_DeleteTicket(id);        // a leftover ticket is harmless, so its result doesn't matter
    return R_FAILED(r) ? r : 0;
}

int32_t pl_install_updater(void)
{
    Result r = pl_install_begin(pl_title_installed(UPDATER_ID));
    if (R_FAILED(r)) return r;
    for (u32 at = 0; at < updater_cia_size && !r; at += 0x10000) r = pl_install_write(at, updater_cia + at, updater_cia_size - at < 0x10000 ? updater_cia_size - at : 0x10000);
    if (r) { pl_install_cancel(); return r; }
    r = pl_install_finish();
    return R_FAILED(r) ? r : 0;
}

// Most games' extra data goes by the middle of their title id. These use another game's.
static u32 extra_id(uint64_t id)
{
    switch ((u32)id) {
    case 0x00055E00: return 0x055D;                             // Pokemon Y
    case 0x0011C400: return 0x11C5;                             // Omega Ruby
    case 0x00175E00: return 0x1648;                             // Moon
    case 0x00179600: case 0x00179800: return 0x1794;            // Fire Emblem Fates
    case 0x00179700: case 0x0017A800: return 0x1795;
    case 0x0012DD00: case 0x0012DE00: return 0x12DC;            // Smash
    case 0x001B5100: return 0x1B50;                             // Ultra Moon
    }
    return (u32)id >> 8;
}

static u32 s_extra;     // whose extra data is open
bool pl_make_sized(const char *path, uint64_t size)
{
    FS_Archive a; const char *in = strchr(path, ':'); u32 where[3] = { MEDIATYPE_SD, 0, 0 }; u16 name[0x200];
    where[1] = s_extra;
    if (!in || R_FAILED(FSUSER_OpenArchive(&a, ARCHIVE_EXTDATA, (FS_Path){ PATH_BINARY, sizeof where, where }))) return false;
    ssize_t n = utf8_to_utf16(name, (const u8 *)in + 1, 0x1FF);
    Result r = -1;
    if (n > 0 && n < 0x1FF) { name[n] = 0; r = FSUSER_CreateFile(a, (FS_Path){ PATH_UTF16, (n + 1) * 2, name }, 0, size); }
    FSUSER_CloseArchive(a);
    return R_SUCCEEDED(r);
}

// The normal file service won't open Game Boy Advance saves, but the one beneath it will.
// Luma lends out a connection to it (its system call 0xB0, operation 0).
static Result __attribute__((naked, noinline)) borrow_service(u32 op, Handle *out, const char *name)
{
    (void)op; (void)out; (void)name;
    __asm__ volatile("svc 0xB0\n bx lr");
}

int32_t pl_gba_save(uint64_t id, const char *to, uint64_t *size)
{
    u32 where[4] = { (u32)id, (u32)(id >> 32), MEDIATYPE_SD, 1 }; static const u32 part[5] = { 1, 1, 3, 0, 0 };     // 3: the GBA save
    static u8 b[0x4000]; Handle pxi = 0; FSPXI_Archive a; FSPXI_File f; u64 at = 0; u32 got = 0;
    Result r = borrow_service(0, &pxi, "PxiFS0");
    if (R_FAILED(r)) return r;
    if (R_SUCCEEDED(r = FSPXI_OpenArchive(pxi, &a, ARCHIVE_SAVEDATA_AND_CONTENT, (FS_Path){ PATH_BINARY, sizeof where, where }))) {
        if (R_SUCCEEDED(r = FSPXI_OpenFile(pxi, &f, a, (FS_Path){ PATH_BINARY, sizeof part, part }, FS_OPEN_READ, 0))) {
            r = FSPXI_GetFileSize(pxi, f, size);
            if (R_SUCCEEDED(r) && (!*size || *size > 0x200000)) r = -1;
            FILE *out = R_SUCCEEDED(r) ? fopen(to, "wb") : NULL;
            if (!out && R_SUCCEEDED(r)) r = -1;
            while (R_SUCCEEDED(r) && at < *size) {
                u32 n = *size - at < sizeof b ? *size - at : sizeof b;
                r = FSPXI_ReadFile(pxi, f, &got, at, b, n);
                if (R_SUCCEEDED(r) && (got != n || fwrite(b, 1, n, out) != n)) r = -1;
                at += n;
            }
            if (out && fclose(out) && R_SUCCEEDED(r)) r = -1;
            FSPXI_CloseFile(pxi, f);
        }
        FSPXI_CloseArchive(pxi, a);
    }
    svcCloseHandle(pxi);
    return R_FAILED(r) ? r : 0;
}

int32_t pl_save_code;
SaveState pl_save_open(SaveKind kind, uint64_t id, char root[64])
{
    u32 where[3] = { kind == FROM_CARD ? MEDIATYPE_GAME_CARD : MEDIATYPE_SD, (u32)id, (u32)(id >> 32) };
    if (kind == FROM_EXTRA) { where[1] = s_extra = extra_id(id); where[2] = 0; }
    FS_Path p = { PATH_BINARY, sizeof where, where };
    Result r = archiveMount(kind == FROM_EXTRA ? ARCHIVE_EXTDATA : ARCHIVE_USER_SAVEDATA, p, "save");
    strcpy(root, "save:"); pl_save_code = r;
    if (R_SUCCEEDED(r)) return SAVE_OK;
    int d = R_DESCRIPTION(r);
    return (d >= 100 && d < 180) || d == 340 || d == 341 ? SAVE_NONE : SAVE_ERROR;      // not found, or never set up by the game (341 was checked against games never saved in)
}

bool pl_save_close(SaveKind kind, uint64_t id, bool keep)
{
    bool ok = true;
    if (keep && kind != FROM_EXTRA) {           // extra data is written straight away
        ok = R_SUCCEEDED(archiveCommitSaveData("save"));
        // Some games refuse a restored save until this counter is cleared. Most have none, so failing is fine.
        u64 in = ((u64)SECUREVALUE_SLOT_SD << 32) | ((u32)id & 0xFFFFFF00); u8 out;
        if (ok) FSUSER_ControlSecureSave(SECURESAVE_ACTION_DELETE, &in, 8, &out, 1);
    }
    archiveUnmount("save");
    return ok;
}

uint64_t pl_total_space(void)
{
    FS_ArchiveResource r;
    return R_FAILED(FSUSER_GetSdmcArchiveResource(&r)) ? 0 : (u64)r.totalClusters * r.clusterSize;
}

bool pl_memory(int part, uint64_t *free_, uint64_t *total)
{
    FS_ArchiveResource r;
    if (R_FAILED(FSUSER_GetArchiveResource(&r, part ? SYSTEM_MEDIATYPE_TWL_NAND : SYSTEM_MEDIATYPE_CTR_NAND))) return false;
    *free_ = (u64)r.freeClusters * r.clusterSize; *total = (u64)r.totalClusters * r.clusterSize;
    return true;
}

// What is installed in the 3DS's own memory: everything, and the DS titles among them (their ids have 8 in this place).
bool pl_memory_titles(int *n, uint64_t *size, int *ds_n, uint64_t *ds_size)
{
    u32 count = 0, got = 0; *n = *ds_n = 0; *size = *ds_size = 0;
    if (R_FAILED(AM_GetTitleCount(MEDIATYPE_NAND, &count)) || !count) return false;
    u64 *ids = malloc(count * sizeof *ids);
    bool ok = ids && R_SUCCEEDED(AM_GetTitleList(&got, MEDIATYPE_NAND, count, ids));
    for (u32 i = 0; ok && i < got; i++) {
        AM_TitleEntry t;
        if (R_FAILED(AM_GetTitleInfo(MEDIATYPE_NAND, 1, &ids[i], &t))) continue;
        ++*n; *size += t.size;
        if (ids[i] >> 32 & 0x8000) { ++*ds_n; *ds_size += t.size; }
    }
    free(ids);
    return ok;
}


void pl_battery(int *percent, bool *charging)
{
    u8 v = 0;
    *percent = -1; *charging = false;
    if (R_SUCCEEDED(mcuHwcInit())) { if (R_SUCCEEDED(MCUHWC_GetBatteryLevel(&v))) *percent = v; mcuHwcExit(); }
    if (R_SUCCEEDED(ptmuInit())) {
        if (*percent < 0 && R_SUCCEEDED(PTMU_GetBatteryLevel(&v))) *percent = v * 20;
        if (R_SUCCEEDED(PTMU_GetBatteryChargeState(&v))) *charging = v;
        ptmuExit();
    }
}

// ---------------------------------------------------------------- drawing

static C2D_SpriteSheet s_mascot, s_scene; static C2D_TextBuf s_text;
static u32 colour(uint32_t c) { return C2D_Color32(c >> 24, c >> 16, c >> 8, c); }
void gfx_rect(float x, float y, float w, float h, uint32_t c) { C2D_DrawRectSolid(x, y, 0, w, h, colour(c)); }
void gfx_sprite(int id, float x, float y, float s) { C2D_DrawImageAt(C2D_SpriteSheetGetImage(s_mascot, id), x, y, 0, NULL, s, s); }
void gfx_scene(int f) { C2D_DrawImageAt(C2D_SpriteSheetGetImage(s_scene, f), 0, 0, 0, NULL, 2, 2); }
void gfx_text(const char *s, float x, float y, float scale, uint32_t c, int align, float max_w)
{
    C2D_Text t; float w, sx = scale;
    if (!C2D_TextParse(&t, s_text, s)) return;
    C2D_TextOptimize(&t); C2D_TextGetDimensions(&t, scale, scale, &w, NULL);
    if (max_w > 0 && w > max_w) { sx *= max_w / w; w = max_w; }
    x -= align == AL_CENTER ? w / 2 : align == AL_RIGHT ? w : 0;
    C2D_DrawText(&t, C2D_WithColor, (int)x, (int)y, 0, sx, scale, colour(c));
}

static C2D_SpriteSheet sheet(const void *d, size_t n)
{
    C2D_SpriteSheet s = C2D_SpriteSheetLoadFromMem(d, n);
    if (s) C3D_TexSetFilter(C2D_SpriteSheetGetImage(s, 0).tex, GPU_NEAREST, GPU_NEAREST);
    return s;
}

// ---------------------------------------------------------------- main

static void stop(const char *what, Result r)
{
    consoleInit(GFX_BOTTOM, NULL);
    printf("\n Pocket Post couldn't start.\n\n %s\n Error %08lX\n\n Press START to close.", what, (unsigned long)r);
    while (aptMainLoop()) { hidScanInput(); if (hidKeysDown() & KEY_START) break; gspWaitForVBlank(); }
}

static void net_thread(void *arg) { (void)arg; server_run(); }

static void game_keys(u32 k, touchPosition t)
{
    u32 again = hidKeysDownRepeat(); int n = g.ngames, p = g.pick;
    if (k & KEY_B) { g.games_open = false; return; }
    if (!g.games_ready || !n) return;
    if (again & KEY_UP) p = (p + n - 1) % n;
    if (again & KEY_DOWN) p = (p + 1) % n;
    if ((again & KEY_RIGHT) && p / GAME_ROWS < (n - 1) / GAME_ROWS) p = p + GAME_ROWS < n ? p + GAME_ROWS : n - 1;
    if ((again & KEY_LEFT) && p >= GAME_ROWS) p -= GAME_ROWS;
    bool flip = k & KEY_A;
    if ((k & KEY_TOUCH) && t.py >= 42 && t.py < 42 + GAME_ROWS * 27) { int i = p / GAME_ROWS * GAME_ROWS + (t.py - 42) / 27; if (i < n) { p = i; flip = true; } }
    g.pick = p;
    pl_lock(); if (flip && !g.want_flip) g.want_flip = g.games[p].id; pl_unlock();
}

static void keys(void)
{
    hidScanInput();
    u32 k = hidKeysDown(), held = hidKeysHeld(); touchPosition t = {0};
    if (k & KEY_TOUCH) hidTouchRead(&t);
    if (k && ui_opening(pl_ms())) { g.opened = 0; return; }        // any button skips the start animation, and does nothing else
    g.more = held & KEY_L;
    bool asking = g.ask == ASK_WAITING, row = t.py >= 84 && t.py < 114;
    if (asking) {
        bool yes = (k & KEY_A) || (row && t.px >= 24 && t.px < 154), no = (k & KEY_B) || (row && t.px >= 166 && t.px < 296);
        pl_lock();
        if (g.ask == ASK_WAITING && (yes || no)) g.ask = yes && !no ? ASK_YES : ASK_NO;
        pl_unlock();
    } else if (g.job != JOB_NONE) {
        if (k & KEY_B) g.cancel = true;
        bool seal = (k & KEY_TOUCH) && t.px >= 256 && t.px < 308 && t.py >= 60 && t.py < 112;
        if (((k & KEY_X) || seal) && g.can_pause) g.pause = !g.pause;
    } else if (ui_switches()) {
        int p = g.switch_pick; bool flip = k & KEY_A;
        if (k & (KEY_B | KEY_SELECT)) { g.switches_open = false; return; }
        if (k & KEY_UP) p = (p + SW_COUNT - 1) % SW_COUNT;
        if (k & KEY_DOWN) p = (p + 1) % SW_COUNT;
        if ((k & KEY_TOUCH) && t.py >= 38 && t.py < 38 + SW_COUNT * 68) { p = (t.py - 38) / 68; flip = true; }
        g.switch_pick = p;
        if (flip) { pl_lock(); g.allow[p] = !g.allow[p]; pl_unlock(); }
    } else if (ui_games()) {
        game_keys(k, t);
    } else {
        if (g.message[0] && (k & (KEY_A | KEY_TOUCH))) { pl_lock(); g.message[0] = 0; pl_unlock(); }
        if (ui_offer(pl_ms())) {
            bool low = (k & KEY_TOUCH) && t.py >= 160 && t.py < 196;
            if ((k & KEY_A) || (low && t.px >= 20 && t.px < 154)) { g.want_update = true; return; }
            if ((k & KEY_B) || (low && t.px >= 166 && t.px < 300)) { g.want_skip = true; return; }
        }
        if (k & KEY_START) g.quit = true;
        if (k & KEY_SELECT) { g.switches_open = true; return; }
        if (k & KEY_X) g.want_new_code = true;
        if ((k & KEY_Y) && (held & KEY_L)) g.want_forget = true;
        else if ((k & KEY_Y) && !g.message[0]) { g.games_ready = false; g.want_games = true; g.games_open = true; }
    }
}

int main(void)
{
    Result r; u32 *soc = memalign(0x1000, 0x100000); Thread net = NULL, upd = NULL;
    LightLock_Init(&s_lock);
    osSetSpeedupEnable(true);
    gfxInitDefault();
    if (R_FAILED(r = amInit())) { stop("The title service is not available.\n Is this running under custom firmware?", r); goto end_gfx; }
    if (R_FAILED(r = acInit())) { stop("The Wi-Fi service is not available.", r); goto end_am; }
    if (R_FAILED(r = psInit())) { stop("The random number service is missing.", r); goto end_ac; }
    if (!soc || R_FAILED(r = socInit(soc, 0x100000))) { stop("The network could not start.", soc ? r : -1); goto end_ps; }

    gfxSet3D(true);
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE); C2D_Init(C2D_DEFAULT_MAX_OBJECTS); C2D_Prepare();
    C3D_RenderTarget *left = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT), *right = C2D_CreateScreenTarget(GFX_TOP, GFX_RIGHT), *low = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    s_text = C2D_TextBufNew(2048);
    s_mascot = sheet(mascot_t3x, mascot_t3x_size); s_scene = sheet(scene_t3x, scene_t3x_size);
    s32 prio = 0x30; svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    if (s_mascot && s_scene && s_text) {
        net = threadCreate(net_thread, NULL, 64 * 1024, prio, 2, false);       // the New 3DS has a spare core
        if (!net) net = threadCreate(net_thread, NULL, 64 * 1024, prio + 1, -2, false);
    }

    if (net && pl_title_installed(UPDATER_ID)) { pl_uninstall(UPDATER_ID); remove("sdmc:" APP_DIR "/update.cia"); }     // we are back, so its job is done

    if (net) upd = threadCreate(updates_run, NULL, 64 * 1024, prio + 2, -2, false);      // below the screens, so it never makes them stutter

    bool held = false;
    g.opened = pl_ms();
    while (net && aptMainLoop() && !g.quit && !(g.launch && settled())) {
        keys();
        bool busy = g.job != JOB_NONE;
        if (busy != held) { aptSetSleepAllowed(!busy); aptSetHomeAllowed(!busy); held = busy; }    // a lid close or HOME would break a transfer
        uint64_t now = pl_ms(); float depth = osGet3DSliderState();
        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C2D_TextBufClear(s_text);
        C2D_TargetClear(left, 0xFF000000); C2D_SceneBegin(left); ui_top(now, depth);
        if (depth > 0) { C2D_TargetClear(right, 0xFF000000); C2D_SceneBegin(right); ui_top(now, -depth); }
        C2D_TargetClear(low, 0xFF000000); C2D_SceneBegin(low); ui_bottom(now);
        C3D_FrameEnd(0);
    }
    g.quit = true;
    // Looking up an address can't be called off. Closing mustn't wait for it, so whoever is still busy ends with the app.
    bool done = (!upd || threadJoin(upd, 2000000000LL) == 0) & (!net || threadJoin(net, 3000000000LL) == 0);
    if (done) { if (upd) threadFree(upd); if (net) threadFree(net); }
    aptSetSleepAllowed(true); aptSetHomeAllowed(true);
    if (g.launch) aptSetChainloader(g.launch, MEDIATYPE_SD);
    if (s_mascot) C2D_SpriteSheetFree(s_mascot);
    if (s_scene) C2D_SpriteSheetFree(s_scene);
    C2D_Fini(); C3D_Fini();
    if (!done) { gfxExit(); return 0; }     // it may still be using the network, so that stays as it is
    socExit();
end_ps: psExit();
end_ac: acExit();
end_am: amExit();
end_gfx: gfxExit();
    free(soc);
    return 0;
}
