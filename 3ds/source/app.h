// Pocket Post: state shared by the network thread and the screens, and the
// platform functions each build supplies (main.c on the console, test/host.c on a PC).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define APP_VERSION "0.10.0"
#ifndef APP_PORT
#define APP_PORT 4950
#endif
#ifndef APP_LISTEN
#define APP_LISTEN INADDR_ANY      // the PC tests only listen to their own PC, so Windows has nothing to ask about
#endif
#define APP_TITLE_ID 0x000400000F3C3000ULL
#define UPDATER_ID 0x000400000F3C3100ULL     // a helper that is only installed while updating
#define APP_DIR "/3ds/PocketPost"
#define SAVES_DIR "/3ds/PocketPost-saves"
#define LOG_LINES 4
#define MAX_PAIRS 8
#define MAX_GAMES 400
#define GAME_ROWS 6
#define QUEUE_ROWS 4

typedef enum { JOB_NONE, JOB_INSTALL, JOB_RECEIVE, JOB_SEND, JOB_SAVE, JOB_DELETE } JobKind;
typedef enum { SEEN_OFF, SEEN_ON, SEEN_OTHER } Seen;         // is our screen plugin in this game? OTHER: someone else's plugin is
typedef enum { ASK_NONE, ASK_WAITING, ASK_YES, ASK_NO } AskState;

typedef enum { SW_BOOT, SW_CLOCK, SW_COUNT } Switch;   // the powerful switches: start-up files, and setting the clock

typedef enum { HELD_NO, HELD_PAUSED, HELD_LOST } Held;       // a transfer that stopped partway and can carry on. LOST: the PC went away

// What came of asking GitHub for the newest version. CLOCK: this 3DS's date doesn't fit GitHub's certificate. STRANGER: it wasn't GitHub.
// MISSING: that release has no such file. FORGED: it isn't signed by WillowToy, or isn't what the signature says
typedef enum { ANS_NONE, ANS_OK, ANS_MORE, ANS_OFFLINE, ANS_CLOCK, ANS_STRANGER, ANS_BUSY, ANS_ODD, ANS_BROKEN, ANS_MISSING, ANS_FORGED } Answer;

typedef struct { uint64_t id; char name[60]; Seen seen; } Game;

typedef struct {
    bool online;                // Wi-Fi up and listening
    char ip[16];
    char code[7];               // pairing code on the bottom screen
    int pairs;                  // how many PCs are paired

    AskState ask;               // a PC with the right code is waiting for A or B
    char ask_name[32];
    int ask_what;               // 0: a PC wants to pair. Otherwise 1 + the switch a PC is asking for
    bool allow[SW_COUNT];       // always off when Pocket Post opens, and only a press here turns one on
    bool switches_open; int switch_pick;

    JobKind job;
    char job_name[64];
    uint64_t job_done, job_total, job_start;
    bool cancel;                // B pressed during a transfer
    bool can_pause, pause;      // X pressed, or the PC asked
    Held held;

    char queue[QUEUE_ROWS][64]; // whose turn it is and who is waiting, as the PC tells it
    int nqueue; uint64_t queue_at;

    uint64_t last_contact;      // last accepted request, 0 = none yet
    uint64_t happy_at, sad_at;  // when something last worked or failed
    char log[LOG_LINES][64];    // newest first

    char message[161];          // a note from the PC, until A is pressed
    uint64_t message_at;

    Answer update; uint64_t update_at;      // the check for a newer version
    char newest[16], update_steps[200]; bool newer;      // steps: how far it got, for finding faults

    bool skipped, want_update, want_skip;    // the newer version was turned down; A or B was pressed on the offer

    bool want_new_code, want_forget;
    uint64_t opened;            // when the start animation began, 0 = over or skipped
    bool more;                  // L is held, so the bottom line shows what it adds

    // The Games screen. The network thread fills the list and does the switching.
    bool games_open, games_ready, want_games;
    Game games[MAX_GAMES]; int ngames, pick;
    uint64_t want_flip;         // a game to switch, 0 = none
    int loader;                 // Luma's plugin loader: 1 on, 0 off, -1 can't tell
    uint64_t launch;            // title to start after closing, 0 = none
    bool quit;
} Shared;

extern Shared g;

// ---- supplied by the platform ----
void pl_lock(void);
void pl_unlock(void);
uint64_t pl_ms(void);
void pl_sleep(int ms);
time_t pl_time(time_t *out);                 // the date, for checking certificates
void *pl_task(void (*run)(void *), void *arg);   // a helper thread; NULL if there is none to be had
void pl_task_wait(void *task);
bool pl_random(void *out, size_t n);
int64_t pl_clock(void);                     // the date and time the 3DS shows, in milliseconds since 2000
int32_t pl_clock_set(int64_t ms);            // 0, or a console error number
const char *pl_root(void);                  // prefix for SD paths, e.g. "sdmc:"
bool pl_net_ready(char ip[16]);
uint64_t pl_free_space(void);
uint64_t pl_total_space(void);
bool pl_memory(int part, uint64_t *free_, uint64_t *total);      // the 3DS's own memory: 0 its main part, 1 its DS part. Only looks
bool pl_memory_titles(int *n, uint64_t *size, int *ds_n, uint64_t *ds_size);
void pl_battery(int *percent, bool *charging);   // percent -1 if unknown

typedef struct {
    uint64_t id, size;
    uint16_t version;
    char name[128], publisher[96], code[17];
    uint32_t name_error;        // why the name is blank, 0 if it isn't
} Title;
int pl_title_count(void);                   // SD titles only; loads the list, <0 on error
bool pl_title_brief(int i, Title *out);      // its id, size and version only, which is quick
bool pl_title(int i, Title *out);            // all of it, which means opening the title
bool pl_title_installed(uint64_t id);

// Install to the SD card. Every call returns 0 or a console error number.
int32_t pl_install_begin(bool over);         // over: replace a title that is already there
int32_t pl_install_write(uint64_t at, const void *data, uint32_t n);
int32_t pl_install_finish(void);
void pl_install_cancel(void);
int32_t pl_uninstall(uint64_t id);
int32_t pl_install_updater(void);            // it travels inside this app
int pl_loader(void);                         // Luma's plugin loader: 1 on, 0 off, -1 can't tell
const uint8_t *pl_plugin(size_t *size);      // the screen plugin, which travels inside this app
int pl_card(Title *out);                     // the game card slot: 0 empty, 1 a 3DS game, 2 a DS game, -1 unreadable

// A title's save as a folder: root is what to put in front of "/".
typedef enum { FROM_SD, FROM_CARD, FROM_EXTRA } SaveKind;      // EXTRA: what some games keep outside their save
typedef enum { SAVE_OK, SAVE_NONE, SAVE_EMPTY, SAVE_ERROR, SAVE_RAW } SaveState;     // EMPTY: it opens but holds no files. RAW: copied, but can't be put back
SaveState pl_save_open(SaveKind kind, uint64_t id, char root[64]);
bool pl_make_sized(const char *path, uint64_t size);           // extra data files can't grow, so they are made full size
int32_t pl_gba_save(uint64_t id, const char *to, uint64_t *size);      // Game Boy Advance games keep theirs elsewhere
extern int32_t pl_save_code;            // what the console said when a save would not open
bool pl_save_close(SaveKind kind, uint64_t id, bool keep_changes);

// ---- server.c ----
void server_run(void);                      // until g.quit
bool path_ok(const char *p);
bool path_protected(const char *p);
bool never_removed(const char *p);
bool title_allowed(uint64_t id);
const char *cia_check(const uint8_t *d, size_t n, uint64_t total, uint64_t *id);

// ---- updates.c ----
void updates_run(void *);                   // asks once, then ends
Answer update_ask(const char *name, const char *address, const char *port, const char *roots, size_t roots_n, char version[16]);
const char *update_roots(void);             // who is allowed to vouch for GitHub
bool version_read(const char *s, int v[3]);
int version_order(const int a[3], const int b[3]);
typedef struct { const char *address, *port, *roots; size_t roots_n; const uint8_t *key; } Github;      // address NULL: the real one
typedef struct { char version[16]; uint8_t cia[32]; uint32_t size; } Label;
extern const Github GITHUB;
bool label_read(const char *s, const uint8_t key[65], Label *out);
Answer update_label(const Github *gh, const char *version, Label *out);
Answer update_file(const Github *gh, const Label *l, const char *to);

// ---- sha256.c ----
void hmac_sha256(const uint8_t *key, size_t kn, const uint8_t *msg, size_t n, uint8_t out[32]);

// ---- pake.c ----
bool x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);     // false if the result is useless
void pake_point(const char *code, uint8_t out[32]);

// ---- ui.c ----
void ui_top(uint64_t now, float eye);       // eye: -1..1 for 3D, 0 for flat
void ui_bottom(uint64_t now);
bool ui_opening(uint64_t now);              // is the envelope still in the way?
bool ui_offer(uint64_t now);                // is it asking whether to update?
bool ui_switches(void);                     // is the Switches screen the one showing?
bool ui_games(void);                        // is the Games screen the one showing?

// ---- drawing, supplied by the platform ----
enum { SPR_IDLE = 0, SPR_SLEEP = 8, SPR_WAVE = 17, SPR_JOG = 25, SPR_CHEER = 33, SPR_WORRY = 41, SPR_PARCEL = 50, SPR_TEA = 51, SPR_PAUSE = 59, SPR_PLAY = 60 };
enum { AL_LEFT, AL_CENTER, AL_RIGHT };
void gfx_rect(float x, float y, float w, float h, uint32_t rgba);   // 0xRRGGBBAA
void gfx_sprite(int id, float x, float y, float scale);
void gfx_scene(int frame);
void gfx_text(const char *s, float x, float y, float scale, uint32_t rgba, int align, float max_w);
