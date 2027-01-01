// The network side: small HTTP server, pairing, files, title list, installs.
// One request per connection, one connection at a time.
// Deleting needs no button press on the console, so the checks here are what stands
// between a mistake and the SD card: see path_protected and title_allowed.
#include "app.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
int test_port(void);
#include <winsock2.h>
#include <ws2tcpip.h>
#define poll WSAPoll
#define closesock closesocket
#define mkdir(p, m) mkdir(p)
#define SHUT_WR SD_SEND
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#define closesock close
#endif

_Static_assert(sizeof(off_t) == 8, "large files need 64-bit offsets");

#define CHUNK (256 * 1024)
#define HEAD_MAX 4096
#define PATH_MAX_ 700
#define PAGE 200

typedef struct { char id[17]; char name[32]; uint8_t key[32]; uint64_t count; } Pair;
typedef struct { char *p; size_t n, cap; bool bad; } Buf;
typedef struct {
    int fd;
    char head[HEAD_MAX + 1];
    char method[8], path[32], *query, target[1600];
    char pair[17], count[24], sign[65];
    uint64_t length;
    bool has_length;
    char asked[1600];           // target again, cut up
} Req;

Shared g;
static Pair s_pairs[MAX_PAIRS];
static int s_npairs, s_wrong;
static char s_session[33];
static uint8_t *s_chunk, *s_next;       // one is written to the card while the other fills
static int s_tcp = -1, s_udp = -1;      // listening

// A transfer the PC gave a ticket can stop partway and carry on, even over a new connection.
static Req *s_main;                     // the request being worked on
static char s_ticket[17];               // empty: this one can't be picked up again
static uint64_t s_got;                  // bytes of it that arrived
static char s_last[17], s_answer[640]; static int s_status;     // how the last one ended, in case the PC missed our answer

// ---------------------------------------------------------------- small helpers

static void hex(const uint8_t *in, int n, char *out)
{
    for (int i = 0; i < n; i++) sprintf(out + i * 2, "%02x", in[i]);
}

static void put(Buf *b, const char *fmt, ...)
{
    va_list a; va_start(a, fmt);
    int need = vsnprintf(NULL, 0, fmt, a); va_end(a);
    if (b->bad || need < 0) return;
    if (b->n + need + 1 > b->cap) {
        size_t cap = (b->n + need + 1) * 2 + 512;
        char *p = realloc(b->p, cap);
        if (!p) { b->bad = true; return; }
        b->p = p; b->cap = cap;
    }
    va_start(a, fmt); vsnprintf(b->p + b->n, need + 1, fmt, a); va_end(a);
    b->n += need;
}

static void put_str(Buf *b, const char *s)
{
    put(b, "\"");
    for (; *s; s++) {
        unsigned char c = *s;
        if (c == '"' || c == '\\') put(b, "\\%c", c);
        else if (c < 32) put(b, "\\u%04x", c);
        else put(b, "%c", c);
    }
    put(b, "\"");
}

static void note(const char *fmt, ...)
{
    char line[64]; va_list a;
    va_start(a, fmt); vsnprintf(line, sizeof line, fmt, a); va_end(a);
    for (size_t i = strlen(line); i && ((unsigned char)line[i - 1] & 0x80) && strlen(line) == sizeof line - 1; i--) line[i - 1] = 0;
    pl_lock();
    memmove(g.log[1], g.log[0], sizeof g.log[0] * (LOG_LINES - 1));
    strcpy(g.log[0], line);
    pl_unlock();
}

static void job_begin(JobKind k, const char *name, uint64_t total)
{
    pl_lock();
    snprintf(g.job_name, sizeof g.job_name, "%.60s", name);
    g.pause = false; g.held = HELD_NO; g.can_pause = s_ticket[0]; s_got = 0;
    g.job_done = 0; g.job_total = total; g.job_start = pl_ms(); g.cancel = false; g.job = k;
    pl_unlock();
}

static void job_end(bool ok)
{
    pl_lock();
    g.job = JOB_NONE; g.can_pause = g.pause = false; g.held = HELD_NO;
    if (ok) { g.happy_at = pl_ms(); g.sad_at = 0; } else { g.sad_at = pl_ms(); g.happy_at = 0; }
    pl_unlock();
}

static const char *base(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }

// ---------------------------------------------------------------- sockets

static uint64_t s_launch;        // starts once the PC has our whole answer, because starting it closes us

static bool wait_fd(int fd, int ev, int ms)
{
    struct pollfd p = { .fd = fd, .events = ev };
    return poll(&p, 1, ms) > 0 && (p.revents & (ev | POLLHUP | POLLERR));
}

static void no_waiting(int fd)      // so a read or write returns at once and we only wait when there is nothing to do
{
#ifdef _WIN32
    u_long on = 1; ioctlsocket(fd, FIONBIO, &on);
#else
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
#endif
}

static bool would_wait(void)
{
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

static int recv_some(int fd, void *buf, int n)
{
    for (int waited = 0; waited < 20000; waited += 250) {
        if (g.quit || g.cancel) return -1;
        int k = recv(fd, buf, n, 0);
        if (k >= 0 || !would_wait()) return k;
        if (wait_fd(fd, POLLIN, 250)) waited -= 250;        // something came, so this wasn't a wait
    }
    return -1;
}

static bool send_all(int fd, const void *data, size_t n)
{
    const char *p = data;
    if (fd < 0) return false;
    while (n) {
        int waited = 0;
        while (!wait_fd(fd, POLLOUT, 250)) if (g.quit || g.cancel || (waited += 250) >= 20000) return false;
        int r = send(fd, p, n > 32768 ? 32768 : (int)n, 0);
        if (r < 0) {
            if (would_wait()) continue;
            return false;
        }
        p += r; n -= r;
    }
    return true;
}

static void reply(Req *r, int status, const char *body, size_t n)
{
    char h[160];
    if (r == s_main && s_ticket[0] && status != 202 && n < sizeof s_answer) { strcpy(s_last, s_ticket); memcpy(s_answer, body, n); s_answer[n] = 0; s_status = status; }
    int k = snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
                     status, status < 300 ? "OK" : "Refused", (unsigned)n);
    if (send_all(r->fd, h, k)) send_all(r->fd, body, n);
}

static void fail(Req *r, int status, const char *fmt, ...)
{
    char msg[256]; Buf b = {0}; va_list a;
    va_start(a, fmt); vsnprintf(msg, sizeof msg, fmt, a); va_end(a);
    put(&b, "{\"error\":"); put_str(&b, msg); put(&b, "}");
    if (b.p) reply(r, status, b.p, b.n);
    free(b.p);
}

static void reply_buf(Req *r, Buf *b)
{
    if (b->bad) fail(r, 500, "The console ran out of memory for this answer.");
    else reply(r, 200, b->p, b->n);
    free(b->p);
}

// The PC waits for this before it sends a file, so a refusal costs nothing.
static bool go_ahead(Req *r) { return send_all(r->fd, "HTTP/1.1 100 Continue\r\n\r\n", 25); }

// ---------------------------------------------------------------- request reading

static int unhex(char c) { return isdigit((unsigned char)c) ? c - '0' : isxdigit((unsigned char)c) ? tolower((unsigned char)c) - 'a' + 10 : -1; }

static bool param(Req *r, const char *name, char *out, size_t cap)
{
    size_t k = strlen(name), n = 0;
    for (const char *q = r->query; q && *q; ) {
        const char *end = strchr(q, '&'); if (!end) end = q + strlen(q);
        if (!strncmp(q, name, k) && q[k] == '=') {
            for (q += k + 1; q < end; q++) {
                int c = (unsigned char)*q;
                if (c == '%') {
                    if (end - q < 3 || unhex(q[1]) < 0 || unhex(q[2]) < 0) return false;
                    c = unhex(q[1]) * 16 + unhex(q[2]); q += 2;
                }
                if (!c || n + 1 >= cap) return false;
                out[n++] = c;
            }
            out[n] = 0; return true;
        }
        q = *end ? end + 1 : end;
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
    int n = 0; char len[24] = "";
    uint64_t until = pl_ms() + 5000;
    while (!strstr(r->head, "\r\n\r\n")) {
        if (n == HEAD_MAX || pl_ms() > until || g.quit) return false;
        if (!wait_fd(r->fd, POLLIN, 250)) continue;
        int k = recv(r->fd, r->head + n, 1, 0);     // byte by byte so none of the body is swallowed
        if (k < 0 && would_wait()) continue;
        if (k <= 0) return false;
        n += k; r->head[n] = 0;
    }
    char *line = r->head, *end = strstr(line, "\r\n"); *end = 0;
    if (sscanf(line, "%7s %1599s", r->method, r->target) != 2) return false;
    char *q = r->asked; strcpy(q, r->target);
    char *mark = strchr(q, '?'); if (mark) *mark++ = 0;
    r->query = mark; snprintf(r->path, sizeof r->path, "%s", q);
    for (line = end + 2; (end = strstr(line, "\r\n")) && end != line; line = end + 2) {
        *end = 0;
        header(line, "content-length", len, sizeof len);
        header(line, "x-pair", r->pair, sizeof r->pair);
        header(line, "x-count", r->count, sizeof r->count);
        header(line, "x-sign", r->sign, sizeof r->sign);
    }
    if (len[0]) {
        char *e; r->length = strtoull(len, &e, 10); r->has_length = true;
        if (*e || !isdigit((unsigned char)len[0])) return false;
    }
    return true;
}

// ---------------------------------------------------------------- pairing

static void new_code(void)
{
    uint32_t v = 0; char c[16];
    if (!pl_random(&v, sizeof v)) c[0] = 0;         // no code means pairing is off
    else snprintf(c, sizeof c, "%06u", (unsigned)(v % 1000000));
    s_wrong = 0;
    pl_lock(); snprintf(g.code, sizeof g.code, "%.6s", c); pl_unlock();
}

static void pairs_file(char *out, size_t n) { snprintf(out, n, "%s" APP_DIR "/pairs-2.txt", pl_root()); }

static void pairs_load(void)
{
    char f[PATH_MAX_], key[65];
    snprintf(f, sizeof f, "%s" APP_DIR "/pairs.txt", pl_root()); remove(f);     // before 0.2.0 keys were sent over Wi-Fi, so those pairings end
    pairs_file(f, sizeof f);
    FILE *in = fopen(f, "r");
    s_npairs = 0;
    while (in && s_npairs < MAX_PAIRS) {
        Pair *p = &s_pairs[s_npairs]; memset(p, 0, sizeof *p);
        if (fscanf(in, "%16s %64s %31s", p->id, key, p->name) != 3 || strlen(key) != 64) break;
        for (int i = 0; i < 32; i++) p->key[i] = unhex(key[i*2]) * 16 + unhex(key[i*2+1]);
        s_npairs++;
    }
    if (in) fclose(in);
    g.pairs = s_npairs;
}

static bool pairs_save(void)
{
    char f[PATH_MAX_], key[65]; pairs_file(f, sizeof f);
    FILE *out = fopen(f, "w"); if (!out) return false;
    for (int i = 0; i < s_npairs; i++) { hex(s_pairs[i].key, 32, key); fprintf(out, "%s %s %s\n", s_pairs[i].id, key, s_pairs[i].name); }
    g.pairs = s_npairs;
    return fclose(out) == 0;
}

static struct { bool on; uint8_t key[32]; } s_try;      // one pairing attempt, between its two steps

static bool take_hex(Req *r, const char *name, uint8_t out[32])
{
    char t[80] = ""; param(r, name, t, sizeof t);
    if (strlen(t) != 64) return false;
    for (int i = 0; i < 64; i++) if (!isxdigit((unsigned char)t[i])) return false;
    for (int i = 0; i < 32; i++) out[i] = unhex(tolower((unsigned char)t[i*2])) * 16 + unhex(tolower((unsigned char)t[i*2+1]));
    return true;
}

static void derive(const uint8_t key[32], const char *what, const char *detail, uint8_t out[32])
{
    char m[200]; int n = snprintf(m, sizeof m, "%s %s", what, detail);
    hmac_sha256(key, 32, (uint8_t *)m, n, out);
}

// Step 1 swaps public values. Step 2 proves the PC knew the code, asks the person, then
// proves the same back. The key itself is worked out on both sides and never sent.
static void do_pair(Req *r)
{
    char name[32] = "", raw[128] = "", hexed[65]; uint8_t theirs[32], proof[32], want[32];
    if (take_hex(r, "y", theirs)) {
        static const char label[] = "Pocket Post pairing 2: key";
        uint8_t secret[32], point[32], all[96];
        s_try.on = false;
        if (!g.code[0] || !pl_random(secret, 32)) { fail(r, 500, "The 3DS could not make a key."); return; }
        pake_point(g.code, point);
        x25519(all + 64, secret, point); memcpy(all + 32, theirs, 32);
        if (!x25519(all, secret, theirs)) { fail(r, 400, "That pairing request is not valid."); return; }
        hmac_sha256((const uint8_t *)label, sizeof label - 1, all, 96, s_try.key);
        s_try.on = true; hex(all + 64, 32, hexed);
        memset(secret, 0, sizeof secret); memset(all, 0, 32);
        Buf b = {0}; put(&b, "{\"y\":\"%s\"}", hexed); reply_buf(r, &b); return;
    }
    if (!take_hex(r, "proof", proof)) { fail(r, 400, "Pocket Post on the PC is older than the one on the 3DS. Update the PC part, then pair again."); return; }
    if (!s_try.on) { fail(r, 409, "Pairing has to start again."); return; }
    s_try.on = false;                                   // one guess per attempt
    param(r, "name", raw, sizeof raw);
    derive(s_try.key, "pc", raw, want);
    int diff = 0, n = 0; for (int i = 0; i < 32; i++) diff |= want[i] ^ proof[i];
    if (diff) {
        if (++s_wrong >= 5) new_code();
        pl_sleep(500);
        fail(r, 403, "That isn't the code on the 3DS screen. After five wrong tries the code changes.");
        return;
    }
    for (char *c = raw; *c && n < 24; c++) if (isalnum((unsigned char)*c) || *c == '-' || *c == '_') name[n++] = *c;
    if (!n) strcpy(name, "PC");
    if (s_npairs == MAX_PAIRS) { fail(r, 409, "The 3DS already knows %d PCs. Press L + Y on it to forget them.", MAX_PAIRS); return; }
    pl_lock(); bool busy = g.ask != ASK_NONE; if (!busy) { strcpy(g.ask_name, name); g.ask_what = 0; g.ask = ASK_WAITING; } pl_unlock();
    if (busy) { fail(r, 409, "The 3DS is already asking something. Answer that first."); return; }
    for (int i = 0; i < 600 && g.ask == ASK_WAITING && !g.quit; i++) pl_sleep(100);
    pl_lock(); bool yes = g.ask == ASK_YES; g.ask = ASK_NONE; pl_unlock();
    new_code();
    if (!yes) { fail(r, 403, "Pairing was not accepted on the 3DS."); return; }
    Pair *p = &s_pairs[s_npairs]; uint8_t id[8];
    memset(p, 0, sizeof *p);
    if (!pl_random(id, 8)) { fail(r, 500, "The 3DS could not make a key."); return; }
    hex(id, 8, p->id); strcpy(p->name, name);
    derive(s_try.key, "pair", p->id, p->key); derive(s_try.key, "3ds", p->id, want); hex(want, 32, hexed);
    memset(&s_try, 0, sizeof s_try);
    s_npairs++;
    if (!pairs_save()) { s_npairs--; g.pairs = s_npairs; fail(r, 500, "The 3DS could not save the pairing to its SD card."); return; }
    Buf b = {0}; put(&b, "{\"id\":\"%s\",\"proof\":\"%s\"}", p->id, hexed);
    note("Paired with %s", name);
    pl_lock(); g.happy_at = pl_ms(); g.last_contact = g.happy_at; pl_unlock();
    reply_buf(r, &b);
}

// Signature covers method, target, a rising number, the length and this run's
// session, so a recorded request cannot be played back.
static Pair *allowed(Req *r)
{
    char msg[1800], want[65]; uint8_t mac[32]; char *e;
    uint64_t count = strtoull(r->count, &e, 10);
    if (*e || !r->count[0] || strlen(r->sign) != 64) return NULL;
    for (int i = 0; i < s_npairs; i++) {
        Pair *p = &s_pairs[i];
        if (strcmp(p->id, r->pair)) continue;
        int n = snprintf(msg, sizeof msg, "%s\n%s\n%s\n%llu\n%s", r->method, r->target, r->count, (unsigned long long)r->length, s_session);
        hmac_sha256(p->key, 32, (uint8_t *)msg, n, mac); hex(mac, 32, want);
        int diff = 0; for (int k = 0; k < 64; k++) diff |= want[k] ^ r->sign[k];
        if (diff || count <= p->count) return NULL;
        p->count = count; return p;
    }
    return NULL;
}

// ---------------------------------------------------------------- paths

bool path_ok(const char *p)
{
    if (p[0] != '/' || strlen(p) >= PATH_MAX_ - 80) return false;
    if (!p[1]) return true;
    for (const char *s = p; *s; ) {
        const char *c = s + 1, *e = strchr(c, '/'); if (!e) e = c + strlen(c);
        if (e == c || e[-1] == '.' || e[-1] == ' ') return false;       // covers "", ".", ".." and names FAT would trim
        for (; c < e; c++) if ((unsigned char)*c < 32 || strchr("\\:*?\"<>|", *c)) return false;
        s = e;
    }
    return true;
}

static bool within(const char *p, const char *top)
{
    size_t i = 0;
    for (; top[i]; i++) if (tolower((unsigned char)p[i]) != tolower((unsigned char)top[i])) return false;
    return !p[i] || p[i] == '/';
}

static bool below(const char *p, const char *top) { return within(p, top) && p[strlen(top)] == '/'; }

// Places where a mistake could stop the console starting, lose games, or break pairing.
bool path_protected(const char *p)
{
    static const char *const open[] = { "/luma/titles", "/luma/dumps", "/luma/screenshots", "/luma/plugins" };
    static const char *const keep[] = { "/Nintendo 3DS", APP_DIR }, *const boot[] = { "/luma", "/gm9", "/boot.firm", "/boot.3dsx" };
    if (!p[1]) return true;
    for (const char *t = strchr(p, '~'); t; t = strchr(t + 1, '~')) if (isdigit((unsigned char)t[1])) return true;  // FAT short names
    for (size_t i = 0; i < sizeof open / sizeof *open; i++) if (below(p, open[i])) return false;     // patches, crash dumps, screenshots
    for (size_t i = 0; i < sizeof keep / sizeof *keep; i++) if (within(p, keep[i]) || within(keep[i], p)) return true;
    if (!g.allow[SW_BOOT]) for (size_t i = 0; i < sizeof boot / sizeof *boot; i++) if (within(p, boot[i])) return true;
    return false;
}

static void refuse(Req *r, const char *p)
{
    bool was = g.allow[SW_BOOT]; g.allow[SW_BOOT] = true; bool opens = !path_protected(p); g.allow[SW_BOOT] = was;    // would the switch make the difference?
    if (opens) fail(r, 403, "%s is protected. The Start-up files switch on the 3DS (SELECT) unlocks it until Pocket Post closes.", p);
    else fail(r, 403, "%s is protected: Pocket Post never changes it.", p);
}

// Even with the start-up switch on, these are never deleted or moved: the 3DS starts from them. The file can still be replaced.
bool never_removed(const char *p) { return !strcasecmp(p, "/boot.firm") || !strcasecmp(p, "/luma"); }

static bool take_path(Req *r, const char *name, char *rel, char *full)
{
    if (!param(r, name, rel, PATH_MAX_) || !path_ok(rel)) { fail(r, 400, "Give a full SD card path like /cias/game.cia."); return false; }
    snprintf(full, PATH_MAX_, "%s%s", pl_root(), rel);
    return true;
}

static bool exists(const char *full) { struct stat st; return stat(full, &st) == 0; }

static bool writable(Req *r, const char *rel, const char *full)
{
    if (path_protected(rel)) { refuse(r, rel); return false; }
    if (exists(full)) { fail(r, 409, "%s already exists, so nothing was changed.", rel); return false; }
    return true;
}

// ---------------------------------------------------------------- files

static void do_files(Req *r)
{
    char rel[PATH_MAX_], full[PATH_MAX_], one[PATH_MAX_ + 260], num[12] = "0";
    if (!take_path(r, "path", rel, full)) return;
    param(r, "offset", num, sizeof num);
    int from = atoi(num), i = 0, shown = 0; bool more = false;
    DIR *d = opendir(full);
    if (!d) { fail(r, 404, "There is no folder %s.", rel); return; }
    Buf b = {0}; put(&b, "{\"path\":"); put_str(&b, rel); put(&b, ",\"items\":[");
    for (struct dirent *e; (e = readdir(d)); ) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || i++ < from) continue;
        if (shown == PAGE) { more = true; break; }
        struct stat st = {0};
        snprintf(one, sizeof one, "%s%s%s", full, rel[1] ? "/" : "", e->d_name);
        bool ok = stat(one, &st) == 0;
        put(&b, "%s{\"name\":", shown++ ? "," : ""); put_str(&b, e->d_name);
        if (ok && S_ISDIR(st.st_mode)) put(&b, ",\"folder\":true}");
        else put(&b, ",\"size\":%lld,\"modified\":%lld}", ok ? (long long)st.st_size : -1LL, ok ? (long long)st.st_mtime : 0LL);
    }
    closedir(d);
    put(&b, "],\"more\":%s,\"next\":%d,\"free\":%llu}", more ? "true" : "false", from + shown, (unsigned long long)pl_free_space());
    reply_buf(r, &b);
}

static bool has(const char *name, const char *want)
{
    for (; *name; name++) {
        size_t i = 0;
        while (want[i] && tolower((unsigned char)name[i]) == tolower((unsigned char)want[i])) i++;
        if (!want[i]) return true;
    }
    return false;
}

typedef struct { Buf b; char q[64]; int found, seen; uint64_t until; bool cut; } Find;

static void find_in(Find *f, char *full, int depth)
{
    DIR *d = opendir(full); if (!d) return;
    size_t n = strlen(full), root = strlen(pl_root());
    for (struct dirent *e; (e = readdir(d)); ) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (f->found >= 200 || f->seen++ > 20000 || pl_ms() > f->until || g.quit) { f->cut = true; break; }
        if (n + strlen(e->d_name) + 2 > PATH_MAX_) { f->cut = true; continue; }
        snprintf(full + n, PATH_MAX_ - n, "%s%s", full[n - 1] == '/' ? "" : "/", e->d_name);
        struct stat st = {0}; bool dir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
        if (has(e->d_name, f->q)) {
            put(&f->b, "%s{\"path\":", f->found++ ? "," : ""); put_str(&f->b, full + root);
            if (dir) put(&f->b, ",\"folder\":true}"); else put(&f->b, ",\"size\":%lld}", (long long)st.st_size);
        }
        // The installed-games folder is huge and all encrypted, so searches skip it.
        if (dir && !within(full + root, "/Nintendo 3DS")) { if (depth < 12) find_in(f, full, depth + 1); else f->cut = true; }
        full[n] = 0;
    }
    closedir(d);
}

static void do_search(Req *r)
{
    char rel[PATH_MAX_], full[PATH_MAX_]; Find f = { .until = pl_ms() + 20000 };
    if (!take_path(r, "path", rel, full)) return;
    if (!param(r, "q", f.q, sizeof f.q) || !f.q[0]) { fail(r, 400, "Say what to look for."); return; }
    put(&f.b, "{\"items\":[");
    find_in(&f, full, 0);
    put(&f.b, "],\"cut_short\":%s}", f.cut ? "true" : "false");
    reply_buf(r, &f.b);
}

static void do_get(Req *r)
{
    char rel[PATH_MAX_], full[PATH_MAX_], h[160], some[24]; struct stat st;
    if (!take_path(r, "path", rel, full)) return;
    if (within(rel, APP_DIR)) { fail(r, 403, "That folder holds the pairing keys and is never sent."); return; }
    if (stat(full, &st) || S_ISDIR(st.st_mode)) { fail(r, 404, "There is no file %s.", rel); return; }
    FILE *in = fopen(full, "rb");
    if (!in) { fail(r, 500, "The 3DS could not open %s.", rel); return; }
    setvbuf(in, NULL, _IONBF, 0);
    bool part = param(r, "length", some, sizeof some);      // just the start: a look, so the panda doesn't make a delivery of it
    if (part) { unsigned long long n = strtoull(some, NULL, 10); if (n < (unsigned long long)st.st_size) st.st_size = n; }
    else job_begin(JOB_SEND, base(rel), st.st_size);
    int k = snprintf(h, sizeof h, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %lld\r\nConnection: close\r\n\r\n", (long long)st.st_size);
    bool ok = send_all(r->fd, h, k); uint64_t left = st.st_size;
    while (ok && left) {
        size_t n = fread(s_chunk, 1, left > CHUNK ? CHUNK : left, in);
        ok = n && send_all(r->fd, s_chunk, n);
        left -= n; if (!part) g.job_done += n;
    }
    fclose(in);
    if (part) return;
    job_end(ok);
    note(ok ? "Sent %s" : "Stopped sending %s", base(rel));
}

typedef struct { Req *r; FILE *f; } Source;
typedef struct { int files; uint64_t bytes; const char *why; } Tally;

static bool caller(Req *r, int ms);
static bool read_request(Req *r);
static void answer(Req *r);
static void hang_up(int fd);
#define HOLD_MS (15 * 60000)        // how long an unfinished transfer waits for a PC that went away

// Someone called in the middle of a transfer. True if it was the PC carrying on with it, over this new connection.
static bool aside(Req *c)
{
    char t[17] = "", from[24] = "", *e;
    if (read_request(c)) {
        param(c, "ticket", t, sizeof t); param(c, "from", from, sizeof from);
        if (strcmp(c->path, "/resume") || strcmp(t, s_ticket)) answer(c);
        else if (!allowed(c)) fail(c, 401, "This PC is not paired with the 3DS.");
        else if (g.held != HELD_LOST) fail(c, 409, g.pause ? "It is still paused." : "It is still arriving.");
        else if (!from[0] || strtoull(from, &e, 10) != s_got || *e || !c->has_length || c->length != g.job_total - s_got) fail(c, 409, "It stopped at another place.");
        else if (go_ahead(c)) { pl_lock(); g.last_contact = pl_ms(); pl_unlock(); return true; }
    }
    hang_up(c->fd);
    return false;
}

// Paused, or the connection is gone: keep what we have and wait for more.
static bool hold(Req *r)
{
    static Req c; uint64_t began = pl_ms(), since = began; bool back = false;
    pl_lock(); g.held = g.pause ? HELD_PAUSED : HELD_LOST; pl_unlock();
    if (g.pause) { reply(r, 202, "{\"paused\":true}", 15); hang_up(r->fd); } else if (r->fd >= 0) closesock(r->fd);
    r->fd = -1;
    while (!back && !g.cancel && !g.quit) {
        if (g.pause) since = pl_ms();
        else if (pl_ms() - since > HOLD_MS) break;
        pl_lock(); g.held = g.pause ? HELD_PAUSED : HELD_LOST; pl_unlock();
        if (caller(&c, 250)) back = aside(&c);
    }
    if (back) r->fd = c.fd;
    pl_lock(); g.held = HELD_NO; g.job_start += pl_ms() - began; pl_unlock();      // so the speed shown leaves the wait out
    return back;
}

static int recv_held(Req *r, void *buf, int n)
{
    static Req c; int waited = 0;
    while (!g.cancel && !g.quit) {
        int k = -1; bool quiet = false;
        if (!g.pause && r->fd >= 0) {
            if (caller(&c, 0)) aside(&c);
            k = recv(r->fd, buf, n, 0);
            if (k > 0) { s_got += k; return k; }
            quiet = k < 0 && would_wait();
            if (quiet && wait_fd(r->fd, POLLIN, 250)) { waited = 0; continue; }
            if (quiet && (waited += 250) < 20000) continue;
        }
        waited = 0;
        if (!hold(r)) return -1;
    }
    return -1;
}

static bool fill(Source *s, uint8_t *to, size_t n)
{
    while (n) {
        int k = s->f ? (g.cancel || g.quit ? 0 : (int)fread(to, 1, n, s->f)) : s_ticket[0] ? recv_held(s->r, to, n > 65536 ? 65536 : (int)n) : recv_some(s->r->fd, to, n > 65536 ? 65536 : (int)n);
        if (k <= 0) return false;
        to += k; n -= k;
    }
    return true;
}

typedef struct { FILE *f; const uint8_t *d; size_t n; uint64_t at; int32_t err; uint32_t ms; } Write;

static void write_out(void *x)
{
    Write *w = x; uint64_t t = pl_ms();
    w->err = w->f ? (fwrite(w->d, 1, w->n, w->f) == w->n ? 0 : -1) : pl_install_write(w->at, w->d, w->n);
    w->ms = pl_ms() - t;
}

// Moves `total` bytes to a file, or to the open install when f is NULL. The first
// `have` bytes are already in s_chunk. Returns what went wrong; *err is the console's reason.
static const char *pour(Source *s, FILE *f, uint64_t total, size_t have, int32_t *err, uint64_t *card)
{
    uint64_t at = 0; size_t n = have; *err = 0; *card = 0;
    if (!n && total) { n = total > CHUNK ? CHUNK : total; if (!fill(s, s_chunk, n)) return g.cancel ? "Stopped on the 3DS." : "The connection dropped."; }
    while (at < total) {
        Write w = { f, s_chunk, n, at, 0, 0 };
        uint64_t left = total - at - n; size_t next = left > CHUNK ? CHUNK : left;
        void *t = next ? pl_task(write_out, &w) : NULL;
        if (!t) write_out(&w);
        bool ok = !next || fill(s, s_next, next);
        if (t) pl_task_wait(t);
        *card += w.ms;
        if (w.err) { *err = w.err; return "The 3DS could not write it."; }
        at += n; g.job_done = at;
        if (!ok) return g.cancel ? "Stopped on the 3DS." : "The connection dropped.";
        uint8_t *swap = s_chunk; s_chunk = s_next; s_next = swap; n = next;
    }
    return NULL;
}

static void do_put(Req *r)
{
    char rel[PATH_MAX_], full[PATH_MAX_], tmp[PATH_MAX_];
    char flag[4] = ""; struct stat st;
    if (!take_path(r, "path", rel, full)) return;
    param(r, "overwrite", flag, sizeof flag);
    bool over = !strcmp(flag, "1") && !path_protected(rel) && stat(full, &st) == 0 && !S_ISDIR(st.st_mode);
    if (!over && !writable(r, rel, full)) return;
    if (!r->has_length || r->length >= 0xFFFFFFFFULL) { fail(r, 400, "The SD card holds files up to 4 GB."); return; }
    if (r->length + (16 << 20) > pl_free_space()) { fail(r, 507, "There is not enough free space on the SD card."); return; }
    snprintf(tmp, sizeof tmp, "%s" APP_DIR "/incoming.part", pl_root());     // ours, moved into place once complete
    FILE *out = fopen(tmp, "wb");
    if (!out) { fail(r, 500, "The 3DS could not write to its SD card."); return; }
    setvbuf(out, NULL, _IONBF, 0);
    if (ftruncate(fileno(out), r->length)) rewind(out);          // room for all of it now, so the card isn't searched for space with every write; fine if refused
    param(r, "ticket", s_ticket, sizeof s_ticket);
    job_begin(JOB_RECEIVE, base(rel), r->length);
    Source s = { r, NULL }; const char *why = NULL; uint64_t card = 0, began = pl_ms();
    int32_t err;
    why = go_ahead(r) ? pour(&s, out, r->length, 0, &err, &card) : "The connection dropped.";
    if (fclose(out) && !why) why = "The 3DS could not write to its SD card.";
    if (!why && over && remove(full)) why = "The old file could not be replaced.";
    if (!why && rename(tmp, full)) why = "The file arrived but could not be put there. Does the folder exist?";
    if (why) remove(tmp);
    g.cancel = false; job_end(!why);
    if (why) { note("%.40s didn't arrive", base(rel)); fail(r, 500, "%s", why); return; }
    note("Received %s", base(rel));
    Buf b = {0}; put(&b, "{\"ok\":true,\"path\":"); put_str(&b, rel); put(&b, ",\"ms\":%u,\"card_ms\":%u}", (unsigned)(pl_ms() - began), (unsigned)card); reply_buf(r, &b);
}

static void do_mkdir(Req *r)
{
    char rel[PATH_MAX_], full[PATH_MAX_];
    if (!take_path(r, "path", rel, full)) return;
    bool luma = within("/luma/titles", rel) && within(rel, "/luma/titles");      // patches need this one to exist
    if (luma ? exists(full) : !writable(r, rel, full)) { if (luma) fail(r, 409, "%s already exists.", rel); return; }
    if (mkdir(full, 0777)) { fail(r, 500, "Could not make %s. Does the folder above it exist?", rel); return; }
    note("New folder %s", base(rel)); reply(r, 200, "{\"ok\":true}", 11);
}

static void do_rename(Req *r)
{
    char a[PATH_MAX_], fa[PATH_MAX_], b[PATH_MAX_], fb[PATH_MAX_];
    if (!take_path(r, "from", a, fa) || !take_path(r, "to", b, fb)) return;
    if (path_protected(a)) { refuse(r, a); return; }
    if (never_removed(a)) { fail(r, 403, "The 3DS starts from %s, so Pocket Post only ever replaces it.", a); return; }
    if (!exists(fa)) { fail(r, 404, "There is no %s.", a); return; }
    if (!writable(r, b, fb)) return;
    if (within(b, a)) { fail(r, 400, "A folder can't go inside itself."); return; }
    if (rename(fa, fb)) { fail(r, 500, "The 3DS could not move %s.", a); return; }
    note("Moved %s", base(b)); reply(r, 200, "{\"ok\":true}", 11);
}

// ---------------------------------------------------------------- titles

bool title_allowed(uint64_t id)
{
    uint32_t high = id >> 32;       // games and apps, demos, updates, add-on content; nothing of the system's
    return high == 0x00040000 || high == 0x00040002 || high == 0x0004000E || high == 0x0004008C;
}

// Reading a title's name means opening its icon, which takes about a sixth of a second. So names are kept, also between
// starts, and read again only when a title's size or version changes or it is installed from here.
#define MOST_NAMES 1000
static Title *s_names; static int s_nnames; static bool s_names_read, s_names_new;
typedef struct { char magic[8]; uint32_t each, n; } NamesHead;

static void names_path(char *p, size_t n) { snprintf(p, n, "%s" APP_DIR "/names.bin", pl_root()); }

static void names_load(void)
{
    if (s_names_read) return;
    s_names_read = true;
    if (!(s_names = calloc(MOST_NAMES, sizeof *s_names))) return;
    char p[PATH_MAX_]; names_path(p, sizeof p); NamesHead h; struct stat st;
    FILE *f = fopen(p, "rb"); if (!f) return;
    if (fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, "PPNAMES1", 8) && h.each == sizeof(Title) && h.n <= MOST_NAMES && !stat(p, &st)
        && (uint64_t)st.st_size == sizeof h + (uint64_t)h.n * sizeof(Title) && fread(s_names, sizeof(Title), h.n, f) == h.n) s_nnames = h.n;
    fclose(f);
    for (int i = 0; i < s_nnames; i++) { Title *t = &s_names[i]; t->name[sizeof t->name - 1] = t->publisher[sizeof t->publisher - 1] = t->code[sizeof t->code - 1] = 0; }
}

static void names_save(void)
{
    if (!s_names_new || !s_names) return;
    char p[PATH_MAX_]; names_path(p, sizeof p); NamesHead h = { "", sizeof(Title), s_nnames }; memcpy(h.magic, "PPNAMES1", 8);
    FILE *f = fopen(p, "wb"); if (!f) return;
    bool ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(s_names, sizeof(Title), s_nnames, f) == (size_t)s_nnames;
    if (fclose(f) || !ok) remove(p); else s_names_new = false;
}

static void names_forget(uint64_t id)
{
    names_load();
    for (int i = 0; i < s_nnames; i++) if (s_names[i].id == id) { s_names[i--] = s_names[--s_nnames]; s_names_new = true; }
    names_save();
}

static bool title_at(int i, Title *t)
{
    Title b;
    names_load();
    if (!pl_title_brief(i, &b)) return false;
    for (int k = 0; k < s_nnames; k++) if (s_names[k].id == b.id) {
        if (s_names[k].size == b.size && s_names[k].version == b.version) { *t = s_names[k]; return true; }
        s_names[k] = s_names[--s_nnames]; break;
    }
    if (!pl_title(i, t)) return false;
    if (s_names && !t->name_error) { if (s_nnames == MOST_NAMES) s_nnames = 0; s_names[s_nnames++] = *t; s_names_new = true; }
    return true;
}

static void do_titles(Req *r)
{
    int n = pl_title_count(), shown = 0; Title t;
    if (n < 0) { fail(r, 500, "The 3DS would not list its titles."); return; }
    Buf b = {0}; put(&b, "{\"titles\":[");
    for (int i = 0; i < n; i++) {
        if (!title_at(i, &t)) continue;
        uint32_t high = t.id >> 32;
        put(&b, "%s{\"id\":\"%016llx\",\"kind\":\"%s\",\"name\":", shown++ ? "," : "", (unsigned long long)t.id,
            high == 0x00040000 ? "app" : high == 0x00040002 ? "demo" : high == 0x0004000E ? "update" : high == 0x0004008C ? "add-on" : "other");
        put_str(&b, t.name); put(&b, ",\"publisher\":"); put_str(&b, t.publisher);
        put(&b, ",\"product_code\":"); put_str(&b, t.code); if (t.name_error) put(&b, ",\"name_error\":\"%08lX\"", (unsigned long)t.name_error);
        put(&b, ",\"version\":%u,\"size\":%llu}", t.version, (unsigned long long)t.size);
    }
    names_save();
    put(&b, "],\"free\":%llu}", (unsigned long long)pl_free_space());
    reply_buf(r, &b);
}

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t up64(uint32_t v) { return (v + 63) & ~63u; }

static uint32_t sig_size(const uint8_t *p)
{
    switch (be32(p)) {
    case 0x10000: case 0x10003: return 0x240;
    case 0x10001: case 0x10004: return 0x140;
    case 0x10002: case 0x10005: return 0x80;
    }
    return 0;
}

// Reads the title id out of the start of a CIA. Returns what is wrong, or NULL.
const char *cia_check(const uint8_t *d, size_t n, uint64_t total, uint64_t *id)
{
    static const char bad[] = "That is not a complete CIA file.";
    if (n < 0x2040 || le32(d) != 0x2020) return bad;
    uint32_t cert = le32(d + 8), tik = le32(d + 12), tmd = le32(d + 16);
    if (cert > 0x8000 || tik > 0x8000 || tmd > 0x400000) return bad;
    uint64_t content = le32(d + 24) | (uint64_t)le32(d + 28) << 32;
    uint32_t at_tik = 0x2040 + up64(cert), at_tmd = at_tik + up64(tik), sig;
    if (content > 0xFFFFFFFFULL || at_tmd + (uint64_t)up64(tmd) + content > total) return bad;
    if (at_tmd + 0x240 + 0x54 > n || at_tik + 0x240 + 0xA4 > n) return bad;
    if (!(sig = sig_size(d + at_tik))) return bad;
    const uint8_t *a = d + at_tik + sig + 0x9C;
    if (!(sig = sig_size(d + at_tmd))) return bad;
    const uint8_t *b = d + at_tmd + sig + 0x4C;
    if (memcmp(a, b, 8)) return "This CIA's ticket and contents name different titles.";
    *id = (uint64_t)be32(b) << 32 | be32(b + 4);
    if (!title_allowed(*id)) return "This CIA is a system title. Pocket Post only installs games and apps to the SD card.";
    return NULL;
}

static SaveState backup(SaveKind kind, uint64_t id, char *rel, Tally *t);

// replace: 1 lets the console overwrite the old version, which stays if anything fails.
// 2 removes it first, for when the console won't; its save is backed up before that.
static void install(Req *r, Source *s, uint64_t total, const char *name)
{
    char flag[4] = "", rel[PATH_MAX_] = ""; uint64_t id = 0, card = 0, began = pl_ms(); const char *why = NULL, *step = "starting"; int32_t err = 0;
    bool open = false, there = false, gone = false; int status = 400;
    param(r, "replace", flag, sizeof flag);
    if (total < 0x2040) { fail(r, 400, "That is not a complete CIA file."); return; }
    if (total + (32 << 20) > pl_free_space()) { fail(r, 507, "There is not enough free space on the SD card."); return; }
    job_begin(JOB_INSTALL, name, total);
    size_t n = total > CHUNK ? CHUNK : total;
    if (!s->f && !go_ahead(r)) why = "The connection dropped.";
    else if (!fill(s, s_chunk, n)) why = g.cancel ? "Stopped on the 3DS." : "The connection dropped.";
    else why = cia_check(s_chunk, n, total, &id);
    if (!why && (id == APP_TITLE_ID || id == UPDATER_ID)) why = "Pocket Post can't replace itself while it's running. Use update_pocket_post for this one.";
    if (!why && (there = pl_title_installed(id)) && strcmp(flag, "1") && strcmp(flag, "2")) { status = 409; why = "This title is already installed. Ask again with replace turned on to install over it."; }
    if (!why && there && flag[0] == '2') {
        Tally t; status = 500;
        memcpy(s_next, s_chunk, n);             // backing up uses s_chunk
        SaveState was = backup(FROM_SD, id, rel, &t);
        if (was == SAVE_ERROR || was == SAVE_RAW) why = "Its save could not be backed up first, so nothing was changed.";
        else if ((err = pl_uninstall(id))) step = "removing the old version";
        else gone = true;
        memcpy(s_chunk, s_next, n); g.job_done = 0;
    }
    if (!why && !err) {
        status = 500; err = pl_install_begin(there && !gone); open = !err;
        if (open) { step = "writing"; why = pour(s, NULL, total, n, &err, &card); if (err) why = NULL; }
        if (open && !err && !why) { step = "finishing"; err = pl_install_finish(); open = false; }
        if (open) pl_install_cancel();
    }
    g.cancel = false; job_end(!why && !err);
    names_forget(id);
    if (why || err) {
        const char *after = !gone ? "" : rel[0] ? " The old version is gone, but its save is backed up in " : " The old version is gone.";
        note("%.36s wasn't installed", name);
        if (why) fail(r, status, "%s%s%s", why, after, gone ? rel : "");
        else fail(r, 500, "The 3DS refused the install while %s (error 0x%08lX).%s%s", step, (unsigned long)(uint32_t)err, after, gone ? rel : "");
        return;
    }
    note("Installed %s", name);
    Buf b = {0}; put(&b, "{\"ok\":true,\"id\":\"%016llx\",\"replaced\":%s,\"removed_first\":%s,\"save_backup\":", (unsigned long long)id, there ? "true" : "false", gone ? "true" : "false");
    if (gone && rel[0]) put_str(&b, rel); else put(&b, "null");
    put(&b, ",\"ms\":%u,\"card_ms\":%u}", (unsigned)(pl_ms() - began), (unsigned)card); reply_buf(r, &b);
}

static void do_install(Req *r)
{
    char rel[PATH_MAX_], full[PATH_MAX_], name[64] = "a CIA";
    Source s = { r, NULL };
    if (r->query && strstr(r->query, "path=")) {        // already on the SD card
        struct stat st;
        if (!take_path(r, "path", rel, full)) return;
        if (stat(full, &st) || S_ISDIR(st.st_mode) || !(s.f = fopen(full, "rb"))) { fail(r, 404, "There is no file %s.", rel); return; }
        setvbuf(s.f, NULL, _IONBF, 0);
        install(r, &s, st.st_size, base(rel));
        fclose(s.f); return;
    }
    param(r, "name", name, sizeof name);
    if (!r->has_length) { fail(r, 400, "The size of the CIA is missing."); return; }
    param(r, "ticket", s_ticket, sizeof s_ticket);
    install(r, &s, r->length, base(name));
}

// Keeps the new version on the SD card, then hands over to the updater. See 3ds/updater.
static void do_update(Req *r)
{
    char to[PATH_MAX_]; uint64_t id = 0, card; int32_t err = 0; const char *why = NULL; Source s = { r, NULL };
    if (!r->has_length || r->length < 0x2040 || r->length > (64 << 20)) { fail(r, 400, "That is not Pocket Post."); return; }
    if (r->length + (64 << 20) > pl_free_space()) { fail(r, 507, "There is not enough free space on the SD card."); return; }
    snprintf(to, sizeof to, "%s" APP_DIR "/update.cia", pl_root());
    size_t n = r->length > CHUNK ? CHUNK : r->length; FILE *out = NULL;
    job_begin(JOB_RECEIVE, "my new version", r->length);
    if (!go_ahead(r) || !fill(&s, s_chunk, n)) why = g.cancel ? "Stopped on the 3DS." : "The connection dropped.";
    else if (!(why = cia_check(s_chunk, n, r->length, &id)) && id != APP_TITLE_ID) why = "That is not Pocket Post.";
    if (!why && !(out = fopen(to, "wb"))) why = "The 3DS could not write to its SD card.";
    if (out) { setvbuf(out, NULL, _IONBF, 0); why = pour(&s, out, r->length, n, &err, &card); if (fclose(out) && !why) why = "The 3DS could not write to its SD card."; }
    if (!why && (err = pl_install_updater())) why = "The 3DS would not install the updater.";
    if (why && out) remove(to);
    g.cancel = false; job_end(!why);
    if (why) { fail(r, 500, "%s (error %08lX) This version is unchanged.", why, (unsigned long)(uint32_t)err); return; }
    reply(r, 200, "{\"ok\":true}", 11);
    s_launch = UPDATER_ID;
}

// Someone pressed A on the offer: fetch the new version from GitHub and hand over to the updater.
const Github *update_from = &GITHUB;

static void get_update(void)
{
    static const char *const say[] = { [ANS_OFFLINE] = "The connection to GitHub dropped.", [ANS_CLOCK] = "The 3DS's date looks wrong.", [ANS_STRANGER] = "That wasn't GitHub.", [ANS_BUSY] = "GitHub is busy. Try later.",
        [ANS_ODD] = "GitHub's answer made no sense.", [ANS_BROKEN] = "The SD card couldn't take it.", [ANS_MISSING] = "That version has no signature.", [ANS_FORGED] = "It isn't signed by WillowToy!" };
    char to[PATH_MAX_], name[40]; const char *why = NULL; int pct; bool plug; Label l = {0}; uint64_t id = 0;
    pl_battery(&pct, &plug);
    if (pct >= 0 && pct < 30 && !plug) { note("Charge me first, then update"); pl_lock(); g.sad_at = pl_ms(); pl_unlock(); return; }
    snprintf(to, sizeof to, "%s" APP_DIR "/update.cia", pl_root()); snprintf(name, sizeof name, "version %s", g.newest);
    job_begin(JOB_RECEIVE, name, 0);
    Answer a = update_label(update_from, g.newest, &l);
    if (a == ANS_OK) { pl_lock(); g.job_total = l.size; pl_unlock(); }
    if (a == ANS_OK && l.size + (64ULL << 20) > pl_free_space()) why = "The SD card is too full.";
    else if (a == ANS_OK) a = update_file(update_from, &l, to);
    if (g.cancel) why = "Update stopped";
    else if (!why && a != ANS_OK) why = say[a] ? say[a] : "The update didn't work.";
    if (!why) {
        FILE *f = fopen(to, "rb"); size_t n = f ? fread(s_chunk, 1, CHUNK, f) : 0; if (f) fclose(f);
        if (cia_check(s_chunk, n, l.size, &id) || id != APP_TITLE_ID) why = "That is not Pocket Post.";
        else if (pl_install_updater()) why = "The updater wouldn't install.";
    }
    if (why) remove(to);
    g.cancel = false; job_end(!why);
    if (why) { note("%s", why); return; }
    s_launch = UPDATER_ID;
}

static void skip_path(char *p, size_t n) { snprintf(p, n, "%s" APP_DIR "/skip.txt", pl_root()); }

static void skip_load(void)          // B on the offer means: not this version, but tell me about the next
{
    char p[PATH_MAX_], v[16] = ""; skip_path(p, sizeof p);
    FILE *f = fopen(p, "r"); if (f) { if (!fgets(v, sizeof v, f)) v[0] = 0; fclose(f); }
    pl_lock(); g.skipped = v[0] && !strcmp(v, g.newest); pl_unlock();
}

static void skip_save(void)
{
    char p[PATH_MAX_]; skip_path(p, sizeof p);
    FILE *f = fopen(p, "w"); if (f) { fputs(g.newest, f); fclose(f); }
    pl_lock(); g.skipped = true; pl_unlock();
}

// Receives and throws away, to tell slow Wi-Fi from a slow card.
static void do_speed(Req *r)
{
    char t[12] = ""; int room = 0, reads = 0; uint64_t left = r->length, began;
    if (param(r, "room", t, sizeof t) && (room = atoi(t)) >= 4096 && room <= 262144) setsockopt(r->fd, SOL_SOCKET, SO_RCVBUF, (char *)&room, sizeof room);
    if (!left || left > (32 << 20) || !go_ahead(r)) { fail(r, 400, "Send 1 byte to 32 MB."); return; }
    for (began = pl_ms(); left; reads++) { int k = recv_some(r->fd, s_chunk, left > CHUNK ? CHUNK : (int)left); if (k <= 0) return; left -= k; }
    Buf b = {0}; put(&b, "{\"ms\":%u,\"reads\":%d}", (unsigned)(pl_ms() - began), reads); reply_buf(r, &b);
}

// ---------------------------------------------------------------- copying, deleting, saves

static bool s_sized;        // copying into a place where files are made at their full size

// Walks a tree. act 0 counts, 1 deletes what is inside, 2 copies to `to`.
static void walk(char *from, char *to, int act, int depth, Tally *t)
{
    // Names are collected first: changing a folder while listing it skips entries.
    DIR *d = opendir(from); char **names = NULL; int n = 0, cap = 0;
    if (!d || depth > 24) { if (d) closedir(d); t->why = "A folder could not be read."; return; }
    for (struct dirent *e; (e = readdir(d)); ) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (n == cap) { char **p = realloc(names, (cap = cap * 2 + 32) * sizeof *p); if (!p) { t->why = "The console ran out of memory."; break; } names = p; }
        if (!(names[n] = strdup(e->d_name))) { t->why = "The console ran out of memory."; break; }
        n++;
    }
    closedir(d);
    size_t a = strlen(from), b = to ? strlen(to) : 0;
    for (int i = 0; i < n; i++) {
        struct stat st;
        if (!t->why && (g.cancel || g.quit)) t->why = "Stopped on the 3DS.";
        if (!t->why && (a + strlen(names[i]) + 2 > PATH_MAX_ || b + strlen(names[i]) + 2 > PATH_MAX_)) t->why = "A path is too long.";
        if (!t->why) {
            snprintf(from + a, PATH_MAX_ - a, "/%s", names[i]);
            if (to) snprintf(to + b, PATH_MAX_ - b, "/%s", names[i]);
            if (stat(from, &st)) t->why = "A file could not be read.";
            else if (S_ISDIR(st.st_mode)) {
                if (act == 2 && mkdir(to, 0777) && !exists(to)) t->why = "A folder could not be made.";
                if (!t->why) walk(from, to, act, depth + 1, t);
                if (!t->why && act == 1 && rmdir(from)) t->why = "A folder could not be deleted.";
            } else {
                if (act == 1 && remove(from)) t->why = "A file could not be deleted.";
                if (act == 2) {
                    FILE *in = fopen(from, "rb"), *out = NULL; size_t k = 0;
                    if (in && (!s_sized || pl_make_sized(to, st.st_size))) out = fopen(to, s_sized ? "r+b" : "wb");
                    if (!out) t->why = "A file could not be copied.";
                    while (!t->why && (k = fread(s_chunk, 1, CHUNK, in))) if (fwrite(s_chunk, 1, k, out) != k) t->why = "A file could not be written.";
                    if (in && ferror(in)) t->why = "A file could not be read.";
                    if (in) fclose(in);
                    if (out && fclose(out) && !t->why) t->why = "A file could not be written.";
                }
                if (!t->why) { t->files++; t->bytes += st.st_size; if (act) g.job_done = t->files; }
            }
            from[a] = 0; if (to) to[b] = 0;
        }
        free(names[i]);
    }
    free(names);
}

static void do_delete(Req *r)
{
    char rel[PATH_MAX_], full[PATH_MAX_], flag[4] = ""; struct stat st; Tally t = {0};
    if (!take_path(r, "path", rel, full)) return;
    param(r, "contents", flag, sizeof flag);
    if (path_protected(rel)) { refuse(r, rel); return; }
    if (never_removed(rel)) { fail(r, 403, "The 3DS starts from %s, so Pocket Post only ever replaces it.", rel); return; }
    if (stat(full, &st)) { fail(r, 404, "There is no %s.", rel); return; }
    if (S_ISDIR(st.st_mode)) {
        walk(full, NULL, 0, 0, &t);
        if (t.why) { fail(r, 500, "%s Nothing was deleted.", t.why); return; }
        if (strcmp(flag, "1") && (t.files || rmdir(full))) { fail(r, 409, "%s is a folder with %d files in it, so nothing was deleted. Ask again with contents turned on to delete it all.", rel, t.files); return; }
        if (!strcmp(flag, "1")) {
            int total = t.files; memset(&t, 0, sizeof t);
            job_begin(JOB_DELETE, base(rel), total);
            walk(full, NULL, 1, 0, &t);
            if (!t.why && rmdir(full)) t.why = "The folder itself could not be deleted.";
            g.cancel = false; job_end(!t.why);
            if (t.why) { note("Only partly deleted %.30s", base(rel)); fail(r, 500, "%s %d of %d files were deleted before that.", t.why, t.files, total); return; }
        }
    } else {
        if (remove(full)) { fail(r, 500, "The 3DS could not delete %s.", rel); return; }
        t.files = 1; t.bytes = st.st_size;
    }
    note("Deleted %s", base(rel));
    Buf b = {0}; put(&b, "{\"ok\":true,\"files\":%d,\"bytes\":%llu}", t.files, (unsigned long long)t.bytes); reply_buf(r, &b);
}

static bool make_dir(const char *rel) { char f[PATH_MAX_]; snprintf(f, sizeof f, "%s%s", pl_root(), rel); return !mkdir(f, 0777) || exists(f); }

static int32_t s_gba;        // why the Game Boy Advance way didn't work either

// Copies a title's save to the SD card. SAVE_NONE when it has none; `rel` gets the folder.
static SaveState backup(SaveKind kind, uint64_t id, char *rel, Tally *t)
{
    char root[64], from[PATH_MAX_], to[PATH_MAX_], stamp[32]; time_t now = time(NULL);
    memset(t, 0, sizeof *t);
    SaveState s = pl_save_open(kind, id, root); bool raw = s == SAVE_ERROR && kind == FROM_SD;
    if (s != SAVE_OK && !raw) return s;
    strftime(stamp, sizeof stamp, kind == FROM_EXTRA ? "%Y%m%d-%H%M%S-extra" : "%Y%m%d-%H%M%S", localtime(&now));
    snprintf(rel, PATH_MAX_, SAVES_DIR "/%016llx", (unsigned long long)id);
    bool ok = make_dir(SAVES_DIR) && make_dir(rel);
    size_t n = strlen(rel); snprintf(rel + n, PATH_MAX_ - n, "/%s", stamp);
    snprintf(to, sizeof to, "%s%s", pl_root(), rel);
    for (int i = 2; ok && exists(to) && i < 100; i++) { snprintf(rel + n, PATH_MAX_ - n, "/%s-%d", stamp, i); snprintf(to, sizeof to, "%s%s", pl_root(), rel); }
    if (!ok || mkdir(to, 0777)) t->why = "The backup folder could not be made.";
    else if (raw) {
        snprintf(from, sizeof from, "%.*s/gba-save.bin", PATH_MAX_ - 20, to);
        if (!(s_gba = pl_gba_save(id, from, &t->bytes))) { t->files = 1; return SAVE_RAW; }
        remove(from); rmdir(to); rel[0] = 0; return SAVE_ERROR;
    }
    else {
        snprintf(from, sizeof from, "%s", root);
        walk(from, to, 2, 0, t);
        if (t->why) { char junk[PATH_MAX_]; Tally x = {0}; bool c = g.cancel; g.cancel = false; strcpy(junk, to); walk(junk, NULL, 1, 0, &x); rmdir(to); g.cancel = c; }  // no half backups
    }
    pl_save_close(kind, id, false);
    if (!t->why && !t->files) { char junk[PATH_MAX_]; Tally x = {0}; strcpy(junk, to); walk(junk, NULL, 1, 0, &x); rmdir(to); rel[0] = 0; return SAVE_EMPTY; }
    return t->why ? SAVE_ERROR : SAVE_OK;
}

static bool take_title(Req *r, SaveKind *kind, uint64_t *id)
{
    char s[20] = "", *e; Title t = {0};
    param(r, "kind", s, sizeof s);
    *kind = !strcmp(s, "card") ? FROM_CARD : !strcmp(s, "extra") ? FROM_EXTRA : FROM_SD;
    if (s[0] && *kind == FROM_SD) { fail(r, 400, "I don't know that kind of save."); return false; }
    if (*kind == FROM_CARD) {
        int c = pl_card(&t); *id = t.id;
        if (c != 1) fail(r, 404, c == 2 ? "That's a DS game card. Pocket Post only knows 3DS ones." : c ? "The game card could not be read. Take it out and put it back in." : "There is no game card in the 3DS.");
        else if (!title_allowed(*id)) { fail(r, 403, "That is a system title. Pocket Post never touches those."); return false; }
        return c == 1;
    }
    s[0] = 0;
    param(r, "id", s, sizeof s); *id = strtoull(s, &e, 16);
    if (*e || strlen(s) != 16) { fail(r, 400, "Give the title's 16-digit id."); return false; }
    if (!title_allowed(*id)) { fail(r, 403, "That is a system title. Pocket Post never touches those."); return false; }
    if (!pl_title_installed(*id)) { fail(r, 404, "That title is not installed on the SD card."); return false; }
    return true;
}

static void do_card(Req *r)
{
    Title t = {0}; int c = pl_card(&t); Buf b = {0};
    put(&b, "{\"card\":\"%s\",\"id\":\"%016llx\",\"name\":", c == 1 ? "3ds" : c == 2 ? "ds" : c ? "unreadable" : "none", c == 1 ? (unsigned long long)t.id : 0ULL);
    put_str(&b, c == 1 ? t.name : ""); put(&b, "}"); reply_buf(r, &b);
}

static void do_backup(Req *r)
{
    SaveKind kind; uint64_t id; char rel[PATH_MAX_]; Tally t;
    if (!take_title(r, &kind, &id)) return;
    job_begin(JOB_SAVE, "a save", 0);
    SaveState s = backup(kind, id, rel, &t);
    g.cancel = false; job_end(s != SAVE_ERROR && s != SAVE_NONE);
    if (s == SAVE_NONE) { fail(r, 404, kind == FROM_EXTRA ? "That title has no save data outside its save." : "That title has no save data."); return; }
    if (s == SAVE_ERROR) { if (t.why) fail(r, 500, "The save could not be backed up. %s", t.why); else fail(r, 500, "The save could not be backed up. The 3DS would not open it (error %08lX; as a Game Boy Advance save %08lX).", (unsigned long)(uint32_t)pl_save_code, (unsigned long)(uint32_t)(kind == FROM_SD ? s_gba : 0)); return; }
    note(s == SAVE_EMPTY ? "That save is empty" : "Backed up a save");
    Buf b = {0}; put(&b, "{\"ok\":true,\"path\":\"%s\",\"files\":%d,\"bytes\":%llu,\"raw\":%s,\"id\":\"%016llx\"}", rel, t.files, (unsigned long long)t.bytes, s == SAVE_RAW ? "true" : "false", (unsigned long long)id); reply_buf(r, &b);
}

static void do_restore(Req *r)
{
    SaveKind kind; uint64_t id; char rel[PATH_MAX_], full[PATH_MAX_], root[64], old[PATH_MAX_] = "", into[PATH_MAX_]; Tally t = {0}; struct stat st;
    if (!take_title(r, &kind, &id) || !take_path(r, "path", rel, full)) return;
    if (within(rel, APP_DIR) || stat(full, &st) || !S_ISDIR(st.st_mode)) { fail(r, 404, "There is no backup folder %s.", rel); return; }
    size_t n = strlen(rel); bool extra = n > 6 && strstr(base(rel), "-extra");
    if (extra != (kind == FROM_EXTRA)) { fail(r, 400, "That backup is the other kind of game data, so nothing was changed."); return; }
    walk(full, NULL, 0, 0, &t);
    if (t.why || !t.files) { fail(r, 400, "That folder has no save files in it, so nothing was changed."); return; }
    job_begin(JOB_SAVE, "a save", t.files);
    SaveState s = backup(kind, id, old, &t); const char *why = NULL;
    if (s == SAVE_NONE) why = "Start the game once first, so it makes a save to restore into.";
    else if (s == SAVE_RAW) why = "Game Boy Advance saves can be backed up but not put back.";
    else if (s == SAVE_ERROR) why = "The current save could not be backed up first, so nothing was changed.";
    else if (pl_save_open(kind, id, root) != SAVE_OK) why = "The 3DS would not open the save.";
    else {
        memset(&t, 0, sizeof t);
        snprintf(into, sizeof into, "%s", root); walk(into, NULL, 1, 0, &t);
        if (!t.why) { memset(&t, 0, sizeof t); snprintf(into, sizeof into, "%s", root); s_sized = kind == FROM_EXTRA; walk(full, into, 2, 0, &t); s_sized = false; }
        why = t.why;
        if (!pl_save_close(kind, id, !why) && !why) why = "The 3DS would not keep the restored save.";
    }
    g.cancel = false; job_end(!why);
    if (why) { fail(r, 500, "%s%s%s", why, old[0] && s == SAVE_OK ? " The save from before is in " : "", s == SAVE_OK ? old : ""); return; }
    note("Restored a save");
    Buf b = {0}; put(&b, "{\"ok\":true,\"files\":%d,\"previous\":\"%s\"}", t.files, old); reply_buf(r, &b);
}

static void do_uninstall(Req *r)
{
    SaveKind kind; uint64_t id; char rel[PATH_MAX_] = "", flag[4] = ""; Tally t = {0}; SaveState s = SAVE_NONE;
    if (!take_title(r, &kind, &id)) return;
    if (kind != FROM_SD) { fail(r, 400, "Only titles on the SD card can be uninstalled."); return; }
    if (id == APP_TITLE_ID) { fail(r, 403, "Pocket Post can't uninstall itself. Use FBI for that."); return; }
    param(r, "skip_backup", flag, sizeof flag);
    uint32_t high = id >> 32;
    job_begin(JOB_DELETE, "a title", 0);
    if (strcmp(flag, "1") && (high == 0x00040000 || high == 0x00040002)) s = backup(FROM_SD, id, rel, &t);
    bool stop = s == SAVE_ERROR || s == SAVE_RAW || s == SAVE_EMPTY; int32_t err = stop ? 0 : pl_uninstall(id);
    g.cancel = false; job_end(!stop && !err);
    if (!stop && !err) names_forget(id);
    if (s == SAVE_EMPTY) { fail(r, 409, "Its save came back empty, so it was not uninstalled. If the game was never saved that's normal: ask again with skip_backup turned on."); return; }
    if (s == SAVE_RAW) { fail(r, 409, "Its save was copied to %s, but Pocket Post can't put Game Boy Advance saves back, so it was not uninstalled. Ask again with skip_backup turned on if that's fine.", rel); return; }
    if (s == SAVE_ERROR) { fail(r, 409, "Its save could not be backed up (%s), so it was not uninstalled. Ask again with skip_backup turned on to lose the save.", t.why ? t.why : "the 3DS would not open it"); return; }
    if (err) { fail(r, 500, "The 3DS refused to uninstall it (error 0x%08lX).", (unsigned long)(uint32_t)err); return; }
    note("Uninstalled a title");
    Buf b = {0}; put(&b, "{\"ok\":true,\"save_backup\":"); if (s == SAVE_OK) put_str(&b, rel); else put(&b, "null");
    put(&b, ",\"backup_skipped\":%s}", !strcmp(flag, "1") ? "true" : "false"); reply_buf(r, &b);
}

// ---------------------------------------------------------------- the screen plugin

// Luma loads the first .3gx it finds in /luma/plugins/<title id>/ when that game starts. Ours lets a paired PC see and play the game.
#define PLUGIN "PocketPost.3gx"
static void plugin_dir(uint64_t id, char *out) { snprintf(out, PATH_MAX_, "%s/luma/plugins/%016llX", pl_root(), (unsigned long long)id); }
static bool plugin_fits(uint64_t id) { uint32_t high = id >> 32; return (high == 0x00040000 || high == 0x00040002) && id != APP_TITLE_ID && id != UPDATER_ID; }

static Seen plugin_state(uint64_t id)
{
    char dir[PATH_MAX_]; Seen s = SEEN_OFF; plugin_dir(id, dir);
    DIR *d = opendir(dir); if (!d) return s;
    for (struct dirent *e; (e = readdir(d)); ) {
        size_t n = strlen(e->d_name);
        if (within(e->d_name, PLUGIN)) s = SEEN_ON;
        else if (n > 4 && within(e->d_name + n - 4, ".3gx") && s == SEEN_OFF) s = SEEN_OTHER;
    }
    closedir(d); return s;
}

static bool plugin_write(const char *file)
{
    size_t n; const uint8_t *d = pl_plugin(&n);
    FILE *f = fopen(file, "wb"); if (!f) return false;
    bool ok = fwrite(d, 1, n, f) == n; ok = !fclose(f) && ok;
    if (!ok) remove(file);
    return ok;
}

static bool plugin_set(uint64_t id, bool on)
{
    char dir[PATH_MAX_], file[PATH_MAX_ + 20]; plugin_dir(id, dir); snprintf(file, sizeof file, "%s/" PLUGIN, dir);
    bool ok;
    if (on) { make_dir("/luma/plugins"); mkdir(dir, 0777); ok = plugin_write(file); }
    else ok = !remove(file) || !exists(file);
    if (!on || !ok) rmdir(dir);         // only goes if it's empty
    Seen now = plugin_state(id);
    pl_lock(); for (int i = 0; i < g.ngames; i++) if (g.games[i].id == id) g.games[i].seen = now; pl_unlock();
    return ok;
}

static void plugin_refresh(void)       // after an update, games get the new plugin too
{
    char top[PATH_MAX_], file[PATH_MAX_ + 300]; size_t n; const uint8_t *d = pl_plugin(&n);
    snprintf(top, sizeof top, "%s/luma/plugins", pl_root());
    DIR *o = opendir(top); if (!o) return;
    for (struct dirent *e; (e = readdir(o)); ) {
        if (strlen(e->d_name) != 16 || strspn(e->d_name, "0123456789abcdefABCDEF") != 16) continue;
        snprintf(file, sizeof file, "%s/%s/" PLUGIN, top, e->d_name);
        FILE *f = fopen(file, "rb"); if (!f) continue;
        size_t at = 0, k; bool same = true;
        while (same && (k = fread(s_chunk, 1, CHUNK, f))) { same = at + k <= n && !memcmp(s_chunk, d + at, k); at += k; }
        fclose(f);
        if (!same || at != n) plugin_write(file);
    }
    closedir(o);
}

static int by_name(const void *a, const void *b)
{
    const char *x = ((const Game *)a)->name, *y = ((const Game *)b)->name;
    for (; *x && tolower((unsigned char)*x) == tolower((unsigned char)*y); x++, y++) ;
    return tolower((unsigned char)*x) - tolower((unsigned char)*y);
}

static void games_load(void)
{
    int n = pl_title_count(), k = 0; Title t;
    for (int i = 0; i < n && k < MAX_GAMES && !g.quit; i++) {
        if (!title_at(i, &t) || !plugin_fits(t.id)) continue;
        Game *a = &g.games[k++]; a->id = t.id; a->seen = plugin_state(t.id);
        if (t.name[0]) snprintf(a->name, sizeof a->name, "%.*s", (int)sizeof a->name - 1, t.name); else snprintf(a->name, sizeof a->name, "%016llx", (unsigned long long)t.id);
        size_t z = strlen(a->name); while (z && z == sizeof a->name - 1 && (a->name[z - 1] & 0x80)) a->name[--z] = 0;      // don't end inside a letter
    }
    names_save();
    qsort(g.games, k, sizeof *g.games, by_name);
    pl_lock(); g.ngames = k; g.loader = pl_loader(); if (g.pick >= k) g.pick = 0; g.games_ready = true; pl_unlock();
}

static void game_flip(uint64_t id)      // from the switch on the bottom screen
{
    const char *name = "that game";
    for (int i = 0; i < g.ngames; i++) if (g.games[i].id == id) name = g.games[i].name;
    Seen s = plugin_state(id);
    if (s == SEEN_OTHER) note("%s has another plugin", name);
    else if (plugin_set(id, s == SEEN_OFF)) note(s == SEEN_OFF ? "Claude can see %s" : "Hidden from Claude: %s", name);
    else note("Couldn't change %s", name);
}

static void do_plugins(Req *r)
{
    char id[17] = ""; Buf b = {0}; int on = pl_loader(), shown = 0; uint64_t t;
    char top[PATH_MAX_]; snprintf(top, sizeof top, "%s/luma/plugins", pl_root());
    put(&b, "{\"loader\":%s,\"games\":[", on < 0 ? "null" : on ? "true" : "false");
    DIR *d = opendir(top);
    for (struct dirent *e; d && (e = readdir(d)); ) {
        if (strlen(e->d_name) != 16 || strspn(e->d_name, "0123456789abcdefABCDEF") != 16) continue;
        strcpy(id, e->d_name); t = strtoull(id, NULL, 16);
        Seen s = plugin_state(t); if (s == SEEN_OFF) continue;
        put(&b, "%s{\"id\":\"%016llx\",\"ours\":%s}", shown++ ? "," : "", (unsigned long long)t, s == SEEN_ON ? "true" : "false");
    }
    if (d) closedir(d);
    put(&b, "]}"); reply_buf(r, &b);
}

static void do_plugin(Req *r)
{
    char id[20] = "", want[4] = "", *e; param(r, "id", id, sizeof id); param(r, "on", want, sizeof want);
    uint64_t t = strtoull(id, &e, 16); bool on = !strcmp(want, "1");
    if (*e || strlen(id) != 16 || !plugin_fits(t)) { fail(r, 400, "The screen plugin only goes in games and apps."); return; }
    if (on && !pl_title_installed(t)) { fail(r, 404, "That is not an installed game or app."); return; }
    if (on && plugin_state(t) == SEEN_OTHER) { fail(r, 409, "That game already has someone else's plugin, and Luma only loads one. Nothing was changed."); return; }
    if (!plugin_set(t, on)) { fail(r, 500, on ? "The plugin could not be written. Is the SD card full?" : "The plugin could not be removed."); return; }
    note(on ? "Claude can see a game" : "Claude can't see a game now");
    int l = pl_loader(); Buf b = {0}; put(&b, "{\"ok\":true,\"loader\":%s}", l < 0 ? "null" : l ? "true" : "false"); reply_buf(r, &b);
}

static void do_status(Req *r)
{
    static const char *const answers[] = { "waiting", "ok", "offline", "offline", "clock", "stranger", "busy", "odd", "broken" };
    int pct; bool plug; pl_battery(&pct, &plug);
    Buf b = {0};
    put(&b, "{\"version\":\"" APP_VERSION "\",\"battery\":%d,\"charging\":%s,\"free\":%llu,\"total\":%llu", pct, plug ? "true" : "false",
        (unsigned long long)pl_free_space(), (unsigned long long)pl_total_space());
    put(&b, ",\"update_check\":\"%s\",\"update_steps\":\"%s\",\"newest\":\"%s\",\"newer\":%s", answers[g.update], g.update_steps, g.newest, g.newer ? "true" : "false");
    if (s_ticket[0] && g.job != JOB_NONE) {
        put(&b, ",\"transfer\":{\"ticket\":\"%s\",\"name\":", s_ticket); put_str(&b, g.job_name);
        put(&b, ",\"got\":%llu,\"total\":%llu,\"state\":\"%s\"}", (unsigned long long)s_got, (unsigned long long)g.job_total, g.pause && g.held != HELD_NO ? "paused" : g.held == HELD_LOST ? "waiting" : "running");
    }
    put(&b, ",\"switches\":{\"boot\":%s,\"clock\":%s},\"clock\":%lld", g.allow[SW_BOOT] ? "true" : "false", g.allow[SW_CLOCK] ? "true" : "false", (long long)pl_clock());
    put(&b, "}");
    reply_buf(r, &b);
}

// A PC can turn a switch off, but only a press on the 3DS turns one on.
static void do_allow(Req *r)
{
    static const char *const names[] = { "boot", "clock" }, *const said[] = { "Start-up files", "Setting the clock" };
    char what[12] = "", on[4] = ""; int w = -1;
    param(r, "what", what, sizeof what); param(r, "on", on, sizeof on);
    for (int i = 0; i < SW_COUNT; i++) if (!strcmp(what, names[i])) w = i;
    if (w < 0) { fail(r, 400, "There is no switch called that."); return; }
    if (strcmp(on, "1")) {
        pl_lock(); bool was = g.allow[w]; g.allow[w] = false; pl_unlock();
        if (was) note("%s: locked again", said[w]);
    } else if (!g.allow[w]) {
        pl_lock(); bool busy = g.ask != ASK_NONE; if (!busy) { g.ask_what = 1 + w; g.ask = ASK_WAITING; } pl_unlock();
        if (busy) { fail(r, 409, "The 3DS is already asking something. Answer that first."); return; }
        for (int i = 0; i < 600 && g.ask == ASK_WAITING && !g.quit; i++) pl_sleep(100);
        pl_lock(); bool yes = g.ask == ASK_YES; g.ask = ASK_NONE; g.ask_what = 0; if (yes) g.allow[w] = true; pl_unlock();
        if (!yes) { fail(r, 403, "That wasn't allowed on the 3DS."); return; }
        note("%s: unlocked", said[w]);
    }
    reply(r, 200, "{\"ok\":true}", 11);
}

static void do_clock(Req *r)
{
    char ms[24] = ""; param(r, "ms", ms, sizeof ms); long long want = strtoll(ms, NULL, 10), before = pl_clock();
    if (!strcmp(r->method, "POST")) {
        if (!g.allow[SW_CLOCK]) { fail(r, 403, "Setting the clock is switched off on the 3DS."); return; }
        if (want < 631152000000LL || want >= 3155760000000LL) { fail(r, 400, "That date isn't between 2020 and 2099."); return; }
        int32_t e = pl_clock_set(want);
        if (e) { fail(r, 500, "The 3DS wouldn't take the new date and time (%08lX).", (unsigned long)e); return; }
        note("The date and time were set");
    }
    Buf b = {0}; put(&b, "{\"before\":%lld,\"now\":%lld}", before, (long long)pl_clock()); reply_buf(r, &b);
}

static void do_memory(Req *r)
{
    Buf b = {0}; uint64_t f, t, size, ds_size; int n, ds_n;
    put(&b, "{\"parts\":[");
    for (int i = 0, k = 0; i < 2; i++)
        if (pl_memory(i, &f, &t)) put(&b, "%s{\"name\":\"%s\",\"free\":%llu,\"total\":%llu}", k++ ? "," : "", i ? "DS part" : "main part", (unsigned long long)f, (unsigned long long)t);
    put(&b, "]");
    if (pl_memory_titles(&n, &size, &ds_n, &ds_size)) put(&b, ",\"titles\":%d,\"size\":%llu,\"ds_titles\":%d,\"ds_size\":%llu", n, (unsigned long long)size, ds_n, (unsigned long long)ds_size);
    put(&b, "}");
    reply_buf(r, &b);
}

static void do_message(Req *r)
{
    char m[161] = "";
    if (!param(r, "text", m, sizeof m) || !m[0]) { fail(r, 400, "Messages are 1 to 160 characters (fewer with emoji or accents)."); return; }
    for (char *c = m; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
    pl_lock(); strcpy(g.message, m); g.message_at = pl_ms(); pl_unlock();
    reply(r, 200, "{\"ok\":true}", 11);
}

static void do_launch(Req *r)
{
    char id[20] = "", *e;
    param(r, "id", id, sizeof id);
    uint64_t t = strtoull(id, &e, 16); uint32_t high = t >> 32;
    if (*e || strlen(id) != 16 || (high != 0x00040000 && high != 0x00040002) || !pl_title_installed(t)) { fail(r, 404, "That is not an installed game or app."); return; }
    char note_[PATH_MAX_]; snprintf(note_, sizeof note_, "%s" APP_DIR "/launched.txt", pl_root());     // test builds with the helper library come back here when they close
    FILE *f = fopen(note_, "w"); if (f) { fprintf(f, "%016llx", (unsigned long long)t); fclose(f); }
    reply(r, 200, "{\"ok\":true}", 11);
    s_launch = t;
}

// ---------------------------------------------------------------- the loop

static void do_transfer(Req *r)         // pause, go on or stop, from the PC
{
    char what[8] = ""; param(r, "do", what, sizeof what);
    if (!s_ticket[0] || g.job == JOB_NONE || !g.can_pause) { fail(r, 409, "Nothing that can be paused is being sent to the 3DS."); return; }
    if (!strcmp(what, "pause")) g.pause = true;
    else if (!strcmp(what, "go")) g.pause = false;
    else if (!strcmp(what, "stop")) g.cancel = true;
    else { fail(r, 400, "do must be pause, go or stop."); return; }
    Buf b = {0}; put(&b, "{\"ok\":true}");
    reply(r, 200, b.p, b.n); free(b.p);
}

static void do_resume(Req *r)           // nothing is waiting, so the PC wants to know how it ended
{
    char t[17] = ""; param(r, "ticket", t, sizeof t);
    if (t[0] && !strcmp(t, s_last)) reply(r, s_status, s_answer, strlen(s_answer));
    else fail(r, 404, "That transfer isn't waiting on the 3DS any more.");
}

static void do_queue(Req *r)            // one line for each chat, the one whose turn it is first
{
    char all[QUEUE_ROWS * 64] = "", *p = all; param(r, "lines", all, sizeof all);
    pl_lock();
    g.nqueue = 0; g.queue_at = pl_ms();
    while (*p && g.nqueue < QUEUE_ROWS) {
        size_t n = strcspn(p, "\n");
        snprintf(g.queue[g.nqueue++], sizeof g.queue[0], "%.*s", (int)(n > 62 ? 62 : n), p);
        p += n + (p[n] == '\n');
    }
    pl_unlock();
    Buf b = {0}; put(&b, "{\"ok\":true}"); reply_buf(r, &b);
}

static void hello(Buf *b)
{
    put(b, "{\"app\":\"PocketPost\",\"version\":\"" APP_VERSION "\",\"session\":\"%s\"}", s_session);
}

static void answer(Req *r)
{
    static const struct { const char *method, *path; void (*run)(Req *); } routes[] = {
        { "GET", "/files", do_files }, { "GET", "/search", do_search }, { "GET", "/file", do_get }, { "PUT", "/file", do_put },
        { "POST", "/mkdir", do_mkdir }, { "POST", "/rename", do_rename }, { "GET", "/titles", do_titles },
        { "POST", "/install", do_install }, { "POST", "/launch", do_launch }, { "POST", "/delete", do_delete },
        { "POST", "/uninstall", do_uninstall }, { "POST", "/backup", do_backup }, { "POST", "/restore", do_restore },
        { "GET", "/status", do_status }, { "POST", "/message", do_message },
        { "GET", "/memory", do_memory }, { "GET", "/card", do_card }, { "POST", "/update", do_update }, { "POST", "/speed", do_speed },
        { "GET", "/plugins", do_plugins }, { "POST", "/plugin", do_plugin },
        { "POST", "/resume", do_resume }, { "POST", "/transfer", do_transfer }, { "POST", "/queue", do_queue },
        { "POST", "/allow", do_allow }, { "GET", "/clock", do_clock }, { "POST", "/clock", do_clock } };
    bool inside = r != s_main;          // another request is still being worked on, and it is using the card and the buffers
    if (!strcmp(r->path, "/hello")) { Buf b = {0}; hello(&b); reply_buf(r, &b); return; }
    if (!strcmp(r->path, "/pair") && !strcmp(r->method, "POST")) { do_pair(r); return; }
    if (!allowed(r)) { fail(r, 401, "This PC is not paired with the 3DS."); return; }
    pl_lock(); g.last_contact = pl_ms(); pl_unlock();
    for (size_t i = 0; i < sizeof routes / sizeof *routes; i++)
        if (!strcmp(r->method, routes[i].method) && !strcmp(r->path, routes[i].path)) {
            void (*run)(Req *) = routes[i].run;
            if (inside && run != do_status && run != do_resume && run != do_transfer && run != do_queue) { if (g.ask == ASK_WAITING) fail(r, 503, "The 3DS is waiting for a button press."); else fail(r, 503, "The 3DS is in the middle of receiving %s. Wait for it, or stop it.", g.job_name); return; }
            run(r);
            pl_lock(); g.last_contact = pl_ms(); pl_unlock();
            return;
        }
    fail(r, 404, "This version of Pocket Post doesn't know %s.", r->path);
}

static bool home_network(uint32_t ip)      // only answer addresses that can't come from the internet
{
    ip = ntohl(ip);
    return ip >> 24 == 10 || ip >> 20 == 0xAC1 || ip >> 16 == 0xC0A8 || ip >> 16 == 0xA9FE || ip >> 24 == 127;
}

static int open_port(int type)
{
    int one = 1, fd = socket(AF_INET, type, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(APP_PORT) };
    if (fd < 0) return -1;
    a.sin_addr.s_addr = htonl(APP_LISTEN);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (char *)&one, sizeof one);
    if (type == SOCK_STREAM) {                              // connections inherit these; a refusal just means the default
        int room = 32768;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (char *)&room, sizeof room); setsockopt(fd, SOL_SOCKET, SO_SNDBUF, (char *)&room, sizeof room);
    }
    if (bind(fd, (struct sockaddr *)&a, sizeof a) || (type == SOCK_STREAM && listen(fd, 4))) { closesock(fd); return -1; }
    return fd;
}

static void hang_up(int fd)     // let the PC read our answer even if it was still sending
{
    // It hangs up once it has the whole answer. Closing first would stop the console resending a packet the Wi-Fi lost.
    char junk[512]; bool done = false, told = false;
    for (uint64_t from = pl_ms(); !done && !g.quit && pl_ms() - from < 5000; ) {
        if (!told && pl_ms() - from >= 200) { shutdown(fd, SHUT_WR); told = true; }     // some programs wait for us to say that's all
        if (!wait_fd(fd, POLLIN, 100)) continue;
        int k = recv(fd, junk, sizeof junk, 0);
        done = !k || (k < 0 && !would_wait());
        if (k < 0 && !done) pl_sleep(20);
    }
    struct linger now = { 1, 0 };       // closed connections would pile up until the console has no room for new ones
    if (done) setsockopt(fd, SOL_SOCKET, SO_LINGER, (char *)&now, sizeof now);      // only once the PC has hung up, or the end of our answer could be lost
    closesock(fd);
}

// Keeps our ports open while the Wi-Fi comes and goes, and waits this long for somebody on the home network.
static bool caller(Req *r, int ms)
{
    char ip[16] = "";
    static uint64_t looked; static bool up;
    if (ms || pl_ms() - looked >= 1000) {       // in the middle of a transfer, asking every time would slow it down
        looked = pl_ms(); up = pl_net_ready(ip);
        if (!up || (s_tcp >= 0 && strcmp(ip, g.ip))) {
            if (s_tcp >= 0) closesock(s_tcp);
            if (s_udp >= 0) closesock(s_udp);
            s_tcp = s_udp = -1;
        }
        if (ip[0] && s_tcp < 0) { s_tcp = open_port(SOCK_STREAM); if (s_udp < 0) s_udp = open_port(SOCK_DGRAM); }
        pl_lock(); strcpy(g.ip, ip); g.online = s_tcp >= 0; pl_unlock();
    }
    if (s_tcp < 0) { if (ms) pl_sleep(500); return false; }
    struct pollfd p[2] = { { .fd = s_tcp, .events = POLLIN }, { .fd = s_udp, .events = POLLIN } };
    int k = poll(p, s_udp >= 0 ? 2 : 1, ms);
    if (k < 0 || (p[0].revents & (POLLERR | POLLNVAL))) { closesock(s_tcp); s_tcp = -1; if (ms) pl_sleep(300); return false; }
    struct sockaddr_in from; socklen_t fn = sizeof from;
    if (s_udp >= 0 && (p[1].revents & POLLIN)) {
        char q[32] = ""; int n = recvfrom(s_udp, q, sizeof q - 1, 0, (struct sockaddr *)&from, &fn);
        if (n == 11 && !memcmp(q, "POCKETPOST?", 11) && home_network(from.sin_addr.s_addr))
            sendto(s_udp, "POCKETPOST!", 11, 0, (struct sockaddr *)&from, fn);
    }
    if (!(p[0].revents & POLLIN)) return false;
    fn = sizeof from;
    int fd = accept(s_tcp, (struct sockaddr *)&from, &fn);
    if (fd < 0) { closesock(s_tcp); s_tcp = -1; return false; }
    no_waiting(fd);
    if (!home_network(from.sin_addr.s_addr)) { closesock(fd); return false; }
    memset(r, 0, sizeof *r); r->fd = fd;
    return true;
}

void server_run(void)
{
    static Req r; char dir[PATH_MAX_]; uint8_t rnd[16];
    s_chunk = malloc(CHUNK); s_next = malloc(CHUNK);
    snprintf(dir, sizeof dir, "%s/3ds", pl_root()); mkdir(dir, 0777);
    snprintf(dir, sizeof dir, "%s" APP_DIR, pl_root()); mkdir(dir, 0777);
    if (!s_chunk || !s_next || !pl_random(rnd, 16)) { note("Couldn't start. Please restart me."); return; }
    hex(rnd, 16, s_session);
    pairs_load(); new_code(); plugin_refresh();
    s_main = &r; bool told = false; g.skipped = true;      // until skip.txt has been read
    while (!g.quit) {
        if (g.want_games) { g.want_games = false; games_load(); }
        pl_lock(); uint64_t flip = g.want_flip; pl_unlock();
        if (flip) { game_flip(flip); pl_lock(); g.want_flip = 0; pl_unlock(); }
        if (g.want_new_code) { new_code(); g.want_new_code = false; }
        if (g.want_forget) { s_npairs = 0; note(pairs_save() ? "Forgot every paired PC" : "Couldn't update the pairings"); g.want_forget = false; }
        if (g.newer && !told) { skip_load(); told = true; }
        if (g.want_skip) { skip_save(); g.want_skip = false; }
        if (g.want_update) { get_update(); g.want_update = false; if (s_launch) { note("Starting it in a moment"); pl_lock(); g.launch = s_launch; pl_unlock(); s_launch = 0; } }
        if (!caller(&r, 300)) continue;
        g.cancel = false; s_ticket[0] = 0;
        if (read_request(&r)) answer(&r);
        s_ticket[0] = 0;
        if (r.fd >= 0) hang_up(r.fd);
        if (s_launch) { note("Starting it in a moment"); pl_lock(); g.launch = s_launch; pl_unlock(); s_launch = 0; }
    }
    if (s_tcp >= 0) closesock(s_tcp);
    if (s_udp >= 0) closesock(s_udp);
    free(s_chunk); free(s_next);
}
