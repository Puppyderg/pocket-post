// Pairing maths. The six digits on the screen pick a secret starting point on
// Curve25519, and both sides do a key exchange from there (the CPace idea). Someone
// listening learns nothing they can test codes against, and someone in the middle
// gets one guess per attempt. Field arithmetic follows TweetNaCl (public domain).
#include "app.h"
#include <string.h>

typedef int64_t Fe[16];
static const Fe ONE = {1}, A24 = {0xDB41, 1}, CURVE_A = {486662 & 0xFFFF, 486662 >> 16};

static void carry(Fe o)
{
    for (int i = 0; i < 16; i++) {
        o[i] += 1LL << 16;
        int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c * 65536;
    }
}

static void swap_if(Fe p, Fe q, int b)          // same steps either way, so timing says nothing
{
    int64_t c = ~((int64_t)b - 1);
    for (int i = 0; i < 16; i++) { int64_t t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; }
}

static void add(Fe o, const Fe a, const Fe b) { for (int i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void sub(Fe o, const Fe a, const Fe b) { for (int i = 0; i < 16; i++) o[i] = a[i] - b[i]; }

static void mul(Fe o, const Fe a, const Fe b)
{
    int64_t t[31] = {0};
    for (int i = 0; i < 16; i++) for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    memcpy(o, t, sizeof(Fe));
    carry(o); carry(o);
}

static void pack(uint8_t o[32], const Fe n)
{
    Fe m, t; memcpy(t, n, sizeof t);
    carry(t); carry(t); carry(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) { m[i] = t[i] - 0xffff - ((m[i-1] >> 16) & 1); m[i-1] &= 0xffff; }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        swap_if(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) { o[2*i] = t[i] & 0xff; o[2*i+1] = t[i] >> 8; }
}

static void unpack(Fe o, const uint8_t n[32])
{
    for (int i = 0; i < 16; i++) o[i] = n[2*i] + ((int64_t)n[2*i+1] << 8);
    o[15] &= 0x7fff;
}

static void power(Fe o, const Fe in, int skip1, int skip2)      // 2^254-1 with two bits left out
{
    Fe c; memcpy(c, in, sizeof c);
    for (int a = 252; a >= 0; a--) { mul(c, c, c); if (a != skip1 && a != skip2) mul(c, c, in); }
    memcpy(o, c, sizeof c);
}

static void invert(Fe o, const Fe in)           // in^(p-2), p-2 = 2^255 - 21
{
    Fe c; memcpy(c, in, sizeof c);
    for (int a = 253; a >= 0; a--) { mul(c, c, c); if (a != 2 && a != 4) mul(c, c, in); }
    memcpy(o, c, sizeof c);
}

bool x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
{
    uint8_t z[32], any = 0; Fe x, a = {1}, b, c = {0}, d = {1}, e, f;
    memcpy(z, scalar, 32); z[31] = (z[31] & 127) | 64; z[0] &= 248;
    unpack(x, point); memcpy(b, x, sizeof b);
    for (int i = 254; i >= 0; i--) {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        swap_if(a, b, r); swap_if(c, d, r);
        add(e, a, c); sub(a, a, c); add(c, b, d); sub(b, b, d);
        mul(d, e, e); mul(f, a, a); mul(a, c, a); mul(c, b, e);
        add(e, a, c); sub(a, a, c); mul(b, a, a); sub(c, d, f);
        mul(a, c, A24); add(a, a, d); mul(c, c, a); mul(a, d, f); mul(d, b, x); mul(b, e, e);
        swap_if(a, b, r); swap_if(c, d, r);
    }
    invert(c, c); mul(a, a, c); pack(out, a);
    for (int i = 0; i < 32; i++) any |= out[i];
    return any != 0;                            // zero means the other side sent a useless point
}

void pake_point(const char *code, uint8_t out[32])      // Elligator 2: any 32 bytes to a point
{
    static const char label[] = "Pocket Post pairing 2: code";
    uint8_t h[32]; Fe r, x, y, g, t;
    hmac_sha256((const uint8_t *)label, sizeof label - 1, (const uint8_t *)code, strlen(code), h);
    unpack(r, h);
    mul(t, r, r); add(t, t, t); add(t, t, ONE); invert(t, t);
    mul(x, t, CURVE_A); sub(x, (Fe){0}, x); carry(x); carry(x);         // x = -A / (1 + 2r^2)
    sub(y, (Fe){0}, x); sub(y, y, CURVE_A); carry(y); carry(y);         // the other candidate, -x - A
    add(g, x, CURVE_A); mul(g, g, x); add(g, g, ONE); mul(g, g, x);     // is x^3 + Ax^2 + x a square?
    power(g, g, 0, 3);                                                  // g^((p-1)/2): 1, 0 or -1
    pack(h, g); swap_if(x, y, h[31] & 1);
    pack(out, x);
}
