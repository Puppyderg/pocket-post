// Asks GitHub which version of Pocket Post is the newest, and fetches it once someone presses A.
// The answer counts only if GitHub proves who it is, with a certificate from one of the authorities in roots.h.
#include "app.h"
#include "roots.h"
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#define poll WSAPoll
#define closesock closesocket
#else
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#define closesock close
#endif
#include <mbedtls/ecdsa.h>
#include <mbedtls/platform.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#define HOST "api.github.com"
#define PATH "/repos/Puppyderg/pocket-post/releases?per_page=1"      // GitHub's "latest" leaves betas out, so take the top of the list
#define PATIENCE 20000

typedef struct { int fd; uint64_t until; bool stoppable; } Line;      // stoppable: B gives up on it

static const uint8_t UPDATE_KEY[65] = {       // the public half: it can check a signature, never make one
    0x04, 0xa2, 0xc6, 0xff, 0x8d, 0x61, 0xe8, 0x9f, 0x14, 0x40, 0x16, 0x97, 0xa5,
    0x2e, 0xf3, 0x72, 0xbc, 0x96, 0x2f, 0xa8, 0xd9, 0xca, 0xcc, 0xd5, 0xf5, 0x13,
    0xb8, 0x6a, 0xd3, 0x71, 0xc5, 0x32, 0xe4, 0xed, 0xc6, 0xd7, 0x70, 0x0f, 0xc4,
    0x6f, 0xc2, 0x63, 0xe2, 0x27, 0xad, 0x8d, 0x6f, 0x70, 0x8a, 0x89, 0xf7, 0x54,
    0x3d, 0x70, 0xf5, 0x89, 0xa4, 0xc3, 0x10, 0x68, 0xe8, 0xab, 0x2e, 0x0c, 0x24,
};

static char s_steps[200];       // how far the last try got, for the PC to read when it fails
static void step(const char *fmt, ...)
{
    size_t n = strlen(s_steps); va_list a;
    va_start(a, fmt); vsnprintf(s_steps + n, sizeof s_steps - n, fmt, a); va_end(a);
}

#ifdef _WIN32
#define NET_ERR WSAGetLastError()
static bool net_wait(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY || e == WSAEINVAL; }
static bool net_done(int e) { return e == WSAEISCONN; }
#else
#define NET_ERR errno
static bool net_wait(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == EINPROGRESS || e == EALREADY; }
static bool net_done(int e) { return e == EISCONN; }
#endif

mbedtls_ms_time_t mbedtls_ms_time(void) { return pl_ms(); }
static int rng(void *x, unsigned char *out, size_t n) { (void)x; return pl_random(out, n) ? 0 : -1; }

static bool ready(Line *l, int what)        // waits in short steps, so closing the app never has to wait for GitHub
{
    while (!g.quit && !g.launch && !(l->stoppable && g.cancel) && pl_ms() < l->until) {
        struct pollfd p = { .fd = l->fd, .events = what };
        int r = poll(&p, 1, 200);
        if (r < 0) return false;
        if (r > 0) return p.revents & (what | POLLHUP | POLLERR);
    }
    return false;
}

static int line_send(void *x, const unsigned char *d, size_t n)
{
    Line *l = x; int r;
    do {
        if (!ready(l, POLLOUT)) return MBEDTLS_ERR_SSL_TIMEOUT;
        r = send(l->fd, (const char *)d, n, 0);
        if (r < 0 && net_wait(NET_ERR)) pl_sleep(20);
    } while (r < 0 && net_wait(NET_ERR));
    if (r <= 0) step(" send %d/%d", r, NET_ERR);
    return r > 0 ? r : MBEDTLS_ERR_SSL_CONN_EOF;
}

static int line_recv(void *x, unsigned char *d, size_t n)
{
    Line *l = x; int r;
    do {
        if (!ready(l, POLLIN)) return MBEDTLS_ERR_SSL_TIMEOUT;
        r = recv(l->fd, (char *)d, n, 0);
        if (r < 0 && net_wait(NET_ERR)) pl_sleep(20);
    } while (r < 0 && net_wait(NET_ERR));
    if (r <= 0) step(" recv %d/%d", r, NET_ERR);
    return r > 0 ? r : MBEDTLS_ERR_SSL_CONN_EOF;
}

static bool dial(Line *l, const char *host, const char *port)
{
    struct addrinfo hint = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *a = NULL;
    int r = getaddrinfo(host, port, &hint, &a); step("find %d", r);
    if (r || !a) return false;
    bool ok = false;
    l->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (l->fd >= 0) {
#ifdef _WIN32
        u_long on = 1; ioctlsocket(l->fd, FIONBIO, &on);
#else
        fcntl(l->fd, F_SETFL, fcntl(l->fd, F_GETFL, 0) | O_NONBLOCK);
#endif
        // Asking to connect again is the one answer that means the same everywhere: done, still busy, or refused.
        for (int tries = 0, e = 0; !g.quit && !g.launch && pl_ms() < l->until; tries++) {
            r = connect(l->fd, a->ai_addr, a->ai_addrlen); e = r ? NET_ERR : 0;
            ok = !r || net_done(e);
            if (!tries || ok || !net_wait(e)) step(" connect#%d %d/%d", tries, r, e);
            if (ok || !net_wait(e)) break;
            pl_sleep(50);
        }
    } else step(" socket %d", NET_ERR);
    freeaddrinfo(a);
    return ok;
}

const char *update_roots(void) { return ROOTS; }

bool version_read(const char *s, int v[3])      // "0.7.0" or "v0.7.0", and nothing else
{
    if (*s == 'v') s++;
    for (int i = 0; i < 3; i++) {
        int n = 0; v[i] = 0;
        for (; *s >= '0' && *s <= '9' && n < 5; n++) v[i] = v[i] * 10 + *s++ - '0';
        if (!n || *s++ != (i < 2 ? '.' : 0)) return false;
    }
    return true;
}

int version_order(const int a[3], const int b[3])
{
    for (int i = 0; i < 3; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

static Answer parse(const char *s, bool all, char version[16])
{
    int code = 0, v[3];
    const char *body = strstr(s, "\r\n\r\n"), *t;
    if (!body) return all ? ANS_ODD : ANS_MORE;
    if (sscanf(s, "HTTP/1.%*1d %3d", &code) != 1) return ANS_ODD;
    if (code == 403 || code == 429) return ANS_BUSY;
    if (code != 200) return ANS_ODD;
    t = strstr(body, "\"tag_name\"");
    if (t) {
        t += 10; while (*t == ' ' || *t == ':') t++;
        const char *end = *t == '"' ? strchr(t + 1, '"') : NULL;
        if (end) {
            if (end - t - 1 >= 16) return ANS_ODD;
            snprintf(version, 16, "%.*s", (int)(end - t - 1), t + 1);
            if (!version_read(version, v)) return ANS_ODD;
            snprintf(version, 16, "%d.%d.%d", v[0], v[1], v[2]);
            return ANS_OK;
        }
    }
    return all ? ANS_ODD : ANS_MORE;
}

// ---------------------------------------------------------------- one secure connection

typedef struct { Line l; mbedtls_ssl_context ssl; mbedtls_ssl_config conf; mbedtls_x509_crt ca; } Safe;

static void safe_close(Safe *s)
{
    if (s->l.fd >= 0) { mbedtls_ssl_close_notify(&s->ssl); closesock(s->l.fd); }
    mbedtls_ssl_free(&s->ssl); mbedtls_ssl_config_free(&s->conf); mbedtls_x509_crt_free(&s->ca); free(s);
}

static Safe *safe_open(const char *name, const char *address, const char *port, const char *roots, size_t roots_n, bool stoppable, Answer *ans)
{
    Safe *s = calloc(1, sizeof *s); int r;
    *ans = ANS_BROKEN; if (!s) return NULL;
    s->l = (Line){ -1, pl_ms() + PATIENCE, stoppable };
    mbedtls_ssl_init(&s->ssl); mbedtls_ssl_config_init(&s->conf); mbedtls_x509_crt_init(&s->ca);
    mbedtls_platform_set_time(pl_time);
    if (mbedtls_x509_crt_parse(&s->ca, (const unsigned char *)roots, roots_n)
        || mbedtls_ssl_config_defaults(&s->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) goto bad;
    mbedtls_ssl_conf_authmode(&s->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&s->conf, &s->ca, NULL);
    mbedtls_ssl_conf_rng(&s->conf, rng, NULL);
    if (mbedtls_ssl_setup(&s->ssl, &s->conf) || mbedtls_ssl_set_hostname(&s->ssl, name)) goto bad;
    *ans = ANS_OFFLINE;
    if (!dial(&s->l, address, port)) goto bad;
    mbedtls_ssl_set_bio(&s->ssl, &s->l, line_send, line_recv, NULL);
    if ((r = mbedtls_ssl_handshake(&s->ssl))) {
        uint32_t bad = mbedtls_ssl_get_verify_result(&s->ssl); step(" tls -0x%x %x", -r, (unsigned)bad);
        if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED)
            *ans = bad & ~(uint32_t)(MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE) ? ANS_STRANGER : ANS_CLOCK;
        goto bad;
    }
    *ans = ANS_OK; return s;
bad:
    safe_close(s); return NULL;
}

static bool safe_ask(Safe *s, const char *name, const char *path, const char *accept, char *buf, size_t room)
{
    int r, n = snprintf(buf, room, "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: PocketPost\r\nAccept: %s\r\nConnection: close\r\n\r\n", path, name, accept);
    if (n < 0 || (size_t)n >= room) return false;
    for (int at = 0; at < n; at += r) if ((r = mbedtls_ssl_write(&s->ssl, (unsigned char *)buf + at, n - at)) <= 0) return false;
    return true;
}

Answer update_ask(const char *name, const char *address, const char *port, const char *roots, size_t roots_n, char version[16])
{
    enum { ROOM = 32 * 1024 };
    Answer ans = ANS_BROKEN; char *buf = malloc(ROOM + 1);
    version[0] = 0; s_steps[0] = 0;
    Safe *s = buf ? safe_open(name, address, port, roots, roots_n, false, &ans) : NULL;
    if (s) {
        ans = ANS_OFFLINE;
        if (safe_ask(s, name, PATH, "application/vnd.github+json", buf, ROOM)) for (int at = 0; ; ) {
            int r = mbedtls_ssl_read(&s->ssl, (unsigned char *)buf + at, ROOM - at);
            bool all = r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
            if (r < 0 && !all) { step(" read -0x%x at %d", -r, at); break; }
            if (r > 0) at += r;
            buf[at] = 0;
            if ((ans = parse(buf, all || at == ROOM, version)) != ANS_MORE) break;
            ans = ANS_OFFLINE;
        }
        safe_close(s);
    }
    free(buf);
    if (ans != ANS_OK) version[0] = 0;
    return ans;
}

// ---------------------------------------------------------------- fetching a release
// GitHub hands a release's files out from a second address, so this follows it there, and nowhere else.

const Github GITHUB = { NULL, "443", ROOTS, sizeof ROOTS, UPDATE_KEY };

static bool github_host(const char *h)
{
    static const char end[] = ".githubusercontent.com"; size_t n = strlen(h);
    for (const char *c = h; *c; c++) if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '.')) return false;
    return !strcmp(h, "github.com") || (n > sizeof end - 1 && !strcmp(h + n - (sizeof end - 1), end));
}

static const char *header(const char *head, const char *name)      // name in small letters; the value runs to the end of its line
{
    size_t n = strlen(name);
    for (const char *l = strstr(head, "\r\n"); l && l[2] && l[2] != '\r'; l = strstr(l + 2, "\r\n")) {
        size_t i = 0; while (i < n && (l[2 + i] | 32) == name[i]) i++;
        if (i == n && l[2 + n] == ':') { const char *v = l + 3 + n; while (*v == ' ') v++; return v; }
    }
    return NULL;
}

static Answer fetch(const Github *gh, const char *file, uint64_t max, bool (*take)(void *, const uint8_t *, size_t), void *x)
{
    enum { ROOM = 16 * 1024, LONGEST = 3000 };
    char host[100] = "github.com", *buf = malloc(ROOM + 1), *path = malloc(LONGEST); Answer ans = ANS_BROKEN; Safe *s = NULL;
    s_steps[0] = 0;
    if (!buf || !path) goto end;
    snprintf(path, LONGEST, "/Puppyderg/pocket-post/releases/download/%s", file);
    for (int hop = 0; hop < 4; hop++) {
        if (!(s = safe_open(host, gh->address ? gh->address : host, gh->port, gh->roots, gh->roots_n, true, &ans))) goto end;
        ans = ANS_OFFLINE;
        if (!safe_ask(s, host, path, "*/*", buf, ROOM)) goto end;
        int at = 0, r, code = 0; char *body = NULL;
        while (!body) {
            if (at == ROOM) { ans = ANS_ODD; goto end; }
            if ((r = mbedtls_ssl_read(&s->ssl, (unsigned char *)buf + at, ROOM - at)) <= 0) goto end;
            at += r; buf[at] = 0; if (strlen(buf) != (size_t)at && !strstr(buf, "\r\n\r\n")) { ans = ANS_ODD; goto end; }
            body = strstr(buf, "\r\n\r\n");
        }
        body[2] = 0; body += 4; ans = ANS_ODD;
        if (sscanf(buf, "HTTP/1.%*1d %3d", &code) != 1) goto end;
        if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
            const char *to = header(buf, "location"); size_t n = to ? strcspn(to, "\r\n") : 0;
            if (n <= 8 || strncmp(to, "https://", 8)) goto end;
            to += 8; n -= 8; size_t h = strcspn(to, "/?#\r\n");
            if (h >= sizeof host || h >= n || to[h] != '/' || n - h >= LONGEST) goto end;
            snprintf(host, sizeof host, "%.*s", (int)h, to); snprintf(path, LONGEST, "%.*s", (int)(n - h), to + h);
            if (!github_host(host)) { ans = ANS_STRANGER; goto end; }
            safe_close(s); s = NULL; continue;
        }
        if (code == 404) { ans = ANS_MISSING; goto end; }
        if (code == 403 || code == 429 || code >= 500) { ans = ANS_BUSY; goto end; }
        const char *len = header(buf, "content-length"); char *stop = NULL;
        uint64_t total = len && *len >= '0' && *len <= '9' ? strtoull(len, &stop, 10) : 0, got = at - (body - buf);
        if (code != 200 || !stop || *stop != '\r' || !total || total > max || got > total || header(buf, "transfer-encoding")) goto end;
        ans = ANS_BROKEN;
        if (got && !take(x, (uint8_t *)body, got)) goto end;
        while (got < total) {
            s->l.until = pl_ms() + PATIENCE;        // slow is fine, silent isn't
            size_t want = total - got < ROOM ? total - got : ROOM;
            if ((r = mbedtls_ssl_read(&s->ssl, (unsigned char *)buf, want)) <= 0) { step(" read -0x%x at %u", -r, (unsigned)got); ans = ANS_OFFLINE; goto end; }
            if (!take(x, (uint8_t *)buf, r)) goto end;
            got += r;
        }
        ans = ANS_OK; goto end;
    }
    ans = ANS_ODD;
end:
    if (s) safe_close(s);
    free(buf); free(path);
    return ans;
}

// ---------------------------------------------------------------- the signed label
// Every release has a small text file that says what its files are, signed with a key that only WillowToy has.
// It says the version too, so an old release can't be passed off as a new one.

static bool unhex(const char *s, uint8_t *out, int n)
{
    for (int i = 0; i < n * 2; i++) {
        int v = s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : s[i] >= 'a' && s[i] <= 'f' ? s[i] - 'a' + 10 : -1;
        if (v < 0) return false;
        out[i / 2] = i & 1 ? out[i / 2] | v : v << 4;
    }
    return true;
}

bool label_read(const char *s, const uint8_t key[65], Label *out)
{
    const char *sig = strstr(s, "\nsignature "); uint8_t h[32], rs[64]; bool ok = false;
    memset(out, 0, sizeof *out);
    if (!sig || strlen(sig) != 11 + 128 + 1 || sig[11 + 128] != '\n' || !unhex(sig + 11, rs, 64)) return false;
    if (mbedtls_sha256((const uint8_t *)s, sig + 1 - s, h, 0)) return false;
    mbedtls_ecp_group e; mbedtls_ecp_point q; mbedtls_mpi r, t;
    mbedtls_ecp_group_init(&e); mbedtls_ecp_point_init(&q); mbedtls_mpi_init(&r); mbedtls_mpi_init(&t);
    ok = !mbedtls_ecp_group_load(&e, MBEDTLS_ECP_DP_SECP256R1) && !mbedtls_ecp_point_read_binary(&e, &q, key, 65) && !mbedtls_ecp_check_pubkey(&e, &q)
        && !mbedtls_mpi_read_binary(&r, rs, 32) && !mbedtls_mpi_read_binary(&t, rs + 32, 32) && !mbedtls_ecdsa_verify(&e, h, 32, &q, &r, &t);
    mbedtls_ecp_group_free(&e); mbedtls_ecp_point_free(&q); mbedtls_mpi_free(&r); mbedtls_mpi_free(&t);
    if (!ok) return false;
    static const char top[] = "Pocket Post update 1\nversion "; char cia[65], v[16]; unsigned size; int a[3], n = 0;      // only now is any of it worth reading
    if (strncmp(s, top, sizeof top - 1) || sscanf(s + sizeof top - 1, "%15[0-9.]\ncia %64[0-9a-f] %9u\n%n", v, cia, &size, &n) != 3 || !n) return false;
    if (!version_read(v, a) || !unhex(cia, out->cia, 32) || size < 0x2040 || size > (64u << 20)) return false;
    strcpy(out->version, v); out->size = size; return true;
}

typedef struct { char d[1025]; size_t n; } Small;
static bool take_small(void *x, const uint8_t *d, size_t n) { Small *s = x; if (s->n + n >= sizeof s->d || memchr(d, 0, n)) return false; memcpy(s->d + s->n, d, n); s->n += n; s->d[s->n] = 0; return true; }

Answer update_label(const Github *gh, const char *version, Label *out)
{
    char file[40]; Small *s = calloc(1, sizeof *s); if (!s) return ANS_BROKEN;
    snprintf(file, sizeof file, "v%s/update.txt", version);
    Answer a = fetch(gh, file, sizeof s->d - 1, take_small, s);
    if (a == ANS_OK && (!label_read(s->d, gh->key, out) || strcmp(out->version, version))) a = ANS_FORGED;
    free(s); return a;
}

static bool take_file(void *x, const uint8_t *d, size_t n) { if (fwrite(d, 1, n, x) != n) return false; pl_lock(); g.job_done += n; pl_unlock(); return true; }

Answer update_file(const Github *gh, const Label *l, const char *to)        // the file only stays if it is the signed one
{
    char file[40]; snprintf(file, sizeof file, "v%s/PocketPost.cia", l->version);
    FILE *f = fopen(to, "wb"); if (!f) return ANS_BROKEN;
    Answer a = fetch(gh, file, l->size, take_file, f);
    if (fclose(f) && a == ANS_OK) a = ANS_BROKEN;
    if (a == ANS_OK) {      // read it back, so a bad card counts too
        mbedtls_sha256_context c; uint8_t h[32]; size_t n, all = 0; uint8_t *b = malloc(16384);
        a = ANS_BROKEN; mbedtls_sha256_init(&c); mbedtls_sha256_starts(&c, 0);
        if (b && (f = fopen(to, "rb"))) {
            while ((n = fread(b, 1, 16384, f))) { mbedtls_sha256_update(&c, b, n); all += n; }
            fclose(f); mbedtls_sha256_finish(&c, h); a = all == l->size && !memcmp(h, l->cia, 32) ? ANS_OK : ANS_FORGED;
        }
        mbedtls_sha256_free(&c); free(b);
    }
    if (a != ANS_OK) remove(to);
    return a;
}

void updates_run(void *arg)
{
    (void)arg;
    for (int go = 0; go < 3; go++) {
        for (int i = 0; i < (go ? 50 : 10) || !g.online || g.job != JOB_NONE; i++) { if (g.quit || g.launch) return; pl_sleep(100); }     // an install comes first
        char v[16]; int mine[3], theirs[3];
        Answer a = update_ask(HOST, HOST, "443", ROOTS, sizeof ROOTS, v);
        if (g.quit || g.launch) return;
        pl_lock();
        strcpy(g.update_steps, s_steps); g.update = a; g.update_at = pl_ms(); strcpy(g.newest, v);
        g.newer = a == ANS_OK && version_read(APP_VERSION, mine) && version_read(v, theirs) && version_order(mine, theirs) < 0;
        pl_unlock();
        if (a != ANS_OFFLINE) return;       // only a bad connection is worth another try
    }
}
