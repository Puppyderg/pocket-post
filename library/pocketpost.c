// The Pocket Post helper: see pocketpost.h. One file, needs only libctru.
// It answers the PCs already paired with Pocket Post, using the pairing file on the SD card,
// and speaks the same signed requests. One request per connection, one connection at a time.
#ifdef POCKETPOST
#define PP_INSIDE
#include "pocketpost.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef PP_TEST                          // the PC test build brings its own sockets and SD folder
#include "pp_test.h"
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#define PP_SD "sdmc:"
extern u32 __ctru_linear_heap;
#define PP_LINEAR ((void *)(uintptr_t)__ctru_linear_heap)
#define closesock close
#define make_dir(p) mkdir(p, 0777)
static bool would_wait(void) { return errno == EAGAIN || errno == EWOULDBLOCK; }
static void no_waiting(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }
#endif

#ifndef PORT
#define PORT 4950
#endif
#define HOME PP_SD "/3ds/PocketPost"
#define LOGS PP_SD "/3ds/PocketPost-logs"
#define POST_ID 0x000400000F3C3000ULL
#define LOG_SIZE 32768
#define FRAMES 1024
#define STEPS 128
#ifdef PP_PLUGIN
#define PP_LOG_END "-plugin"
#else
#define PP_LOG_END ""
#endif
#define VALUES 16

// ---------------------------------------------------------------- signing

// SHA-256 and HMAC, straight from FIPS 180-4 and RFC 2104.

static const uint32_t K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };

typedef struct { uint32_t h[8]; uint8_t b[64]; uint64_t n; } Sha;
#define R(x, c) (((x) >> (c)) | ((x) << (32 - (c))))

static void block(Sha *s, const uint8_t *p)
{
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i*4] << 24 | p[i*4+1] << 16 | p[i*4+2] << 8 | p[i*4+3];
    for (int i = 16; i < 64; i++)
        w[i] = (R(w[i-2],17) ^ R(w[i-2],19) ^ (w[i-2] >> 10)) + w[i-7] + (R(w[i-15],7) ^ R(w[i-15],18) ^ (w[i-15] >> 3)) + w[i-16];
    memcpy(v, s->h, 32);
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = v[7] + (R(v[4],6) ^ R(v[4],11) ^ R(v[4],25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        uint32_t t2 = (R(v[0],2) ^ R(v[0],13) ^ R(v[0],22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 28);
        v[4] += t1; v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) s->h[i] += v[i];
}

static void start(Sha *s)
{
    static const uint32_t H[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    memcpy(s->h, H, 32); s->n = 0;
}

static void add(Sha *s, const uint8_t *p, size_t n)
{
    while (n--) { s->b[s->n++ & 63] = *p++; if (!(s->n & 63)) block(s, s->b); }
}

static void finish(Sha *s, uint8_t out[32])
{
    uint64_t bits = s->n * 8; uint8_t c = 0x80, z = 0, len[8];
    add(s, &c, 1);
    while ((s->n & 63) != 56) add(s, &z, 1);
    for (int i = 0; i < 8; i++) len[i] = bits >> (56 - i * 8);
    add(s, len, 8);
    for (int i = 0; i < 32; i++) out[i] = s->h[i / 4] >> (24 - (i & 3) * 8);
}

static void hmac_sha256(const uint8_t *key, size_t kn, const uint8_t *msg, size_t n, uint8_t out[32])
{
    uint8_t pad[64]; Sha s;     // keys here are always 32 bytes, so longer ones are cut, not hashed
    if (kn > 64) kn = 64;
    memset(pad, 0x36, 64); for (size_t i = 0; i < kn; i++) pad[i] ^= key[i];
    start(&s); add(&s, pad, 64); add(&s, msg, n); finish(&s, out);
    for (int i = 0; i < 64; i++) pad[i] ^= 0x36 ^ 0x5c;
    start(&s); add(&s, pad, 64); add(&s, out, 32); finish(&s, out);
}

// ---------------------------------------------------------------- state

typedef struct { char id[17]; uint8_t key[32]; uint64_t count; } Pair;
typedef struct { uint16_t frames, touch_x, touch_y; int16_t cx, cy, sx, sy; uint32_t keys; } Step;
typedef struct { const uint8_t *from; uint8_t *copy; uint32_t size; uint16_t width, height; uint8_t format; uint32_t stride; } Shot;

static LightLock s_lock = 1;         // unlocked, in case the game reads buttons before pp_start
static volatile bool s_on, s_quit, s_close, s_back;
bool pp_soc_failed;       // the game may be using the network itself
static Thread s_thread; static void *s_soc; static bool s_own_soc;
static char s_name[40], s_session[33], s_logfile[96]; static u64 s_title;
static Pair s_pairs[8]; static int s_npairs;

static char s_log[LOG_SIZE]; static uint32_t s_logged, s_saved;     // totals since the start; the ring holds the newest LOG_SIZE

static uint32_t s_times[FRAMES], s_count, s_frames; static u64 s_last;
static struct { char name[24]; double v; } s_values[VALUES];

static Step s_steps[STEPS]; static volatile int s_nsteps, s_step; static int s_step_at;
static uint32_t s_held, s_down, s_up; static bool s_playing; static Step s_now;

static Shot s_shot; static volatile int s_shoot;     // 0 nothing, 1 wanted, 2 taken, -1 failed
static int s_which;

// ---------------------------------------------------------------- called by the game

void pp_log(const char *fmt, ...)
{
    char line[512]; va_list a;
    va_start(a, fmt); int n = vsnprintf(line, sizeof line - 1, fmt, a); va_end(a);
    if (n < 0 || !s_on) return;
    if (n > (int)sizeof line - 2) n = sizeof line - 2;
    if (!n || line[n - 1] != '\n') line[n++] = '\n';
    LightLock_Lock(&s_lock);
    for (int i = 0; i < n; i++) s_log[s_logged++ % LOG_SIZE] = line[i];
    LightLock_Unlock(&s_lock);
}

void pp_value(const char *name, double v)
{
    if (!s_on) return;
    LightLock_Lock(&s_lock);
    for (int i = 0; i < VALUES; i++)
        if (!s_values[i].name[0] || !strncmp(s_values[i].name, name, sizeof s_values[i].name - 1)) {
            snprintf(s_values[i].name, sizeof s_values[i].name, "%s", name); s_values[i].v = v; break;
        }
    LightLock_Unlock(&s_lock);
}

static uint8_t *from_physical(uint32_t p)
{
#ifdef PP_PLUGIN
    return (p >= 0x18000000 && p < 0x18600000) || (p >= 0x20000000 && p < 0x2FF00000) ? (uint8_t *)(p | 0x80000000) : NULL;
#else
    if (p >= 0x18000000 && p < 0x18600000) return (uint8_t *)(uintptr_t)(p - 0x18000000 + 0x1F000000);
    uint32_t base = osConvertVirtToPhys(PP_LINEAR);
    return p >= base && p - base < 0x10000000 ? (uint8_t *)PP_LINEAR + (p - base) : NULL;
#endif
}

// Copies what the screen is showing now, straight from where the display hardware reads it,
// so it works however the game draws. which: 0 top, 1 bottom, 2 top for the right eye.
static bool snap(int which)
{
    uint32_t base = which == 1 ? 0x400500 : 0x400400, r[2], fmt, sel, stride; Shot *s = &s_shot;
    static const uint8_t bytes[8] = { 4, 3, 2, 2, 2 };
#ifdef PP_PLUGIN     // inside someone else's game: Luma shows all physical memory, uncached, from 0x80000000
    #define REG(at) (*(volatile uint32_t *)(0x90000000 + base + (at)))
    r[0] = REG(which == 2 ? 0x94 : 0x68); r[1] = REG(which == 2 ? 0x98 : 0x6C); fmt = REG(0x70); sel = REG(0x78); stride = REG(0x90);
#else
    if (R_FAILED(GSPGPU_ReadHWRegs(base + (which == 2 ? 0x94 : 0x68), r, 8)) || R_FAILED(GSPGPU_ReadHWRegs(base + 0x70, &fmt, 4)) ||
        R_FAILED(GSPGPU_ReadHWRegs(base + 0x78, &sel, 4)) || R_FAILED(GSPGPU_ReadHWRegs(base + 0x90, &stride, 4))) return false;
#endif
    s->format = fmt & 7; s->width = which == 1 ? 320 : 400; s->height = 240; s->stride = stride;
    uint32_t each = bytes[s->format];
    if (!each || stride < 240 * each || stride > 4096) return false;
    s->size = stride * s->width;
    if (!(s->from = from_physical(r[sel & 1])) || !(s->copy = malloc(s->size))) return false;
#ifndef PP_PLUGIN
    GSPGPU_InvalidateDataCache(s->from, s->size);
#endif
    memcpy(s->copy, s->from, s->size);
    return true;
}

static void take_shot(void)
{
    LightLock_Lock(&s_lock);
    if (s_shoot == 1) s_shoot = snap(s_which) ? 2 : -1;
    LightLock_Unlock(&s_lock);
}

#ifndef PP_PLUGIN
// The 3D slider, or the depth a paired PC has set for a while. The real slider takes over again when it is moved,
// when the time is up, when the PC says so, and whenever the game starts: nothing here is ever saved.
#define SLIDER_MOVED 0.06f              // more than the slider wobbles at rest (a guess until measured on a 3DS)
static float s_3d_value, s_3d_from, s_3d_real, s_3d_used; static u64 s_3d_until; static bool s_3d_on; static int s_3d_ended; static unsigned long s_3d_reads;
static const char *const s_3d_why[] = { "", "time", "moved", "pc" };

static float slider_now(float real, bool reading)        // with s_lock held
{
    float out = real, moved = real - s_3d_from;
    if (s_3d_on) {
        if (moved > SLIDER_MOVED || moved < -SLIDER_MOVED) { s_3d_on = false; s_3d_ended = 2; }
        else if (svcGetSystemTick() >= s_3d_until) { s_3d_on = false; s_3d_ended = 1; }
        else out = s_3d_value;
    }
    s_3d_real = real; if (reading) { s_3d_used = out; s_3d_reads++; }
    return out;
}

float pp_osGet3DSliderState(void)
{
    float real = osGet3DSliderState();
    if (!s_on) return real;
    LightLock_Lock(&s_lock);
    float out = slider_now(real, true);
    LightLock_Unlock(&s_lock);
    return out;
}

static int slider_json(char *out, size_t cap)           // with s_lock held
{
    float real = osGet3DSliderState(); slider_now(real, false);
    u64 now = svcGetSystemTick(); unsigned long left = s_3d_on && s_3d_until > now ? (unsigned long)((s_3d_until - now) / CPU_TICKS_PER_MSEC) : 0;
    return snprintf(out, cap, "{\"real\":%.3f,\"used\":%.3f,\"set\":%s,\"value\":%.3f,\"left_ms\":%lu,\"ended\":\"%s\",\"reads\":%lu}",
                    real, s_3d_on ? s_3d_value : real, s_3d_on ? "true" : "false", s_3d_value, left, s_3d_why[s_3d_ended], s_3d_reads);
}

bool pp_aptMainLoop(void)
{
    if (!aptMainLoop()) return false;
    if (!s_on) return true;
    u64 now = svcGetSystemTick();
    LightLock_Lock(&s_lock);
    if (s_last) s_times[s_count++ % FRAMES] = (uint32_t)((now - s_last) / CPU_TICKS_PER_USEC);
    s_last = now; s_frames++;
    LightLock_Unlock(&s_lock);
    if (s_shoot == 1) take_shot();
    return !s_close;
}

void pp_hidScanInput(void)
{
    uint32_t was = s_held, now;
    hidScanInput(); now = hidKeysHeld(); s_playing = false;
    LightLock_Lock(&s_lock);
    if (s_step < s_nsteps) {
        s_now = s_steps[s_step]; s_playing = true; now |= s_now.keys;
        if (s_now.cx > 40) now |= KEY_CPAD_RIGHT;
        if (s_now.cx < -40) now |= KEY_CPAD_LEFT;
        if (s_now.cy > 40) now |= KEY_CPAD_UP;
        if (s_now.cy < -40) now |= KEY_CPAD_DOWN;
        if (s_now.sx > 40) now |= KEY_CSTICK_RIGHT;
        if (s_now.sx < -40) now |= KEY_CSTICK_LEFT;
        if (s_now.sy > 40) now |= KEY_CSTICK_UP;
        if (s_now.sy < -40) now |= KEY_CSTICK_DOWN;
        if (++s_step_at >= s_now.frames) { s_step++; s_step_at = 0; }
    }
    LightLock_Unlock(&s_lock);
    s_held = now; s_down = now & ~was; s_up = was & ~now;
}

u32 pp_hidKeysHeld(void) { return s_held; }
u32 pp_hidKeysDown(void) { return s_down; }
u32 pp_hidKeysUp(void) { return s_up; }
u32 pp_hidKeysDownRepeat(void) { return hidKeysDownRepeat() | s_down; }
void pp_hidTouchRead(touchPosition *p) { hidTouchRead(p); if (s_playing && s_now.keys & KEY_TOUCH) { p->px = s_now.touch_x; p->py = s_now.touch_y; } }
void pp_hidCircleRead(circlePosition *p) { hidCircleRead(p); if (s_playing) {      /* even at rest, so a drifting stick can't change a test */ p->dx = s_now.cx; p->dy = s_now.cy; } }
void pp_hidCstickRead(circlePosition *p) { irrstCstickRead(p); if (s_playing) { p->dx = s_now.sx; p->dy = s_now.sy; } }
#endif

// ---------------------------------------------------------------- answers

typedef struct { int fd; char head[2049], method[8], target[1600], path[24], *query, pair[17], count[24], sign[65]; } Req;

static bool wait_fd(int fd, int ev, int ms)
{
    struct pollfd p = { .fd = fd, .events = ev };
    return poll(&p, 1, ms) > 0 && (p.revents & (ev | POLLHUP | POLLERR));
}

static bool send_all(int fd, const void *d, size_t n)
{
    const char *p = d;
    while (n) {
        int waited = 0;
        while (!wait_fd(fd, POLLOUT, 100)) if (s_quit || (waited += 100) >= 8000) return false;
        int k = send(fd, p, n > 16384 ? 16384 : (int)n, 0);
        if (k < 0) { if (would_wait()) continue; return false; }
        p += k; n -= k;
    }
    return true;
}

static void reply(Req *r, int status, const char *type, const void *body, size_t n)
{
    char h[160];
    int k = snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %u\r\nConnection: close\r\n\r\n", status, status < 300 ? "OK" : "Refused", type, (unsigned)n);
    if (send_all(r->fd, h, k)) send_all(r->fd, body, n);
}

static void json(Req *r, int status, const char *fmt, ...)
{
    static char b[2048]; va_list a;
    va_start(a, fmt); int n = vsnprintf(b, sizeof b, fmt, a); va_end(a);
    if (n >= (int)sizeof b) n = sizeof b - 1;
    reply(r, status, "application/json", b, n);
}

static bool param(Req *r, const char *name, char *out, size_t cap)      // values here never need %-escapes
{
    size_t k = strlen(name), n = 0;
    for (const char *q = r->query; q && *q; q = strchr(q, '&') ? strchr(q, '&') + 1 : NULL)
        if (!strncmp(q, name, k) && q[k] == '=') {
            for (q += k + 1; *q && *q != '&'; q++) { if (n + 1 >= cap) return false; out[n++] = *q; }
            out[n] = 0; return true;
        }
    return false;
}

#ifndef PP_PLUGIN
static int by_size(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
extern float C3D_GetDrawingTime(void) __attribute__((weak));           // only there if the game uses citro3d
extern float C3D_GetProcessingTime(void) __attribute__((weak));

static void do_perf(Req *r)
{
    static uint32_t t[FRAMES]; char flag[4] = "", values[1000] = ""; uint32_t n, slow = 0; double sum = 0; size_t v = 0;
    LightLock_Lock(&s_lock);
    n = s_count < FRAMES ? s_count : FRAMES; memcpy(t, s_times, n * sizeof *t);
    if (param(r, "reset", flag, sizeof flag)) s_count = 0;
    for (int i = 0; i < VALUES && s_values[i].name[0]; i++) {
        char safe[24]; memcpy(safe, s_values[i].name, sizeof safe);
        for (char *c = safe; *c; c++) if ((unsigned char)*c < 32 || *c == '"' || *c == '\\') *c = '_';
        double x = s_values[i].v; if (!(x > -1e15 && x < 1e15)) x = 0;
        v += snprintf(values + v, sizeof values - v, "%s\"%s\":%.6g", i ? "," : "", safe, x);
    }
    uint32_t frames = s_frames, still = s_last ? (uint32_t)((svcGetSystemTick() - s_last) / CPU_TICKS_PER_MSEC) : 0;
    char slider[200]; slider_json(slider, sizeof slider);
    LightLock_Unlock(&s_lock);
    qsort(t, n, sizeof *t, by_size);
    for (uint32_t i = 0; i < n; i++) { sum += t[i]; slow += t[i] > t[n / 2] * 3 / 2; }
    #define AT(p) (n ? t[(n - 1) * (p) / 100] / 1000.0 : 0)
    struct mallinfo m = mallinfo();
    json(r, 200, "{\"frames\":%lu,\"since_frame_ms\":%lu,\"measured\":%lu,\"avg\":%.2f,\"p50\":%.2f,\"p95\":%.2f,\"p99\":%.2f,\"worst\":%.2f,\"slow\":%lu,"
         "\"cpu_ms\":%.2f,\"gpu_ms\":%.2f,\"heap_used\":%lu,\"heap_size\":%lu,\"linear_free\":%lu,\"vram_free\":%lu,\"playing\":%s,\"slider\":%s,\"values\":{%s}}",
         (unsigned long)frames, (unsigned long)still, (unsigned long)n, n ? sum / n / 1000 : 0, AT(50), AT(95), AT(99), AT(100), (unsigned long)slow,
         C3D_GetProcessingTime ? C3D_GetProcessingTime() : -1.0, C3D_GetDrawingTime ? C3D_GetDrawingTime() : -1.0,
         (unsigned long)m.uordblks, (unsigned long)envGetHeapSize(), (unsigned long)linearSpaceFree(), (unsigned long)vramSpaceFree(), s_step < s_nsteps ? "true" : "false", slider, values);
}

#endif

static void do_log(Req *r)
{
    static char out[LOG_SIZE + 32]; char since[16] = "0"; param(r, "since", since, sizeof since);
    LightLock_Lock(&s_lock);
    uint32_t from = strtoul(since, NULL, 10), first = s_logged > LOG_SIZE ? s_logged - LOG_SIZE : 0;
    if (from < first || from > s_logged) from = first;
    int k = sprintf(out, "%lu\n", (unsigned long)s_logged);      // where to carry on from, then the text itself
    while (from < s_logged) out[k++] = s_log[from++ % LOG_SIZE];
    LightLock_Unlock(&s_lock);
    reply(r, 200, "text/plain", out, k);
}

static void do_screen(Req *r)
{
    char w[8] = ""; param(r, "which", w, sizeof w);
    s_which = !strcmp(w, "bottom") ? 1 : !strcmp(w, "right") ? 2 : 0;
    s_shoot = 1;                                                            // the game's next frame takes it
#ifndef PP_PLUGIN
    for (int i = 0; i < 75 && s_shoot == 1 && !s_quit; i++) svcSleepThread(20000000LL);
#endif
    if (s_shoot == 1) take_shot();                                          // the game is stuck, which is when a picture helps most
    if (s_shoot != 2) { s_shoot = 0; json(r, 500, "{\"error\":\"The screen could not be read.\"}"); return; }
    Shot s = s_shot; uint8_t h[16] = "PPSC";
    h[4] = s.width; h[5] = s.width >> 8; h[6] = s.height; h[7] = s.height >> 8; h[8] = s.format; h[12] = s.stride; h[13] = s.stride >> 8;
    char head[160]; int k = snprintf(head, sizeof head, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n", (unsigned long)s.size + 16);
    if (send_all(r->fd, head, k) && send_all(r->fd, h, 16)) send_all(r->fd, s.copy, s.size);
    free(s.copy); s_shoot = 0;
}

// Button presses to play back, one frame at a time: frames.keys.cx.cy.tx.ty~frames...  (keys in hex; .sx.sy may follow for the C-Stick)
static void do_play(Req *r)
{
    static char s[1500]; static Step in[STEPS]; int n = 0; unsigned long total = 0;
    if (!param(r, "s", s, sizeof s)) { json(r, 400, "{\"error\":\"No steps.\"}"); return; }
    for (char *p = strtok(s, "~"); p; p = strtok(NULL, "~")) {
        unsigned f, k, tx, ty; int cx, cy, sx = 0, sy = 0;
        int got = sscanf(p, "%u.%x.%d.%d.%u.%u.%d.%d", &f, &k, &cx, &cy, &tx, &ty, &sx, &sy);
        if (n == STEPS || (got != 6 && got != 8) || abs(sx) > 160 || abs(sy) > 160 || !f || f > 3600 || abs(cx) > 160 || abs(cy) > 160 || tx > 319 || ty > 239) {
            json(r, 400, "{\"error\":\"Those steps can't be played.\"}"); return;
        }
        in[n++] = (Step){ f, tx, ty, cx, cy, sx, sy, k }; total += f;
    }
    LightLock_Lock(&s_lock);
    memcpy(s_steps, in, n * sizeof *in); s_step = 0; s_step_at = 0; s_nsteps = n;
    LightLock_Unlock(&s_lock);
    json(r, 200, "{\"ok\":true,\"frames\":%lu}", total);
}

#ifndef PP_PLUGIN
// POST /3d?value=0.5&seconds=30 sets the depth the game sees; POST /3d?off=1 hands it back to the slider
static void do_3d(Req *r)
{
    char v[16], secs[16] = "30", off[4], out[200], *e; bool stop = param(r, "off", off, sizeof off);
    double value = param(r, "value", v, sizeof v) ? strtod(v, &e) : -1; param(r, "seconds", secs, sizeof secs); long s = strtol(secs, NULL, 10);
    if (!stop && (value < 0 || value > 1 || *e || s < 1 || s > 300)) { json(r, 400, "{\"error\":\"The depth is 0 to 1 and it lasts 1 to 300 seconds.\"}"); return; }
    LightLock_Lock(&s_lock);
    unsigned long reads = s_3d_reads;
    if (stop) { if (s_3d_on) { s_3d_on = false; s_3d_ended = 3; } }
    else if (reads) { s_3d_from = osGet3DSliderState(); s_3d_value = (float)value; s_3d_until = svcGetSystemTick() + (u64)(s * 1000 * CPU_TICKS_PER_MSEC); s_3d_on = true; s_3d_ended = 0; }
    slider_json(out, sizeof out);
    LightLock_Unlock(&s_lock);
    if (!stop && !reads) json(r, 409, "{\"error\":\"%s hasn't read the 3D slider through the helper library, so setting it would change nothing. Include pocketpost.h in the file that calls osGet3DSliderState.\"}", s_name);
    else json(r, 200, "{\"ok\":true,\"slider\":%s}", out);
}
#endif

static bool allowed(Req *r)
{
    char msg[1800], want[65]; uint8_t mac[32]; char *e; uint64_t count = strtoull(r->count, &e, 10);
    if (*e || !r->count[0] || strlen(r->sign) != 64) return false;
    for (int i = 0; i < s_npairs; i++) {
        if (strcmp(s_pairs[i].id, r->pair)) continue;
        int n = snprintf(msg, sizeof msg, "%s\n%s\n%s\n0\n%s", r->method, r->target, r->count, s_session), diff = 0;
        hmac_sha256(s_pairs[i].key, 32, (uint8_t *)msg, n, mac);
        for (int k = 0; k < 32; k++) sprintf(want + k * 2, "%02x", mac[k]);
        for (int k = 0; k < 64; k++) diff |= want[k] ^ r->sign[k];
        if (diff || count <= s_pairs[i].count) return false;
        s_pairs[i].count = count; return true;
    }
    return false;
}

static void header(const char *line, const char *name, char *out, size_t cap)
{
    size_t k = strlen(name);
    for (size_t i = 0; i < k; i++) if (tolower((unsigned char)line[i]) != name[i]) return;
    if (line[k] != ':') return;
    for (line += k + 1; *line == ' '; line++) {}
    snprintf(out, cap, "%s", line);
}

static bool read_request(Req *r)
{
    int n = 0; u64 until = osGetTime() + 5000; char *end, *line = r->head;
    while (!strstr(r->head, "\r\n\r\n")) {
        if (n == (int)sizeof r->head - 1 || osGetTime() > until || s_quit) return false;
        if (!wait_fd(r->fd, POLLIN, 100)) continue;
        int k = recv(r->fd, r->head + n, sizeof r->head - 1 - n, 0);    // these requests have no body
        if (k < 0 && would_wait()) continue;
        if (k <= 0) return false;
        n += k; r->head[n] = 0;
    }
    if (sscanf(line, "%7s %1599s", r->method, r->target) != 2) return false;
    static char q[1600]; strcpy(q, r->target);
    if ((r->query = strchr(q, '?'))) *r->query++ = 0;
    snprintf(r->path, sizeof r->path, "%s", q);
    for (; (end = strstr(line, "\r\n")) && end != line; line = end + 2) {
        *end = 0;
        header(line, "x-pair", r->pair, sizeof r->pair); header(line, "x-count", r->count, sizeof r->count); header(line, "x-sign", r->sign, sizeof r->sign);
    }
    return true;
}

static bool s_closing;          // told to close: only once the PC has our whole answer

static void serve(Req *r)
{
    if (!read_request(r)) return;
    bool get = !strcmp(r->method, "GET"), post = !strcmp(r->method, "POST"); const char *p = r->path;
    if (!strcmp(p, "/hello")) json(r, 200, "{\"app\":\"PocketPostGame\",\"version\":\"1\",\"session\":\"%s\",\"name\":\"%s\",\"title\":\"%016llx\"}", s_session, s_name, (unsigned long long)s_title);
    else if (!allowed(r)) json(r, 401, "{\"error\":\"This PC is not paired with the 3DS.\"}");
    else if (get && !strcmp(p, "/log")) do_log(r);
    else if (get && !strcmp(p, "/screen")) do_screen(r);
#ifdef PP_PLUGIN
    else if (get && !strcmp(p, "/perf")) json(r, 200, "{\"frames\":%lu,\"since_frame_ms\":0,\"playing\":%s}", (unsigned long)s_frames, s_step < s_nsteps ? "true" : "false");
    else if (post && !strcmp(p, "/play")) do_play(r);
    else if (post && !strcmp(p, "/close")) { json(r, 200, "{\"ok\":true}"); s_closing = true; }
    else json(r, 404, "{\"error\":\"The plugin inside this game can't do that. It shows the screens, presses buttons and closes the game.\"}");
#else
    else if (get && !strcmp(p, "/perf")) do_perf(r);
    else if (post && !strcmp(p, "/3d")) do_3d(r);
    else if (post && !strcmp(p, "/play")) do_play(r);
    else if (post && !strcmp(p, "/close")) { json(r, 200, "{\"ok\":true}"); s_closing = true; }
    else json(r, 404, "{\"error\":\"%s is open on the 3DS, not Pocket Post. close_game goes back.\"}", s_name);
#endif
}

static void hang_up(int fd)     // the PC hangs up first; closing before that can lose the end of our answer
{
    char junk[256]; bool done = false, told = false;
    for (u64 from = osGetTime(); !done && !s_quit && osGetTime() - from < 3000; ) {
        if (!told && osGetTime() - from >= 200) { shutdown(fd, SHUT_WR); told = true; }
        if (!wait_fd(fd, POLLIN, 50)) continue;
        int k = recv(fd, junk, sizeof junk, 0);
        done = !k || (k < 0 && !would_wait());
        if (k < 0 && !done) svcSleepThread(20000000LL);
    }
    struct linger now = { 1, 0 };
    if (done) setsockopt(fd, SOL_SOCKET, SO_LINGER, (char *)&now, sizeof now);      // the console only has room for about 64
    closesock(fd);
}

// ---------------------------------------------------------------- the helper's own thread

static void save_log(void)          // so the last lines survive a crash
{
    static char part[LOG_SIZE]; uint32_t n = 0;
    LightLock_Lock(&s_lock);
    if (s_logged - s_saved > LOG_SIZE) s_saved = s_logged - LOG_SIZE;
    while (s_saved < s_logged) part[n++] = s_log[s_saved++ % LOG_SIZE];
    LightLock_Unlock(&s_lock);
    FILE *f = n ? fopen(s_logfile, "ab") : NULL;
    if (f) { fwrite(part, 1, n, f); fclose(f); }
}

#ifndef LISTEN
#define LISTEN INADDR_ANY
#endif
static int open_port(int type)
{
    int one = 1, fd = socket(AF_INET, type, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(PORT) };
    if (fd < 0) return -1;
    a.sin_addr.s_addr = htonl(LISTEN);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (char *)&one, sizeof one);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) || (type == SOCK_STREAM && listen(fd, 4))) { closesock(fd); return -1; }
    return fd;
}

static bool home_network(uint32_t ip)
{
    ip = ntohl(ip);
    return ip >> 24 == 10 || ip >> 20 == 0xAC1 || ip >> 16 == 0xC0A8 || ip >> 16 == 0xA9FE || ip >> 24 == 127;
}

static void net_main(void *x)
{
    static Req r; int tcp = -1, udp = -1; (void)x;
    while (!s_quit) {
        save_log();
        if (tcp < 0) tcp = open_port(SOCK_STREAM);
        if (udp < 0) udp = open_port(SOCK_DGRAM);
        if (tcp < 0) { svcSleepThread(500000000LL); continue; }
        struct pollfd p[2] = { { .fd = tcp, .events = POLLIN }, { .fd = udp, .events = POLLIN } };
        int k = poll(p, udp >= 0 ? 2 : 1, 100);
        if (k < 0 || (p[0].revents & (POLLERR | POLLNVAL))) { closesock(tcp); tcp = -1; svcSleepThread(200000000LL); continue; }     // back from sleep
        struct sockaddr_in from; socklen_t fn = sizeof from;
        if (udp >= 0 && (p[1].revents & POLLIN)) {
            char q[32]; int n = recvfrom(udp, q, sizeof q, 0, (struct sockaddr *)&from, &fn);
            if (n == 11 && !memcmp(q, "POCKETPOST?", 11) && home_network(from.sin_addr.s_addr)) sendto(udp, "POCKETPOST!", 11, 0, (struct sockaddr *)&from, fn);
        }
        if (p[0].revents & POLLIN) {
            fn = sizeof from; int fd = accept(tcp, (struct sockaddr *)&from, &fn);
            if (fd < 0) { closesock(tcp); tcp = -1; continue; }
            memset(&r, 0, sizeof r); r.fd = fd; no_waiting(fd);
            if (home_network(from.sin_addr.s_addr)) serve(&r);
            hang_up(fd);
            if (s_closing) {
#ifndef PP_PLUGIN
                s_back = true;
#endif
                s_close = true;
            }
        }
    }
    save_log();
    if (tcp >= 0) closesock(tcp);
    if (udp >= 0) closesock(udp);
}

static int digit(char c) { return isdigit((unsigned char)c) ? c - '0' : tolower((unsigned char)c) - 'a' + 10; }

static void load_pairs(void)
{
    char key[65]; FILE *f = fopen(HOME "/pairs-2.txt", "r"); s_npairs = 0;
    while (f && s_npairs < 8) {
        Pair *p = &s_pairs[s_npairs]; memset(p, 0, sizeof *p);
        if (fscanf(f, "%16s %64s %*31s", p->id, key) != 2 || strlen(key) != 64 || strspn(key, "0123456789abcdef") != 64) break;
        for (int i = 0; i < 32; i++) p->key[i] = digit(key[i*2]) * 16 + digit(key[i*2+1]);
        s_npairs++;
    }
    if (f) fclose(f);
}

bool pp_start(const char *name)
{
    if (s_on) return true;
    snprintf(s_name, sizeof s_name, "%s", name);
    for (char *c = s_name; *c; c++) if ((unsigned char)*c < 32 || *c == '"' || *c == '\\') *c = ' ';
#ifdef PP_PLUGIN
    if (R_FAILED(svcGetProcessInfo((s64 *)&s_title, CUR_PROCESS_HANDLE, 0x10001))) s_title = 0;     // Luma's addition
#else
    if (R_FAILED(APT_GetProgramID(&s_title))) s_title = 0;
    // Pocket Post leaves a note when it starts a game, and expects to be opened again after it.
    unsigned long long id = 0; FILE *f = fopen(HOME "/launched.txt", "r");
    if (f) { if (fscanf(f, "%16llx", &id) != 1) id = 0; fclose(f); remove(HOME "/launched.txt"); }
    s_back = id && id == s_title;
#endif
    load_pairs();
    if (!s_npairs) return false;
    // The session only has to be new each time, not secret.
    char seed[64]; uint8_t mac[32]; int n = snprintf(seed, sizeof seed, "session %llu %llu", (unsigned long long)svcGetSystemTick(), (unsigned long long)osGetTime());
    hmac_sha256(s_pairs[0].key, 32, (uint8_t *)seed, n, mac);
    for (int i = 0; i < 16; i++) sprintf(s_session + i * 2, "%02x", mac[i]);
    s_soc = memalign(0x1000, 0x40000);
    s_own_soc = s_soc && R_SUCCEEDED(socInit(s_soc, 0x40000));         // fails if the game already uses the network, which is fine
    if (!s_own_soc) { free(s_soc); s_soc = NULL; }
    pp_soc_failed = !s_own_soc;
    make_dir(LOGS); char old[96];
    snprintf(s_logfile, sizeof s_logfile, LOGS "/%016llx" PP_LOG_END ".txt", (unsigned long long)s_title);
    snprintf(old, sizeof old, LOGS "/%016llx" PP_LOG_END "-before.txt", (unsigned long long)s_title);
    remove(old); rename(s_logfile, old);
    s_logged = s_saved = s_count = s_frames = 0; s_last = 0; s_quit = s_close = s_closing = false; s_nsteps = s_step = 0; s_shoot = 0; s_on = true;
    s32 prio = 0x30; svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    s_thread = threadCreate(net_main, NULL, 32 * 1024, prio > 0x19 ? prio - 1 : prio, -2, false);      // just above the game: it sleeps nearly all the time
    if (!s_thread) { s_on = false; if (s_own_soc) { socExit(); free(s_soc); s_soc = NULL; } return false; }
    pp_log("%s started", s_name);
    return true;
}

void pp_stop(void)
{
    if (s_on) {
        s_quit = true; threadJoin(s_thread, U64_MAX); threadFree(s_thread); s_on = false;
        if (s_own_soc) { socExit(); free(s_soc); s_soc = NULL; s_own_soc = false; }
    }
#ifndef PP_PLUGIN
    if (s_back && !aptShouldClose()) aptSetChainloader(POST_ID, MEDIATYPE_SD);     // not when closed from the HOME Menu
#endif
}

#ifdef PP_PLUGIN
bool pp_closing(void) { return s_close; }

// What to hold for the next sixtieth of a second, if anything is being played: buttons, Circle Pad, C-Stick, touch.
bool pp_next_keys(uint32_t *keys, int stick[4], int touch[2])
{
    LightLock_Lock(&s_lock);
    bool on = s_step < s_nsteps;
    if (on) {
        Step *p = &s_steps[s_step];
        *keys = p->keys; stick[0] = p->cx; stick[1] = p->cy; stick[2] = p->sx; stick[3] = p->sy; touch[0] = p->touch_x; touch[1] = p->touch_y;
        s_frames++; if (++s_step_at >= p->frames) { s_step++; s_step_at = 0; }
    }
    LightLock_Unlock(&s_lock);
    return on;
}

// Without a network: leave a picture on the SD card instead. Same layout as /screen.
bool pp_save_shot(int which, const char *path)
{
    LightLock_Lock(&s_lock); bool ok = snap(which); Shot s = s_shot; LightLock_Unlock(&s_lock);
    if (!ok) return false;
    uint8_t h[16] = "PPSC"; h[4] = s.width; h[5] = s.width >> 8; h[6] = s.height; h[8] = s.format; h[12] = s.stride; h[13] = s.stride >> 8;
    FILE *f = fopen(path, "wb"); ok = f && fwrite(h, 1, 16, f) == 16 && fwrite(s.copy, 1, s.size, f) == s.size;
    if (f) fclose(f);
    free(s.copy); return ok;
}
#endif
#endif
