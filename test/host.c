// Pocket Post's real server and screens on a PC, with a pretend console underneath.
//   host serve <folder>     the server; <folder>/sd is the SD card, <folder>/titles and /saves the installed titles
//   host unit               path, title and CIA rules
//   host ui <scene> <ms>    draws both screens as ImageMagick commands
#include <stdlib.h>
int test_port(void) { const char *p = getenv("POCKETPOST_PORT"); return p ? atoi(p) : 4950; }     // so both halves of the tests can run at once
#include "../3ds/source/app.h"
#include <winsock2.h>
#include <windows.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>

BOOLEAN NTAPI SystemFunction036(PVOID, ULONG);      // RtlGenRandom
static CRITICAL_SECTION s_cs; static char s_dir[400], s_root[440]; static uint64_t s_clock;
void pl_lock(void) { EnterCriticalSection(&s_cs); }
void pl_unlock(void) { LeaveCriticalSection(&s_cs); }
uint64_t pl_ms(void) { return s_clock ? s_clock : GetTickCount64() + 100000; }
static long s_days;
static bool flag(const char *n);
static int64_t s_clock_off;      // how far the pretend 3DS's date is from this PC's
int64_t pl_clock(void) { return (int64_t)time(NULL) * 1000 - 946684800000LL + s_clock_off; }
int32_t pl_clock_set(int64_t ms) { if (flag("clock-stuck")) return 0xC8804478; s_clock_off += ms - pl_clock(); return 0; }
time_t pl_time(time_t *t) { time_t n = time(NULL) + s_days * 86400; if (t) *t = n; return n; }
void pl_sleep(int ms) { Sleep(ms); }
bool pl_random(void *o, size_t n) { return SystemFunction036(o, n); }
const char *pl_root(void) { return s_root; }
bool pl_net_ready(char ip[16]) { strcpy(ip, "127.0.0.1"); return true; }
static bool flag(const char *n);
int pl_loader(void) { return flag("no-loader") ? 0 : 1; }
const uint8_t *pl_plugin(size_t *n) { static const uint8_t d[5000] = "the screen plugin"; *n = sizeof d; return d; }
static bool flag(const char *n) { char p[460]; struct stat s; snprintf(p, sizeof p, "%s/%s", s_dir, n); return !stat(p, &s); }
uint64_t pl_free_space(void) { return flag("full") ? 1000 : 8000000000ULL; }
uint64_t pl_total_space(void) { return 32000000000ULL; }
bool pl_memory(int part, uint64_t *f, uint64_t *t) { *f = part ? 90000000 : 400000000; *t = part ? 140000000 : 900000000; return true; }
bool pl_memory_titles(int *n, uint64_t *s, int *dn, uint64_t *ds) { *n = 120; *s = 450000000; *dn = 9; *ds = 30000000; return true; }
void pl_battery(int *p, bool *c) { *p = 84; *c = true; }

static uint64_t s_ids[64]; static int s_n;
int pl_title_count(void)
{
    char p[460]; snprintf(p, sizeof p, "%s/titles", s_dir); s_n = 0;
    DIR *d = opendir(p); if (!d) return -1;
    for (struct dirent *e; (e = readdir(d)) && s_n < 64; ) if (e->d_name[0] != '.') s_ids[s_n++] = strtoull(e->d_name, NULL, 16);
    closedir(d); return s_n;
}
bool pl_title_brief(int i, Title *t) { memset(t, 0, sizeof *t); t->id = s_ids[i]; t->size = 5000000; t->version = flag("newer-titles") ? 1056 : 1040; return true; }
bool pl_title(int i, Title *t) { pl_title_brief(i, t); strcpy(t->name, flag("new-names") ? "Renamed" : "Caf\xC3\xA9 \"Test\""); strcpy(t->publisher, "Someone"); strcpy(t->code, "CTR-P-TEST"); return true; }
bool pl_title_installed(uint64_t id) { char n[40]; snprintf(n, sizeof n, "titles/%016llx", (unsigned long long)id); return flag(n); }

typedef struct { void (*run)(void *); void *arg; } Job;
static unsigned __stdcall run_job(void *x) { Job j = *(Job *)x; free(x); j.run(j.arg); return 0; }
void *pl_task(void (*run)(void *), void *arg) { if (flag("no-threads")) return NULL; Job *j = malloc(sizeof *j); j->run = run; j->arg = arg; return (void *)_beginthreadex(NULL, 0, run_job, j, 0, NULL); }
void pl_task_wait(void *t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }

static FILE *s_cia; static bool s_over;
int32_t pl_install_begin(bool over) { if (over && flag("no-overwrite")) return (int32_t)0xC8E083FC; s_over = over; char p[460]; snprintf(p, sizeof p, "%s/cia.tmp", s_dir); s_cia = fopen(p, "wb"); return s_cia ? 0 : -1; }
int32_t pl_install_write(uint64_t at, const void *d, uint32_t n) { if (flag("refuse") && at) return (int32_t)0xD8E083FC; return (uint64_t)ftell(s_cia) == at && fwrite(d, 1, n, s_cia) == n ? 0 : -1; }
void pl_install_cancel(void) { char p[460]; fclose(s_cia); snprintf(p, sizeof p, "%s/cia.tmp", s_dir); remove(p); }
int32_t pl_install_finish(void)
{
    static uint8_t b[262144]; char p[460], q[500]; uint64_t id = 0; fclose(s_cia);
    snprintf(p, sizeof p, "%s/cia.tmp", s_dir); FILE *f = fopen(p, "rb"); size_t n = fread(b, 1, sizeof b, f); fclose(f);
    if (cia_check(b, n, 1ULL << 40, &id)) return -1;
    if (!s_over && pl_title_installed(id)) { remove(p); return (int32_t)0xC8E083FC; }       // as the real console answers
    snprintf(q, sizeof q, "%s/titles/%016llx", s_dir, (unsigned long long)id); remove(q); return rename(p, q);
}
int32_t pl_uninstall(uint64_t id) { char q[500]; snprintf(q, sizeof q, "%s/titles/%016llx", s_dir, (unsigned long long)id); return remove(q); }

// Changes only stick when kept, as on the console: work happens on a copy.
static char s_save[460];
int32_t pl_save_code;
int32_t pl_install_updater(void) { if (flag("refuse")) return (int32_t)0xD8E083FC; char p[460]; snprintf(p, sizeof p, "%s/titles/%016llx", s_dir, UPDATER_ID); FILE *f = fopen(p, "w"); if (f) fclose(f); return f ? 0 : -1; }
int pl_card(Title *t) { memset(t, 0, sizeof *t); t->id = 0x0004000000CA4D00ULL; strcpy(t->name, "Card Game"); return flag("card-ds") ? 2 : flag("card") ? 1 : 0; }
int32_t pl_gba_save(uint64_t id, const char *to, uint64_t *n)
{
    char q[500]; snprintf(q, sizeof q, "gba/%016llx", (unsigned long long)id); if (!flag(q)) return (int32_t)0xC8804478;
    FILE *f = fopen(to, "wb"); if (!f) return -1; *n = 512; for (int i = 0; i < 512; i++) fputc(i, f); return fclose(f);
}
static bool s_extra;
bool pl_make_sized(const char *path, uint64_t size) { struct stat st; if (!s_extra || !stat(path, &st)) return false; FILE *f = fopen(path, "wb"); if (!f) return false; while (size--) fputc(0, f); return !fclose(f); }
static const char *where(SaveKind k) { return k == FROM_CARD ? "cards" : k == FROM_EXTRA ? "extra" : "saves"; }
SaveState pl_save_open(SaveKind kind, uint64_t id, char root[64])
{
    s_extra = kind == FROM_EXTRA;
    char c[1200]; snprintf(s_save, sizeof s_save, "%s/%016llx", where(kind), (unsigned long long)id);
    if (flag("saves-broken")) return SAVE_ERROR;
    if (!flag(s_save)) return SAVE_NONE;
    snprintf(c, sizeof c, "rmdir /s /q mount 2>nul & xcopy /e /i /q \"%s\\%s\\%016llx\" mount >nul", s_dir, where(kind), (unsigned long long)id); system(c);
    strcpy(root, "mount"); return SAVE_OK;
}
bool pl_save_close(SaveKind kind, uint64_t id, bool keep)
{
    char c[1600]; if (keep) { snprintf(c, sizeof c, "rmdir /s /q \"%s\\%s\\%016llx\" & xcopy /e /i /q mount \"%s\\%s\\%016llx\" >nul", s_dir, where(kind), (unsigned long long)id, s_dir, where(kind), (unsigned long long)id); system(c); }
    system("rmdir /s /q mount"); return true;
}

// ---------------------------------------------------------------- screens
static void rgba(uint32_t c) { printf("fill #%08X ", (unsigned)c); }
void gfx_rect(float x, float y, float w, float h, uint32_t c) { if (w < 1 || h < 1) return; rgba(c); printf("rectangle %.0f,%.0f %.0f,%.0f\n", x, y, x + w - 1, y + h - 1); }
void gfx_sprite(int id, float x, float y, float s) { printf("image over %.0f,%.0f 0,0 's%d_%d.png'\n", x, y, (int)s, id); }
void gfx_scene(int f) { printf("image over 0,0 0,0 'scene%d.png'\n", f); }
void gfx_text(const char *s, float x, float y, float k, uint32_t c, int al, float mw)
{
    (void)mw; rgba(c); printf("font-size %.1f text-anchor %s text %.0f,%.0f \"", k * 25, al == AL_LEFT ? "start" : al == AL_CENTER ? "middle" : "end", x, y + k * 23);
    for (; *s; s++) { if (*s == '"' || *s == '\\') putchar('\\'); putchar(*s); }
    puts("\"");
}

static void scene(const char *n)
{
    uint64_t t = s_clock;
    g.online = true; strcpy(g.ip, "192.168.1.42"); strcpy(g.code, "407183"); g.pairs = 1;
    if (!strcmp(n, "first")) g.pairs = 0;
    else { strcpy(g.log[0], "Installed my-game.cia"); strcpy(g.log[1], "Received save-notes.txt"); strcpy(g.log[2], "Backed up a save"); strcpy(g.log[3], "Paired with MY-PC"); g.last_contact = t - 5000; }
    if (!strcmp(n, "asleep")) g.last_contact = t - 90000;
    if (!strcmp(n, "switches")) { g.switches_open = true; g.allow[SW_BOOT] = true; }
    if (!strcmp(n, "unlocked")) g.allow[SW_BOOT] = g.allow[SW_CLOCK] = true;
    if (!strcmp(n, "ask-boot")) { g.ask = ASK_WAITING; g.ask_what = 1 + SW_BOOT; }
    if (!strcmp(n, "pair")) { g.ask = ASK_WAITING; strcpy(g.ask_name, "MY-PC"); }
    if (!strcmp(n, "queue") || !strcmp(n, "paused") || !strcmp(n, "lost")) {
        g.job = JOB_INSTALL; strcpy(g.job_name, "my-game.cia"); g.job_total = 48200000; g.job_done = 27500000; g.job_start = t - 21000; g.can_pause = true;
        g.pause = n[0] == 'p'; g.held = n[0] == 'p' ? HELD_PAUSED : n[0] == 'l' ? HELD_LOST : HELD_NO;
        g.nqueue = 3; g.queue_at = t; strcpy(g.queue[0], "Garden game: installing"); strcpy(g.queue[1], "Racing game: test a build, 5 min"); strcpy(g.queue[2], "Save backups: back up saves, 2 min");
    }
    if (!strcmp(n, "install")) { g.job = JOB_INSTALL; strcpy(g.job_name, "my-game.cia"); g.job_total = 48200000; g.job_done = 27500000; g.job_start = t - 21000; }
    if (!strcmp(n, "done")) g.happy_at = t - 700;
    if (!strcmp(n, "oops")) g.sad_at = t - 1500;
    if (!strcmp(n, "mail")) { g.message_at = t - 900; strcpy(g.message, "The new build is on your console! Try the walk by the pond and tell me if it still stutters. Have fun, and don't forget to drink some water today."); }
    if (!strncmp(n, "games", 5)) {
        static const char *const names[] = { "Acorn Rally", "A game with a longish name", "Garden Party", "Moss & Stone", "Pocket Racer", "Tiny Harbour", "Wanderisle", "Zebra" };
        g.games_open = g.games_ready = true; g.ngames = 8; g.pick = 2; g.loader = strcmp(n, "games-off") != 0;
        for (int i = 0; i < 8; i++) { g.games[i].id = i + 1; strcpy(g.games[i].name, names[i]); g.games[i].seen = i == 0 || i == 2 ? SEEN_ON : i == 3 ? SEEN_OTHER : SEEN_OFF; }
    }
    if (!strncmp(n, "start", 5)) g.opened = t - atoi(n + 5);
    if (!strcmp(n, "update")) { g.update = ANS_OK; g.newer = true; g.update_at = t - 900; strcpy(g.newest, "0.9.0"); }
    if (!strcmp(n, "newest")) { g.update = ANS_OK; g.update_at = t - 900; strcpy(g.newest, APP_VERSION); }
    if (!strcmp(n, "more")) g.more = true;
    if (!strcmp(n, "race")) g.last_contact = t + 5;       // stamped just after the frame read the clock
    if (!strcmp(n, "nowifi")) { g.online = false; g.ip[0] = 0; }
}

static int fails;
static void ck(bool ok, const char *what) { if (!ok) { fails++; printf("FAIL %s\n", what); } }

static int unit(void)
{
    static const char *const bad[] = { "", "a", "//", "/a/", "/a//b", "/..", "/a/../b", "/a/.", "/a.", "/a ", "/a\\b", "/a:b", "/a*", "/a\n" };
    static const char *const good[] = { "/", "/a", "/a b/c.cia", "/caf\xC3\xA9", "/.hidden", "/a..b" };
    static const char *const kept[] = { "/", "/boot.firm", "/BOOT.FIRM", "/Nintendo 3DS", "/nintendo 3ds/abc/x", "/NINTEN~1", "/luma", "/luma/config.ini", "/luma/payloads/x", "/luma/titles", "/luma/titles/../config.ini",
        "/3ds", "/3ds/PocketPost", "/3ds/pocketpost/pairs.txt", "/gm9/x", "/boot.3dsx", "/luma/titles/A~1", "/luma/titlesx" };
    static const char *const free_[] = { "/cias", "/cias/x.cia", "/3ds/app.3dsx", "/3ds/PocketPost-saves/a", "/luma/titles/0004", "/luma/dumps/arm11/a.dmp", "/boot.firm2", "/Nintendo 3DSx" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) ck(!path_ok(bad[i]), bad[i]);
    for (size_t i = 0; i < sizeof good / sizeof *good; i++) ck(path_ok(good[i]), good[i]);
    for (size_t i = 0; i < sizeof kept / sizeof *kept; i++) ck(path_protected(kept[i]) || !path_ok(kept[i]), kept[i]);
    for (size_t i = 0; i < sizeof free_ / sizeof *free_; i++) ck(!path_protected(free_[i]), free_[i]);
    g.allow[SW_BOOT] = true;                                       // the start-up switch opens only what it names
    static const char *const opened[] = { "/luma/config.ini", "/luma/payloads/a.firm", "/gm9/scripts/a", "/boot.firm", "/BOOT.3DSX", "/luma" }, *const shut[] = { "/", "/3ds", "/Nintendo 3DS", "/nintendo 3ds/a", "/3ds/PocketPost", "/3ds/pocketpost/pairs.txt", "/NINTEN~1" };
    for (size_t i = 0; i < sizeof opened / sizeof *opened; i++) ck(!path_protected(opened[i]), opened[i]);
    for (size_t i = 0; i < sizeof shut / sizeof *shut; i++) ck(path_protected(shut[i]) || !path_ok(shut[i]), shut[i]);
    ck(never_removed("/boot.firm") && never_removed("/Boot.Firm") && never_removed("/luma") && !never_removed("/luma/a") && !never_removed("/boot.3dsx"), "never removed");
    g.allow[SW_BOOT] = false; ck(path_protected("/luma/config.ini") && path_protected("/gm9/a"), "shut again");
    ck(title_allowed(0x0004000000030800ULL) && title_allowed(0x0004000E00030800ULL) && title_allowed(0x0004008C00030800ULL), "games allowed");
    static const uint32_t sys[] = { 0x00040010, 0x0004001B, 0x00040030, 0x0004009B, 0x000400DB, 0x00040130, 0x00040138, 0x00048005, 0x00048004, 0x0004800F, 0 };
    for (size_t i = 0; i < sizeof sys / sizeof *sys; i++) ck(!title_allowed((uint64_t)sys[i] << 32 | 5), "system title refused");
    uint8_t m[32]; hmac_sha256((const uint8_t *)"Jefe", 4, (const uint8_t *)"what do ya want for nothing?", 28, m);     // RFC 4231, case 2
    ck(m[0] == 0x5b && m[1] == 0xdc && m[2] == 0xc1 && m[31] == 0x43, "hmac");
    uint8_t k[32], u[32], v[32]; bool on = true;                   // RFC 7748, section 5.2, first example
    static const char ks[] = "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", us[] = "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", vs[] = "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552";
    for (int i = 0; i < 32; i++) { unsigned a, b, c; sscanf(ks + i*2, "%2x", &a); sscanf(us + i*2, "%2x", &b); sscanf(vs + i*2, "%2x", &c); k[i] = a; u[i] = b; v[i] = c; }
    ck(x25519(m, k, u) && !memcmp(m, v, 32), "x25519");
    memset(u, 0, 32); ck(!x25519(m, k, u), "useless point refused");
    for (int i = 0; i < 200; i++) { char c[8]; snprintf(c, 8, "%06d", i * 4999); pake_point(c, m); printf(on ? "point %s " : "", c); for (int q = 0; q < 32; q++) printf("%02x", m[q]); puts(""); }
    int a[3], b[3];                                                // version numbers
    static const char *const odd[] = { "", "v", "1", "1.2", "1.2.", "1.2.3.4", "1.2.3-beta", "a.b.c", "1..2", " 1.2.3", "999999.0.0", "-1.0.0" };
    for (size_t i = 0; i < sizeof odd / sizeof *odd; i++) ck(!version_read(odd[i], a), odd[i]);
    ck(version_read("v0.10.0", a) && version_read("0.9.9", b) && version_order(a, b) > 0 && version_order(b, a) < 0 && !version_order(a, a), "version order");
    srand(1); static uint8_t junk[0x8000]; uint64_t id;             // damaged files must be refused, never crash
    for (int k = 0; k < 20000; k++) {
        for (int i = 0; i < 64; i++) junk[i] = rand();
        junk[0] = 0x20; junk[1] = 0x20; junk[2] = junk[3] = 0;
        if (k & 1) { junk[10] = junk[11] = junk[14] = junk[15] = junk[18] = junk[19] = junk[27] = junk[28] = junk[29] = junk[30] = junk[31] = 0; }
        ck(cia_check(junk, k % 3 ? sizeof junk : (size_t)rand() % sizeof junk, 1ULL << 33, &id) != NULL, "junk CIA");
    }
    printf(fails ? "%d unit checks failed\n" : "unit checks passed\n", fails);
    return fails != 0;
}

static unsigned __stdcall presses(void *x)      // plays the person: answers pairing and reports the code
{
    char last[7] = "", p[460]; (void)x;
    for (;;) {
        Sleep(20);
        if (strcmp(last, g.code)) { strcpy(last, g.code); snprintf(p, sizeof p, "%s/code.txt", s_dir); FILE *f = fopen(p, "w"); if (f) { fputs(last, f); fclose(f); } }
        if (g.ask == ASK_WAITING) g.ask = flag("say-no") ? ASK_NO : ASK_YES;
        if (flag("press-x") && g.can_pause && (g.pause || g.job_done > 0)) { snprintf(p, sizeof p, "%s/press-x", s_dir); remove(p); g.pause = !g.pause; }
        if (flag("press-a") && ui_offer(pl_ms())) { snprintf(p, sizeof p, "%s/press-a", s_dir); remove(p); g.want_update = true; }
        if (flag("press-skip") && ui_offer(pl_ms())) { snprintf(p, sizeof p, "%s/press-skip", s_dir); remove(p); g.want_skip = true; }
        for (int i = 0; i < SW_COUNT; i++) { snprintf(p, sizeof p, "%s/%s", s_dir, i ? "switch-clock" : "switch-boot"); if (!remove(p)) { pl_lock(); g.allow[i] = !g.allow[i]; pl_unlock(); } }   // a press on the Switches screen
        if (flag("press-b") && g.job != JOB_NONE && g.job_done > 0) g.cancel = true;
        static uint64_t seen; if (g.queue_at != seen) { seen = g.queue_at; snprintf(p, sizeof p, "%s/queue.txt", s_dir); FILE *f = fopen(p, "w"); for (int i = 0; f && i < g.nqueue; i++) fprintf(f, "%s\n", g.queue[i]); if (f) fclose(f); }
        if (g.launch) { snprintf(p, sizeof p, "%s/launched.txt", s_dir); FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%016llx", (unsigned long long)g.launch); fclose(f); } if (flag("swap")) { Sleep(150); g.quit = true; return 0; } g.launch = 0; }
        if (flag("quit")) { g.quit = true; return 0; }
    }
}

int main(int c, char **v)
{
    InitializeCriticalSection(&s_cs);
    if (c > 1 && !strcmp(v[1], "unit")) return unit();
    if (c > 6 && !strcmp(v[1], "ask")) {        // ask <name> <address> <port> <file of authorities, or - for the real ones> <days to shift the date by>
        static char pem[65536]; const char *roots = update_roots(); size_t n = strlen(roots) + 1; char got[16]; WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
        if (strcmp(v[5], "-")) { FILE *f = fopen(v[5], "rb"); if (!f) return 2; n = fread(pem, 1, sizeof pem - 1, f) + 1; fclose(f); roots = pem; }
        s_days = atol(v[6]);
        static const char *const say[] = { "none", "ok", "more", "offline", "clock", "stranger", "busy", "odd", "broken" };
        Answer a = update_ask(v[2], v[3], v[4], roots, n, got); printf("%s %s\n", say[a], got); return 0;
    }
    if (c > 7 && !strcmp(v[1], "get")) {        // get <version> <address, or - to look each one up> <port> <file of authorities> <public key in hex, or - for the real one> <where to put it>
        static char pem[65536]; static uint8_t key[65]; WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); Label l;
        FILE *f = fopen(v[5], "rb"); if (!f) return 2; size_t n = fread(pem, 1, sizeof pem - 1, f) + 1; fclose(f);
        for (int i = 0; i < 65 && strlen(v[6]) == 130; i++) { unsigned x; sscanf(v[6] + i * 2, "%2x", &x); key[i] = x; }
        Github gh = { strcmp(v[3], "-") ? v[3] : NULL, v[4], pem, n, strcmp(v[6], "-") ? key : GITHUB.key };
        static const char *const say[] = { "none", "ok", "more", "offline", "clock", "stranger", "busy", "odd", "broken", "missing", "forged" };
        Answer a = update_label(&gh, v[2], &l); printf("label %s\n", say[a]); if (a != ANS_OK) return 0;
        a = update_file(&gh, &l, v[7]); printf("file %s %u\n", say[a], (unsigned)g.job_done); return 0;
    }
    if (c > 2 && !strcmp(v[1], "label")) {      // label <file>: is it signed with the real key?
        static char d[4096]; Label l; FILE *f = fopen(v[2], "rb"); if (!f) return 2; fread(d, 1, sizeof d - 1, f); fclose(f);
        puts(label_read(d, GITHUB.key, &l) ? l.version : "no"); return 0;
    }
    if (c > 3 && !strcmp(v[1], "ui")) {
        s_clock = 5000000 + atoi(v[3]); scene(v[2]);
        puts("#top"); uint64_t t = s_clock; ui_top(t - 1700, 0); puts("#again"); ui_top(t, 0); puts("#bottom"); ui_bottom(t); return 0;
    }
    if (c < 3) return 2;
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
    snprintf(s_dir, sizeof s_dir, "%s", v[2]); snprintf(s_root, sizeof s_root, "%s/sd", v[2]);
    _beginthreadex(NULL, 0, presses, NULL, 0, NULL);
    if (flag("github")) {           // <address> <port> <file of authorities> <public key in hex>, for trying an update
        static char pem[65536], at[40], port[8], path[300], hexes[140]; static uint8_t key[65]; static Github gh; extern const Github *update_from; char p[460];
        snprintf(p, sizeof p, "%s/github", s_dir); FILE *f = fopen(p, "r"); if (!f || fscanf(f, "%39s %7s %299s %139s", at, port, path, hexes) != 4) return 2;
        fclose(f); if (!(f = fopen(path, "rb"))) return 2;
        gh = (Github){ at, port, pem, fread(pem, 1, sizeof pem - 1, f) + 1, key }; fclose(f);
        for (int i = 0; i < 65; i++) { unsigned x; sscanf(hexes + i * 2, "%2x", &x); key[i] = x; }
        update_from = &gh;
    }
    if (flag("newer")) { strcpy(g.newest, "9.9.9"); g.update = ANS_OK; g.newer = true; }
    if (flag("bad-clock")) g.update = ANS_CLOCK;
    server_run(); return 0;
}
