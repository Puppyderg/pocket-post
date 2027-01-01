// Both screens. Only talks to the gfx_ functions, so the same code draws the PC previews.
// Art is drawn at exactly 2x, so its pixels stay square.
#include "app.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define INK    0x3B2A4AFF
#define SOFT   0x7A6684FF
#define PAPER  0xFFF6E3FF
#define EDGE   0xE3CBA8FF
#define NIGHT  0x2C2148FF
#define TEAL   0x2F7F83FF
#define TEAL_D 0x1F5A63FF
#define RED    0xD9534AFF
#define GOLD   0xF6C65BFF
#define WHITE  0xFFFFFFFF

typedef enum { MOOD_IDLE, MOOD_SLEEP, MOOD_WAVE, MOOD_JOG, MOOD_CHEER, MOOD_WORRY, MOOD_TEA } Mood;

// The network thread can stamp a time just after this frame read the clock, so "later than now" counts as now.
static bool since(uint64_t now, uint64_t at, uint64_t ms) { return at && (now < at || now - at < ms); }

static Mood mood(uint64_t now)
{
    if (g.ask == ASK_WAITING) return MOOD_WAVE;
    if (g.job == JOB_NONE && since(now, g.message_at, 5000)) return MOOD_WAVE;
    if (g.job != JOB_NONE) return g.held == HELD_NO ? MOOD_JOG : MOOD_TEA;
    if (since(now, g.sad_at, 6000) || !g.online) return MOOD_WORRY;
    if (since(now, g.happy_at, 4000)) return MOOD_CHEER;
    if (ui_games() || since(now, g.last_contact, 60000)) return MOOD_IDLE;
    return g.pairs ? MOOD_SLEEP : MOOD_IDLE;
}

static int bounce(int t, int first, int last)       // first..last..first
{
    int n = last - first, k = t % (2 * n);
    return first + (k <= n ? k : 2 * n - k);
}

static void box(float x, float y, float w, float h, uint32_t c)     // chunky pixel corners
{
    gfx_rect(x + 4, y, w - 8, 2, c); gfx_rect(x + 2, y + 2, w - 4, 2, c);
    gfx_rect(x, y + 4, w, h - 8, c);
    gfx_rect(x + 2, y + h - 4, w - 4, 2, c); gfx_rect(x + 4, y + h - 2, w - 8, 2, c);
}

static void card(float x, float y, float w, float h)
{
    box(x, y + 2, w, h, 0x00000040); box(x, y, w, h, EDGE); box(x + 2, y + 2, w - 4, h - 4, PAPER);
}

// ---- the start: an envelope with a paw seal opens, and the panda jogs out to work. Everything else is already running behind it.
#define OPEN_AT 750
#define OPEN_FOR 500
#define HOME_AT 1700

static uint64_t intro(uint64_t now)         // milliseconds into it, or past the end
{
    if (!g.opened || g.ask == ASK_WAITING || g.job != JOB_NONE) return HOME_AT;
    return now > g.opened ? now - g.opened : 0;
}

bool ui_opening(uint64_t now) { return intro(now) < OPEN_AT + OPEN_FOR; }

static void envelope(uint64_t t, int w, float eye)
{
    if (t >= OPEN_AT + OPEN_FOR) return;
    float p = t > OPEN_AT ? (t - OPEN_AT) / (float)OPEN_FOR : 0; p = p * p * (3 - 2 * p);
    int low = (int)(p * 250) & ~1, up = -((int)(p * 170) & ~1), mid = w / 2; float e = eye * 2;
    gfx_rect(0, low, w, 240, PAPER);
    for (int x = 0; x < w; x += 40) { gfx_rect(x, low + 228, 20, 12, RED); gfx_rect(x + 20, low + 228, 20, 12, TEAL); }     // airmail edge
    for (int y = 0; y < 112; y += 4) {      // the flap, a triangle in steps
        int in = y * mid / 112 & ~1;
        gfx_rect(in, y + up + 4, w - 2 * in, 4, 0x3B2A4A30); gfx_rect(in, y + up, w - 2 * in, 4, EDGE);
        gfx_rect(in + 4, y + up, w - 2 * in - 8 > 0 ? w - 2 * in - 8 : 0, 4, 0xF3E2C6FF);
    }
    if (w == 400) {
        gfx_text("Pocket Post", mid + e, low + 148, 1.15f, INK, AL_CENTER, 0);
        gfx_text("Special delivery!", mid + e, low + 188, .55f, SOFT, AL_CENTER, 0);
    }
    if (t < 200) return;
    int big = t < 260 ? 6 : 0, x = mid - 24, y = up + 84 + (t >= 260 && t < 320 ? 2 : 0);       // pressed on with a thump
    box(x - big + e, y + 2 - big, 48 + 2 * big, 48 + 2 * big, 0x00000040); box(x - big + e, y - big, 48 + 2 * big, 48 + 2 * big, RED);
    box(x + 15 + e, y + 24, 18, 14, PAPER);                                                     // a paw
    gfx_rect(x + 9 + e, y + 17, 6, 8, PAPER); gfx_rect(x + 17 + e, y + 10, 6, 8, PAPER); gfx_rect(x + 25 + e, y + 10, 6, 8, PAPER); gfx_rect(x + 33 + e, y + 17, 6, 8, PAPER);
}

static void top(uint64_t now, float eye);
static void bottom(uint64_t now);
void ui_top(uint64_t now, float eye) { top(now, eye); envelope(intro(now), 400, eye); }
void ui_bottom(uint64_t now) { bottom(now); envelope(intro(now), 320, 0); }

static void top(uint64_t now, float eye)
{
    static Mood was; static uint64_t from;
    Mood m = mood(now);
    if (m != was) { was = m; from = now; }
    int t = (now - from) / 130, f = SPR_IDLE;
    char say[96];

    // The smoke plays through, then the scene rests a moment.
    gfx_scene((now / 200) % 8);

    for (int i = 0; i < 9; i++) {       // fireflies
        float a = now / 1000.0f + i * 2.1f;
        int x = 20 + i * 43 + (int)(sinf(a * .6f) * 14), y = 128 + (i * 37) % 60 + (int)(cosf(a * .8f) * 10);
        float glow = sinf(a * 1.7f);
        if (glow > 0) { gfx_rect((x & ~1) - 2 + eye * 2, (y & ~1) - 2, 6, 6, 0xFFE98A00 | (int)(glow * 70)); gfx_rect((x & ~1) + eye * 2, y & ~1, 2, 2, 0xFFF6B000 | (int)(glow * 255)); }
    }

    switch (m) {
    case MOOD_IDLE:
        f = SPR_IDLE + ((t % 26) < 8 ? t % 26 : 0);
        snprintf(say, sizeof say, ui_games() ? "Which games may I peek at?" : g.pairs ? "Ready for the next delivery!" : "Hi! Type my code on your PC.");
        break;
    case MOOD_SLEEP:
        f = t < 8 ? SPR_SLEEP + t / 2 : bounce(t / 4, SPR_SLEEP + 4, SPR_SLEEP + 7);
        say[0] = 0; break;
    case MOOD_WAVE: f = SPR_WAVE + t % 8; snprintf(say, sizeof say, g.ask == ASK_WAITING ? "Someone's at the door!" : "You've got mail!"); break;
    case MOOD_JOG:
        f = SPR_JOG + (int)((now - from) / 90) % 8;
        snprintf(say, sizeof say, g.job == JOB_INSTALL ? "Installing. Almost like magic!" : g.job == JOB_SEND ? "Off to your PC it goes!" : g.job == JOB_SAVE ? "Careful with this one..." : g.job == JOB_DELETE ? "Tidying up!" : "Parcel coming in!");
        break;
    case MOOD_TEA:
        f = SPR_TEA + ((t % 30) < 16 ? t % 30 / 2 : 0);
        snprintf(say, sizeof say, g.held == HELD_PAUSED ? "Tea break! Press X to carry on." : "Waiting for your PC to come back."); break;
    case MOOD_CHEER: f = SPR_CHEER + t % 8; snprintf(say, sizeof say, "Delivered!"); break;
    default:
        f = t < 4 ? SPR_WORRY + t : bounce(t / 2, SPR_WORRY + 4, SPR_WORRY + 8);
        snprintf(say, sizeof say, g.online ? "Oh no, that one didn't work." : "I can't find the Wi-Fi..."); break;
    }

    // Parcels hop along the path: towards the hut when they arrive, away when they leave.
    if (m == MOOD_JOG) for (int i = 0; i < 4; i++) {
        float p = fmodf((now - from) / 3600.0f + i * .25f, 1.0f);
        float x = g.job == JOB_SEND || g.job == JOB_DELETE ? 80 + p * 330 : 410 - p * 330;
        float y = 134 - fabsf(sinf(p * 22.0f)) * 16;
        gfx_rect(((int)x & ~1) + 14 + eye * 2, 184, 36, 4, 0x00000050);
        gfx_sprite(SPR_PARCEL, ((int)x & ~1) + eye * 2, (int)y & ~1, 2);
    }

    float mx = 196;
    uint64_t in = intro(now);
    if (in < HOME_AT) {         // on the way out of the hut
        float p = in > OPEN_AT ? (in - OPEN_AT) / (float)(HOME_AT - OPEN_AT) : 0;
        mx = (int)(40 + 156 * p) & ~1; f = SPR_JOG + (int)(in / 90) % 8; say[0] = 0; m = MOOD_IDLE;
    }
    gfx_rect(mx + 26 + eye * 2.5f, 188, 76, 6, 0x00000050);
    gfx_sprite(f, mx + eye * 2.5f, 70, 2);

    if (m == MOOD_SLEEP) for (int i = 0; i < 3; i++) {
        float p = fmodf(now / 2600.0f + i / 3.0f, 1.0f);
        gfx_text("z", mx + 98 + p * 34 + sinf(p * 9) * 4 + eye * 3, 84 - p * 50, .45f + p * .35f, 0xFFFFFF00 | (int)((1 - p) * 230), AL_LEFT, 0);
    }
    if ((m == MOOD_IDLE || m == MOOD_SLEEP) && in >= HOME_AT && g.update == ANS_OK && since(now, g.update_at, 6000)) snprintf(say, sizeof say, g.newer ? "Ooh, there's a newer me!" : "I'm the newest version!");
    if (say[0]) {
        float w = 240, x = 142 + eye * 3, y = 14 + ((now / 500) % 2) * 2;
        box(x - 2, y - 2, w + 4, 38, INK); box(x, y, w, 34, PAPER);
        gfx_rect(x + 110, y + 34, 12, 4, PAPER); gfx_rect(x + 114, y + 38, 8, 4, PAPER); gfx_rect(x + 118, y + 42, 4, 4, PAPER);
        gfx_text(say, x + w / 2, y + 8, .56f, INK, AL_CENTER, w - 16);
    }
}

static void size_text(char *out, size_t n, uint64_t v)
{
    if (v >= 1000000000ULL) snprintf(out, n, "%.2f GB", v / 1e9);
    else if (v >= 1000000) snprintf(out, n, "%.1f MB", v / 1e6);
    else snprintf(out, n, "%u KB", (unsigned)((v + 999) / 1000));
}

static void button(float x, float y, float w, const char *key, const char *what, uint32_t c)
{
    box(x, y + 2, w, 28, 0x00000040); box(x, y, w, 28, c);
    box(x + 5, y + 4, 20, 20, PAPER); gfx_text(key, x + 15, y + 5, .55f, INK, AL_CENTER, 18);
    gfx_text(what, x + 31, y + 5, .55f, WHITE, AL_LEFT, w - 36);
}

static bool update_strip(float y)       // a newer version is out
{
    char a[64]; if (!g.newer) return false;
    box(14, y, 292, 18, GOLD); snprintf(a, sizeof a, "Version %s is out on GitHub!", g.newest);
    gfx_text(a, 160, y + 2, .45f, INK, AL_CENTER, 280); return true;
}

static void note_text(const char *s, float x, float y, float w)     // wraps by letters, up to four lines
{
    for (int line = 0; line < 4 && *s; line++) {
        size_t n = strlen(s), cut = n;
        if (n > 42) {
            cut = 42;
            while (cut && s[cut] != ' ') cut--;
            if (!cut) for (cut = 42; cut && ((unsigned char)s[cut] & 0xC0) == 0x80; ) cut--;
        }
        char l[164]; snprintf(l, sizeof l, "%.*s", (int)cut, s);
        gfx_text(l, x, y + line * 17, .5f, INK, AL_LEFT, w);
        for (s += cut; *s == ' '; ) s++;
    }
}

bool ui_offer(uint64_t now)
{
    return g.newer && !g.skipped && !g.want_skip && !g.want_update && g.ask == ASK_NONE && g.job == JOB_NONE && !g.message[0] && !g.games_open && !g.switches_open && !ui_opening(now) && !(g.nqueue > 1 && since(now, g.queue_at, 20 * 60000));
}

bool ui_switches(void) { return g.switches_open && g.ask != ASK_WAITING && g.job == JOB_NONE && !g.message[0]; }

static void switches(void)
{
    static const char *const name[] = { "Start-up files", "Set the clock" };
    static const char *const what[][2] = { { "A paired PC may add, replace and delete files", "in /luma and /gm9, and replace boot.firm." }, { "A paired PC may set this 3DS's date and time.", "" } };
    gfx_rect(0, 0, 320, 240, NIGHT); gfx_rect(0, 0, 320, 28, TEAL); gfx_rect(0, 28, 320, 2, TEAL_D);
    gfx_text("Powerful switches", 10, 4, .6f, WHITE, AL_LEFT, 220);
    for (int i = 0; i < SW_COUNT; i++) {
        float y = 38 + i * 68; bool on = g.allow[i];
        card(8, y, 304, 62); if (i == g.switch_pick) box(12, y + 4, 296, 20, GOLD);
        gfx_text(name[i], 20, y + 6, .52f, INK, AL_LEFT, 200);
        box(258, y + 6, 40, 16, on ? RED : 0xA796AEFF); box(on ? 282 : 260, y + 8, 14, 12, WHITE);
        gfx_text(on ? "On" : "Off", 252, y + 7, .44f, on ? RED : i == g.switch_pick ? INK : SOFT, AL_RIGHT, 0);
        gfx_text(what[i][0], 20, y + 28, .42f, SOFT, AL_LEFT, 284); gfx_text(what[i][1], 20, y + 43, .42f, SOFT, AL_LEFT, 284);
    }
    gfx_text("A mistake in the start-up files can stop a 3DS starting.", 160, 177, .42f, 0xFFD0C8FF, AL_CENTER, 304);
    gfx_text("Both switch off when Pocket Post closes.", 160, 194, .42f, 0xD8CBEFFF, AL_CENTER, 304);
    gfx_text("A  Switch", 10, 215, .46f, 0xD8CBEFFF, AL_LEFT, 0); gfx_text("B  Back", 310, 215, .46f, 0xD8CBEFFF, AL_RIGHT, 0);
}

bool ui_games(void) { return !g.switches_open && g.games_open && g.ask != ASK_WAITING && g.job == JOB_NONE && !g.message[0]; }

static void games(void)
{
    char a[64]; int page = g.pick / GAME_ROWS, pages = (g.ngames + GAME_ROWS - 1) / GAME_ROWS;
    gfx_rect(0, 0, 320, 240, NIGHT); gfx_rect(0, 0, 320, 28, TEAL); gfx_rect(0, 28, 320, 2, TEAL_D);
    gfx_text("Let Claude see and play", 10, 4, .6f, WHITE, AL_LEFT, 220);
    card(8, 36, 304, 172);
    if (!g.games_ready) gfx_text("Looking through your games...", 160, 110, .52f, SOFT, AL_CENTER, 0);
    else if (!g.ngames) gfx_text("There are no games on the SD card.", 160, 110, .52f, SOFT, AL_CENTER, 0);
    else {
        snprintf(a, sizeof a, "%d of %d", page + 1, pages); gfx_text(a, 310, 6, .5f, 0xD6F3E8FF, AL_RIGHT, 0);
        for (int r = 0; r < GAME_ROWS && page * GAME_ROWS + r < g.ngames; r++) {
            int i = page * GAME_ROWS + r; float y = 42 + r * 27; const Game *m = &g.games[i];
            if (i == g.pick) box(14, y, 292, 26, GOLD);
            gfx_text(m->name, 24, y + 5, .5f, INK, AL_LEFT, 205);
            if (m->seen == SEEN_OTHER) gfx_text("other plugin", 298, y + 6, .42f, i == g.pick ? INK : SOFT, AL_RIGHT, 0);
            else { bool on = m->seen == SEEN_ON; box(258, y + 5, 40, 16, on ? TEAL : 0xA796AEFF); box(on ? 282 : 260, y + 7, 14, 12, WHITE); gfx_text(on ? "On" : "Off", 252, y + 6, .44f, on ? TEAL_D : i == g.pick ? INK : SOFT, AL_RIGHT, 0); }
        }
    }
    if (g.games_ready && !g.loader) gfx_text("Luma's plugin loader is off. Turn it on: L + Down + SELECT", 160, 217, .44f, 0xFFD0C8FF, AL_CENTER, 304);
    else { gfx_text("A  Switch", 10, 215, .46f, 0xD8CBEFFF, AL_LEFT, 0); gfx_text("Left/Right  Page", 160, 215, .46f, 0xD8CBEFFF, AL_CENTER, 0); gfx_text("B  Back", 310, 215, .46f, 0xD8CBEFFF, AL_RIGHT, 0); }
}

static void bottom(uint64_t now)
{
    if (ui_switches()) { switches(); return; }
    if (ui_games()) { games(); return; }
    char a[96], b[32], c[32];
    gfx_rect(0, 0, 320, 240, NIGHT);
    gfx_rect(0, 0, 320, 28, TEAL); gfx_rect(0, 28, 320, 2, TEAL_D);
    gfx_text("Pocket Post", 10, 4, .62f, WHITE, AL_LEFT, 0);
    snprintf(a, sizeof a, "%s", g.online ? g.ip : "No Wi-Fi");
    gfx_text(a, 310, 6, .5f, g.online ? 0xD6F3E8FF : 0xFFD0C8FF, AL_RIGHT, 0);
    for (int x = 0; x < 320; x += 32) { gfx_rect(x, 30, 16, 4, RED); gfx_rect(x + 16, 30, 16, 4, PAPER); }     // airmail edge
    if (g.allow[SW_BOOT] || g.allow[SW_CLOCK]) {        // never let an open switch go unnoticed
        snprintf(a, sizeof a, "Unlocked: %s%s%s", g.allow[SW_BOOT] ? "start-up files" : "", g.allow[SW_BOOT] && g.allow[SW_CLOCK] ? " and " : "", g.allow[SW_CLOCK] ? "the clock" : "");
        gfx_rect(0, 30, 320, 12, RED); gfx_text(a, 160, 30, .38f, WHITE, AL_CENTER, 310);
    }

    card(8, 42, 304, 82);
    if (g.ask == ASK_WAITING) {
        if (!g.ask_what) snprintf(a, sizeof a, "Let %s connect?", g.ask_name);
        else snprintf(a, sizeof a, g.ask_what == 1 + SW_BOOT ? "Let the PC change start-up files?" : "Let the PC set the date and time?");
        gfx_text(a, 160, 52, .62f, INK, AL_CENTER, 284);
        button(24, 84, 130, "A", g.ask_what ? "Yes, unlock" : "Yes, let in", TEAL); button(166, 84, 130, "B", "No", RED);
    } else if (g.job != JOB_NONE) {
        uint64_t done = g.job_done, total = g.job_total, ms = now > g.job_start ? now - g.job_start : 0;
        float p = total ? (float)((double)done / total) : 0; if (p > 1) p = 1;
        snprintf(a, sizeof a, "%s %s", g.job == JOB_INSTALL ? "Installing" : g.job == JOB_SEND ? "Sending" : g.job == JOB_SAVE ? "Looking after" : g.job == JOB_DELETE ? "Clearing" : "Receiving", g.job_name);
        float w = g.can_pause ? 232 : 280;
        gfx_text(a, 20, 50, .52f, INK, AL_LEFT, w);
        box(20, 78, w, 14, EDGE); if (p > .04f) box(22, 80, (w - 4) * p, 10, g.held == HELD_NO ? GOLD : 0xC9B79CFF);
        gfx_sprite(SPR_PARCEL, 20 + (int)((w - 32) * p), 66, 1);
        if (g.can_pause) gfx_sprite(g.pause ? SPR_PLAY : SPR_PAUSE, 266, 68, 1);
        bool files = g.job == JOB_SAVE || g.job == JOB_DELETE;
        size_text(b, sizeof b, done); size_text(c, sizeof c, total);
        if (g.held != HELD_NO) snprintf(a, sizeof a, "%s at %s of %s", g.held == HELD_PAUSED ? "Paused" : "Waiting for the PC", b, c);
        else if (done == total && g.job == JOB_INSTALL) snprintf(a, sizeof a, "Finishing up...");
        else if (files) snprintf(a, sizeof a, "%u files", (unsigned)done);
        else snprintf(a, sizeof a, "%s of %s", b, c);
        gfx_text(a, 20, 100, .46f, SOFT, AL_LEFT, 0);
        if (!files && ms > 1500 && done < total && g.held == HELD_NO) {
            size_text(b, sizeof b, done * 1000 / ms); snprintf(a, sizeof a, "%s/s", b);
            gfx_text(a, 20 + w, 100, .46f, SOFT, AL_RIGHT, 0);
        }
    } else if (g.message[0]) {
        note_text(g.message, 20, 50, 280);
    } else {
        gfx_text("Pairing code", 160, 47, .48f, SOFT, AL_CENTER, 0);
        for (int i = 0; i < 6 && g.code[i]; i++) {      // six little stamps
            float x = 35 + i * 42 + (i > 2 ? 4 : 0), y = 68; char d[2] = { g.code[i], 0 };
            gfx_rect(x, y, 36, 44, i & 1 ? TEAL : RED);
            for (int k = 0; k < 5; k++) { gfx_rect(x + 2 + k * 7, y, 4, 2, PAPER); gfx_rect(x + 2 + k * 7, y + 42, 4, 2, PAPER); }
            gfx_rect(x + 4, y + 5, 28, 34, WHITE);
            gfx_text(d, x + 18, y + 7, .95f, INK, AL_CENTER, 0);
        }
    }

    card(8, 130, 304, 76);
    if (ui_offer(now)) {
        snprintf(a, sizeof a, "Version %s is out!", g.newest); gfx_text(a, 160, 138, .54f, INK, AL_CENTER, 280);
        button(22, 166, 130, "A", "Update me", TEAL); button(168, 166, 130, "B", "Skip this one", 0x8A6FA8FF);
    } else
    if (g.nqueue > 1 && since(now, g.queue_at, 20 * 60000)) {       // chats taking turns
        for (int i = 0; i < g.nqueue; i++) {
            float y = 136 + i * 16; char d[2] = { '0' + i, 0 };
            if (i) { box(18, y + 2, 14, 13, TEAL); gfx_text(d, 25, y + 1, .4f, WHITE, AL_CENTER, 0); } else gfx_rect(20, y + 5, 10, 6, RED);
            gfx_text(g.queue[i], 38, y, .46f, i ? SOFT : INK, AL_LEFT, 262);
        }
    } else if (!g.log[0][0]) {
        update_strip(185);
        gfx_text(g.pairs ? "No post yet today." : "Nothing here yet.", 160, 146, .52f, SOFT, AL_CENTER, 0);
        gfx_text(g.pairs ? "Ask Claude to send something!" : "Pair your PC to get started.", 160, 166, .48f, SOFT, AL_CENTER, 0);
    } else for (int i = 0, n = LOG_LINES - update_strip(185); i < n; i++) if (g.log[i][0]) {
        gfx_rect(20, 142 + i * 16, 4, 4, i ? EDGE : RED);
        gfx_text(g.log[i], 30, 136 + i * 16, .46f, i ? SOFT : INK, AL_LEFT, 270);
    }

    if (g.job != JOB_NONE && g.can_pause) { gfx_text(g.pause ? "X  Carry on" : "X  Pause", 10, 215, .5f, 0xD8CBEFFF, AL_LEFT, 0); gfx_text("B  Stop", 310, 215, .5f, 0xD8CBEFFF, AL_RIGHT, 0); }
    else if (g.job != JOB_NONE) gfx_text("B  Stop", 160, 215, .5f, 0xD8CBEFFF, AL_CENTER, 0);
    else if (g.ask == ASK_NONE && g.message[0]) gfx_text("A  Thanks, little panda!", 160, 215, .5f, 0xD8CBEFFF, AL_CENTER, 0);
    else if (g.ask == ASK_NONE && g.more) { gfx_text("Y  Forget every PC", 10, 215, .46f, 0xFFD0C8FF, AL_LEFT, 0); gfx_text("SELECT  Switches", 310, 215, .46f, 0xD8CBEFFF, AL_RIGHT, 0); }
    else if (g.ask == ASK_NONE) {
        gfx_text("START  Close", 10, 215, .46f, 0xD8CBEFFF, AL_LEFT, 0);
        gfx_text("X  New code", 172, 215, .46f, 0xD8CBEFFF, AL_CENTER, 0);
        gfx_text("Y  Games", 310, 215, .46f, 0xD8CBEFFF, AL_RIGHT, 0);
    }
}
