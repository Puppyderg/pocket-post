// Asks GitHub which version of Pocket Post is the newest. It only reads, and nothing is downloaded or installed from here.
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
#include <mbedtls/platform.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#define HOST "api.github.com"
#define PATH "/repos/Puppyderg/pocket-post/releases?per_page=1"      // GitHub's "latest" leaves betas out, so take the top of the list
#define PATIENCE 20000

typedef struct { int fd; uint64_t until; } Line;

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
    while (!g.quit && !g.launch && pl_ms() < l->until) {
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

Answer update_ask(const char *name, const char *address, const char *port, const char *roots, size_t roots_n, char version[16])
{
    enum { ROOM = 32 * 1024 };
    Line l = { -1, pl_ms() + PATIENCE };
    Answer ans = ANS_OFFLINE; int r; char *buf = malloc(ROOM + 1);
    mbedtls_ssl_context ssl; mbedtls_ssl_config conf; mbedtls_x509_crt ca;
    mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&conf); mbedtls_x509_crt_init(&ca);
    version[0] = 0; s_steps[0] = 0;
    mbedtls_platform_set_time(pl_time);
    if (!buf || mbedtls_x509_crt_parse(&ca, (const unsigned char *)roots, roots_n)
        || mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) { ans = ANS_BROKEN; goto end; }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&conf, &ca, NULL);
    mbedtls_ssl_conf_rng(&conf, rng, NULL);
    if (mbedtls_ssl_setup(&ssl, &conf) || mbedtls_ssl_set_hostname(&ssl, name)) { ans = ANS_BROKEN; goto end; }
    if (!dial(&l, address, port)) goto end;
    mbedtls_ssl_set_bio(&ssl, &l, line_send, line_recv, NULL);
    if ((r = mbedtls_ssl_handshake(&ssl))) {
        uint32_t bad = mbedtls_ssl_get_verify_result(&ssl); step(" tls -0x%x %x", -r, (unsigned)bad);
        if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED)
            ans = bad & ~(uint32_t)(MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE) ? ANS_STRANGER : ANS_CLOCK;
        goto end;
    }
    int n = snprintf(buf, ROOM, "GET " PATH " HTTP/1.1\r\nHost: %s\r\nUser-Agent: PocketPost\r\nAccept: application/vnd.github+json\r\nConnection: close\r\n\r\n", name);
    for (int at = 0; at < n; at += r) if ((r = mbedtls_ssl_write(&ssl, (unsigned char *)buf + at, n - at)) <= 0) goto end;
    for (int at = 0; ; ) {
        r = mbedtls_ssl_read(&ssl, (unsigned char *)buf + at, ROOM - at);
        bool all = r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
        if (r < 0 && !all) { step(" read -0x%x at %d", -r, at); goto end; }
        if (r > 0) at += r;
        buf[at] = 0;
        if ((ans = parse(buf, all || at == ROOM, version)) != ANS_MORE) break;
        ans = ANS_OFFLINE;
    }
    mbedtls_ssl_close_notify(&ssl);
end:
    if (l.fd >= 0) closesock(l.fd);
    mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf); mbedtls_x509_crt_free(&ca); free(buf);
    if (ans != ANS_OK) version[0] = 0;
    return ans;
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
