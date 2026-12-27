// SPDX-License-Identifier: GPL-3.0-only
// Wii front end for SegaSonic The Hedgehog (cheviman/segasonic-port, the arcade game: decompiled V60 program + Z80 sound program,
// big-endian build). It runs the arcade game from <home>/segasonic.assets (made on a computer from your sonic.zip), the picture
// drawn by the GX rectangle by rectangle (s32_scene.cpp, gx_sonic.cpp), the sound through the same ring as the CPS games, pads through astropad / Classic / GameCube.
// Every 300 frames the timing goes to <home>/segasonic.log: "game N us avg" is the number that matters (budget 16667 us).
// No frame skipping: a slow frame slows the game down, it is never dropped.
#include <fat.h>
#include <gccore.h>
#include <malloc.h>
#include <ogc/lwp_watchdog.h>
#include <sys/stat.h>
#include <wiiuse/wpad.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

extern "C" {
#include "game/data.h"
#include "s32/machine.h"
#include "s32/program.h"
#include "s32/video.h" // (its sizes)
#include "sound/chips.h"
}

#include "bootdol.h"
#include "astropad.h"
#include "home.h"
#include "gx_sonic.h"
#include "s32_scene.h"

size_t Mem2Used();
size_t Mem2Peak();
void AudioOpen();
void AudioPush(const int16_t *in, int n, int rate);
unsigned AudioDry();
unsigned AudioBlocks();
unsigned AudioRing();

static void *g_xfbs[3];
static int g_cur;
static void *g_fifo;
static GXRModeObj *g_mode;
static volatile bool g_quit;

// ---- the log: kept in memory while the game runs (no SD write inside a frame), written when it stops ----
static bool g_hold;
static char g_held[24000];
static int g_heldN;
static void Log(const char *fmt, ...) {
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    line[n++] = '\n';
    if (g_hold) {
        if (g_heldN + n > (int)sizeof g_held) g_heldN = 0;
        memcpy(g_held + g_heldN, line, n);
        g_heldN += n;
        return;
    }
    fwrite(line, 1, n, stdout);
    if (g_heldN) {
        if (FILE *f = fopen(HP("/segasonic.log"), "a")) { fwrite(g_held, 1, g_heldN, f); fclose(f); }
        g_heldN = 0;
    }
    if (FILE *f = fopen(HP("/segasonic.log"), "a")) { // opened for every write: libfat only records the size at close
        fwrite(line, 1, n, f);
        fclose(f);
    }
}

static void PowerCb() { g_quit = true; }
static void ReturnToLauncher() {
    astropad::Stop();
    const char *err = BootDol(BootDolPath(), [](u32 sz) -> void * { return ::operator new(sz, std::nothrow); });
    Log("could not return to the launcher: %s", err);
}
static void WaitHome() {
    g_hold = false;
    Log("Press HOME to leave.");
    while (!g_quit) {
        WPAD_ScanPads(); PAD_ScanPads();
        if ((WPAD_ButtonsDown(0) & WPAD_BUTTON_HOME) || (WPAD_ButtonsDown(0) & WPAD_CLASSIC_BUTTON_HOME) || (PAD_ButtonsDown(0) & PAD_BUTTON_START)) break;
        VIDEO_WaitVSync();
    }
    ReturnToLauncher();
    exit(0);
}

// ---- settings: the same keys as the CPS games' cps2.cfg ("video = 240p|480i|480p", "filter = sharp", "deflicker = 0") ----
static bool g_sharp = false;
static bool g_defl = true;
static int g_want = 1; // 0 = 480i, 1 = 240p (default), 2 = 480p
static int g_y0, g_vh;
static void ReadCfg() {
    char line[200];
    if (FILE *f = fopen(HP("/cps2.cfg"), "r")) {
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '#') continue;
            if (strstr(line, "filter") && strstr(line, "sharp")) g_sharp = true;
            if (!strncmp(line, "deflicker", 9)) { const char *q = strchr(line, '='); if (q) g_defl = atoi(q + 1) != 0; }
            if (!strstr(line, "video")) continue;
            if (strstr(line, "480i")) g_want = 0;
            else if (strstr(line, "240")) g_want = 1;
            else if (strstr(line, "480p")) g_want = 2;
        }
        fclose(f);
    }
}
static int g_asgKind[4], g_asgIdx[4]; // <home>/players.cfg (the launcher's "assign players")
static bool g_asg;
static void ReadAssign() {
    if (FILE *f = fopen(HP("/players.cfg"), "r")) {
        char line[64];
        while (fgets(line, sizeof line, f)) {
            int n = 0, idx = 0;
            char kind[8] = {};
            if (sscanf(line, "p%d = %2s%d", &n, kind, &idx) >= 2 && n >= 1 && n <= 4) {
                g_asg = true;
                if (!strcmp(kind, "gc")) { g_asgKind[n - 1] = 1; g_asgIdx[n - 1] = idx; }
                if (!strcmp(kind, "cl")) { g_asgKind[n - 1] = 2; g_asgIdx[n - 1] = idx; }
                if (!strcmp(kind, "as")) { g_asgKind[n - 1] = 3; g_asgIdx[n - 1] = idx > 0 && idx < astropad::kPads ? idx : 0; }
            }
        }
        fclose(f);
    }
}

// ---- video: as the CPS games ----
static void VideoStart() {
    VIDEO_Init();
    const bool pal = VIDEO_GetCurrentTvMode() == VI_PAL;
    switch (g_want) {
    case 1: g_mode = pal ? &TVEurgb60Hz240Ds : &TVNtsc240Ds; break;
    case 2: g_mode = pal ? &TVEurgb60Hz480Prog : &TVNtsc480Prog; break;
    default: g_mode = pal ? &TVEurgb60Hz480IntDf : &TVNtsc480IntDf; break;
    }
    g_xfbs[0] = SYS_AllocateFramebuffer(g_mode);
    g_xfbs[1] = SYS_AllocateFramebuffer(g_mode);
    g_xfbs[2] = SYS_AllocateFramebuffer(g_mode);
    VIDEO_ClearFrameBuffer(g_mode, g_xfbs[1], COLOR_BLACK);
    VIDEO_ClearFrameBuffer(g_mode, g_xfbs[2], COLOR_BLACK);
    VIDEO_Configure(g_mode);
    VIDEO_ClearFrameBuffer(g_mode, g_xfbs[0], COLOR_BLACK);
    console_init(g_xfbs[0], 20, 20, g_mode->fbWidth, g_mode->xfbHeight - 20, g_mode->fbWidth * VI_DISPLAY_PIX_SZ);
    VIDEO_SetNextFramebuffer(g_xfbs[0]);
    VIDEO_SetBlack(FALSE);
    VIDEO_Flush();
    VIDEO_WaitVSync();
    if (g_mode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();
    printf("\x1b[2;0H");
}

// the board's picture, drawn by the GX (gx_sonic.cpp), over the whole screen
enum { kH = S32_VISIBLE_LINES };
static void TvFilter() {
    static const u8 on[7] = {8, 8, 10, 12, 10, 8, 8};
    u8 v[7];
    memcpy(v, on, 7);
    if (!(g_mode->viTVMode & VI_NON_INTERLACE) && g_defl) GX_SetCopyFilter(g_mode->aa, g_mode->sample_pattern, GX_TRUE, v);
    else GX_SetCopyFilter(g_mode->aa, g_mode->sample_pattern, GX_TRUE, g_mode->vfilter);
}

static void GxStart() {
    g_fifo = memalign(32, 256 * 1024);
    memset(g_fifo, 0, 256 * 1024);
    GX_Init(g_fifo, 256 * 1024);
    GXColor black = {0, 0, 0, 255};
    GX_SetCopyClear(black, GX_MAX_Z24);
    GX_SetViewport(0, 0, g_mode->fbWidth, g_mode->efbHeight, 0, 1);
    const f32 yscale = GX_GetYScaleFactor(g_mode->efbHeight, g_mode->xfbHeight);
    const u32 xfbh = GX_SetDispCopyYScale(yscale);
    GX_SetScissor(0, 0, g_mode->fbWidth, g_mode->efbHeight);
    GX_SetDispCopySrc(0, 0, g_mode->fbWidth, g_mode->efbHeight);
    GX_SetDispCopyDst(g_mode->fbWidth, xfbh);
    TvFilter();
    GX_SetFieldMode(g_mode->field_rendering, (g_mode->viHeight == 2 * g_mode->xfbHeight) ? GX_ENABLE : GX_DISABLE);
    GX_SetCullMode(GX_CULL_NONE);
    GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GX_SetColorUpdate(GX_TRUE);
    GX_SetDispCopyGamma(GX_GM_1_0);

    { const int vs = g_mode->efbHeight / kH > 0 ? g_mode->efbHeight / kH : 1; g_vh = kH * vs; g_y0 = (g_mode->efbHeight - g_vh) / 2; }

    GX_SetNumChans(0);
    GX_SetNumTexGens(1);
    GX_SetTexCoordGen(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY);
    Mtx mv;
    guMtxIdentity(mv);
    GX_LoadPosMtxImm(mv, GX_PNMTX0);
}

static u64 g_tConv, g_tGx, g_tWait, g_tSound;
static unsigned g_mostDraws, g_mostQuads;
static void Present() {
    const u64 t0 = gettime();
    g_scene.Build(); // (the board's video at this moment, as rectangles)
    if (g_scene.nDraws > g_mostDraws) g_mostDraws = g_scene.nDraws;
    if (g_scene.nQuads > g_mostQuads) g_mostQuads = g_scene.nQuads;
    const u64 t1 = gettime();
    GxSonicDraw();
    TvFilter();
    GX_SetViewport(0, 0, g_mode->fbWidth, g_mode->efbHeight, 0, 1);
    GX_SetScissor(0, 0, g_mode->fbWidth, g_mode->efbHeight);
    Mtx44 proj;
    guOrtho(proj, 0, g_mode->efbHeight, 0, g_mode->fbWidth, 0, 1);
    GX_LoadProjectionMtx(proj, GX_ORTHOGRAPHIC);
    GxSonicShow(g_mode->fbWidth, g_y0, g_vh);
    GX_DrawDone();
    g_cur = (g_cur + 1) % 3;
    GX_CopyDisp(g_xfbs[g_cur], GX_TRUE);
    GX_Flush();
    g_tConv += t1 - t0;
    g_tGx += gettime() - t1;
}
// the picture is shown at the next refresh after this
static void Show() {
    VIDEO_SetNextFramebuffer(g_xfbs[g_cur]);
    VIDEO_Flush();
}

// ---- input ----
// One button (jump) and the trackball (rolls Sonic) a player. Classic Controller and GameCube pad: D-pad or left stick rolls, A or B the
// button, START start, Z / MINUS coin. Astro City pad: stick rolls, any of its first four buttons is the button. HOME leaves.
static constexpr int kPlayers = 3;
static constexpr int kRoll = 30; // the trackball counts a frame at a full push (as the PC port's keys do)
struct Pad { int dx, dy; bool button, start, coin; };
static int Stick(int v) { // an analog value (-128..127) with a dead zone, to -kRoll..kRoll
    const int dead = 20;
    if (v > -dead && v < dead) return 0;
    const int s = v > 0 ? v - dead : v + dead;
    return s * kRoll / (127 - dead);
}
static Pad DecodePad(u32 pad, s8 sx, s8 sy, u32 wp, bool classic, float cx, float cy) {
    Pad p = {};
    int hx = 0, hy = 0;
    if ((pad & PAD_BUTTON_LEFT) || (wp & WPAD_CLASSIC_BUTTON_LEFT)) hx += kRoll;
    if ((pad & PAD_BUTTON_RIGHT) || (wp & WPAD_CLASSIC_BUTTON_RIGHT)) hx -= kRoll;
    if ((pad & PAD_BUTTON_DOWN) || (wp & WPAD_CLASSIC_BUTTON_DOWN)) hy += kRoll;
    if ((pad & PAD_BUTTON_UP) || (wp & WPAD_CLASSIC_BUTTON_UP)) hy -= kRoll;
    int ax = -Stick(sx), ay = -Stick(sy); // the stick: right is -x, up is -y (the board's counters run the other way)
    if (classic) { ax = -Stick(static_cast<int>(cx * 127)); ay = -Stick(static_cast<int>(cy * 127)); }
    p.dx = hx ? hx : ax;
    p.dy = hy ? hy : ay;
    p.button = (pad & (PAD_BUTTON_A | PAD_BUTTON_B | PAD_BUTTON_X | PAD_BUTTON_Y)) || (wp & (WPAD_CLASSIC_BUTTON_A | WPAD_CLASSIC_BUTTON_B | WPAD_CLASSIC_BUTTON_X | WPAD_CLASSIC_BUTTON_Y));
    p.start = (pad & PAD_BUTTON_START) || (wp & WPAD_CLASSIC_BUTTON_PLUS);
    p.coin = (pad & PAD_TRIGGER_Z) || (wp & WPAD_CLASSIC_BUTTON_MINUS);
    return p;
}
static Pad DecodeAstro(unsigned a) {
    Pad p = {};
    if (a & astropad::kLeft) p.dx += kRoll;
    if (a & astropad::kRight) p.dx -= kRoll;
    if (a & astropad::kDown) p.dy += kRoll;
    if (a & astropad::kUp) p.dy -= kRoll;
    p.button = (a & (astropad::kB1 | astropad::kB2 | astropad::kB4 | astropad::kB5)) != 0;
    p.start = (a & astropad::kStart) != 0;
    p.coin = (a & astropad::kCoin) != 0;
    return p;
}
// called when VBLANK starts, where the arcade board polls its controls
static void OnControls() {
    if (astropad::Poll()) Log("astro pad: %s", astropad::g_status);
    if ((astropad::Bits(0) | astropad::Bits(1)) & astropad::kHome) g_quit = true;
    const u32 padsOn = PAD_ScanPads();
    WPAD_ScanPads();
    Pad pl[4] = {};
    int n = 0;
    for (int a = 0; a < astropad::kPads; a++) if (astropad::Found(a) && n < kPlayers) pl[n++] = DecodeAstro(astropad::Bits(a));
    for (int c = 0; c < 4; c++) {
        u32 type;
        if (WPAD_Probe(c, &type) != WPAD_ERR_NONE) continue;
        const u32 wp = WPAD_ButtonsHeld(c);
        if (wp & (WPAD_CLASSIC_BUTTON_HOME | WPAD_BUTTON_HOME)) g_quit = true;
        if (type == WPAD_EXP_CLASSIC && n < kPlayers) {
            WPADData *d = WPAD_Data(c);
            pl[n++] = DecodePad(0, 0, 0, wp, true, d->exp.classic.ljs.pos.x - d->exp.classic.ljs.center.x > 0 ? (float)(d->exp.classic.ljs.pos.x - d->exp.classic.ljs.center.x) / (d->exp.classic.ljs.max.x - d->exp.classic.ljs.center.x) : (float)(d->exp.classic.ljs.pos.x - d->exp.classic.ljs.center.x) / (d->exp.classic.ljs.center.x - d->exp.classic.ljs.min.x),
                                d->exp.classic.ljs.pos.y - d->exp.classic.ljs.center.y > 0 ? (float)(d->exp.classic.ljs.pos.y - d->exp.classic.ljs.center.y) / (d->exp.classic.ljs.max.y - d->exp.classic.ljs.center.y) : (float)(d->exp.classic.ljs.pos.y - d->exp.classic.ljs.center.y) / (d->exp.classic.ljs.center.y - d->exp.classic.ljs.min.y));
        }
    }
    for (int c = 0; c < 4; c++) {
        if (!(padsOn & (1u << c))) continue;
        const u32 pad = PAD_ButtonsHeld(c);
        if ((pad & (PAD_TRIGGER_L | PAD_TRIGGER_R | PAD_BUTTON_START)) == (PAD_TRIGGER_L | PAD_TRIGGER_R | PAD_BUTTON_START)) g_quit = true;
        if (n < kPlayers) pl[n++] = DecodePad(pad, PAD_StickX(c), PAD_StickY(c), 0, false, 0, 0);
    }
    if (g_asg) {
        for (int s = 0; s < kPlayers; s++) {
            Pad v = {};
            if (g_asgKind[s] == 1 && (padsOn & (1u << g_asgIdx[s]))) v = DecodePad(PAD_ButtonsHeld(g_asgIdx[s]), PAD_StickX(g_asgIdx[s]), PAD_StickY(g_asgIdx[s]), 0, false, 0, 0);
            else if (g_asgKind[s] == 2) {
                u32 type;
                if (WPAD_Probe(g_asgIdx[s], &type) == WPAD_ERR_NONE && type == WPAD_EXP_CLASSIC) v = DecodePad(0, 0, 0, WPAD_ButtonsHeld(g_asgIdx[s]), false, 0, 0);
            }
            if (g_asgKind[s] == 3) v = DecodeAstro(astropad::Bits(g_asgIdx[s]));
            pl[s] = v;
        }
    }
    s32_inputs *in = &s32_board.input;
    // the board's ports are active low: a cleared bit is a pressed button
    in->port_a = static_cast<uint8_t>(0xff & ~(pl[0].button ? 0x01 : 0) & ~(pl[2].button ? 0x04 : 0));
    in->port_b = static_cast<uint8_t>(0xff & ~(pl[1].button ? 0x01 : 0));
    in->port_e = static_cast<uint8_t>(0xff
        & ~(pl[0].coin ? 0x04 : 0) & ~(pl[1].coin ? 0x08 : 0) & ~(pl[2].coin ? 0x40 : 0)
        & ~(pl[0].start ? 0x10 : 0) & ~(pl[1].start ? 0x20 : 0) & ~(pl[2].start ? 0x80 : 0));
    for (int p = 0; p < kPlayers; p++) {
        in->trackball_x[p] = static_cast<uint16_t>(in->trackball_x[p] + pl[p].dx);
        in->trackball_y[p] = static_cast<uint16_t>(in->trackball_y[p] + pl[p].dy);
    }
}

// ---- the EEPROM (settings and high scores): <home>/segasonic.nv, 128 bytes, as the PC port's file (little-endian words) ----
static void LoadEeprom() {
    if (FILE *f = fopen(HP("/segasonic.nv"), "rb")) {
        uint8_t b[sizeof(s32_board.eeprom.data) + 1];
        const size_t got = fread(b, 1, sizeof b, f);
        fclose(f);
        if (got == sizeof(s32_board.eeprom.data)) {
            for (size_t i = 0; i < S32_EEPROM_WORDS; i++) s32_board.eeprom.data[i] = static_cast<uint16_t>(b[2 * i] | b[2 * i + 1] << 8);
            Log("settings memory loaded");
        } else Log("segasonic.nv is not %d bytes: the factory's settings", (int)sizeof(s32_board.eeprom.data));
    }
}
static void SaveEeprom() {
    s32_board.eeprom.dirty = false;
    if (FILE *f = fopen(HP("/segasonic.nv"), "wb")) {
        uint8_t b[sizeof(s32_board.eeprom.data)];
        for (size_t i = 0; i < S32_EEPROM_WORDS; i++) { b[2 * i] = s32_board.eeprom.data[i] & 0xff; b[2 * i + 1] = s32_board.eeprom.data[i] >> 8; }
        fwrite(b, 1, sizeof b, f);
        fclose(f);
        Log("settings memory saved");
    }
}

// ---- the sound: the three chips' samples to 48 kHz, mixed as MAME's routes do (each YM3438 at 0.30, the RF5C68 at 0.40) ----
static const double kFmRate = S32_SOUND_CLOCK / 144.0;
static const double kPcmRate = S32_PCM_CLOCK / 384.0;
static constexpr int kOutRate = 48000;
struct Resampler { double step, position; int32_t *samples; size_t count, capacity; };
static Resampler g_chips[3];
static void Keep(Resampler *c, const int32_t *s, size_t n) {
    if (c->count + n > c->capacity) {
        c->capacity = (c->count + n) * 2;
        c->samples = static_cast<int32_t *>(realloc(c->samples, c->capacity * 2 * sizeof(int32_t)));
    }
    memcpy(c->samples + c->count * 2, s, n * 2 * sizeof(int32_t));
    c->count += n;
}
static inline void SampleAt(const Resampler *c, double pos, double out[2]) {
    const size_t i = static_cast<size_t>(pos);
    const double f = pos - static_cast<double>(i);
    for (int side = 0; side < 2; side++) {
        const double a = c->samples[i * 2 + side], b = c->samples[(i + 1) * 2 + side];
        out[side] = a + (b - a) * f;
    }
}
static void DropUsed(Resampler *c) {
    const size_t used = static_cast<size_t>(c->position);
    if (!used) return;
    memmove(c->samples, c->samples + used * 2, (c->count - used) * 2 * sizeof(int32_t));
    c->count -= used;
    c->position -= static_cast<double>(used);
}
static void PlayFrame() {
    static int16_t mix[kOutRate / 20 * 2];
    size_t made = 0;
    sound_chips_end_frame(s32_board.cycles);
    for (int chip = 0; chip < 3; chip++) {
        size_t count;
        const int32_t *s = sound_chips_frame_samples(chip, &count);
        Keep(&g_chips[chip], s, count);
    }
    while (made < static_cast<size_t>(kOutRate / 20)) {
        double fm0[2], fm1[2], pcm[2];
        if (g_chips[0].position + 1 >= static_cast<double>(g_chips[0].count) || g_chips[1].position + 1 >= static_cast<double>(g_chips[1].count)
            || g_chips[2].position + 1 >= static_cast<double>(g_chips[2].count)) break;
        SampleAt(&g_chips[0], g_chips[0].position, fm0);
        SampleAt(&g_chips[1], g_chips[1].position, fm1);
        SampleAt(&g_chips[2], g_chips[2].position, pcm);
        for (int side = 0; side < 2; side++) {
            const double v = 0.30 * (fm0[side] + fm1[side]) + 0.40 * pcm[side];
            mix[made * 2 + side] = static_cast<int16_t>(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
        }
        for (int chip = 0; chip < 3; chip++) g_chips[chip].position += g_chips[chip].step;
        made++;
    }
    for (int chip = 0; chip < 3; chip++) DropUsed(&g_chips[chip]);
    if (made) AudioPush(mix, static_cast<int>(made), kOutRate);
}

// ---- the frame: the program calls this each time its frame is done (program_frame_done) ----
static u64 g_period, g_deadline, g_lastExit, g_sumEmu, g_worstEmu;
static unsigned g_n, g_over;
static void FlushHeld() { // diagnosis: a crash loses the in-memory log, so write it out once in a while
    if (!g_heldN) return;
    if (FILE *f = fopen(HP("/segasonic.log"), "a")) { fwrite(g_held, 1, g_heldN, f); fclose(f); }
    g_heldN = 0;
}
// when VBLANK starts the board's video has drawn the frame: convert it and hand it to the GPU
static void OnFrameShown() { Present(); }
static void OnFrameDone() {
    const u64 a = gettime();
    if (g_lastExit) {
        const u64 emu = a - g_lastExit; // the game's own frame: program, video, sound mix
        g_sumEmu += emu;
        if (emu > g_worstEmu) g_worstEmu = emu;
        if (ticks_to_microsecs(emu) > 16667) g_over++;
    }
    if (g_quit) { // leave from here: the program never comes back
        g_hold = false;
        Log("stopped after %u frames", g_n);
        if (s32_board.eeprom.dirty) SaveEeprom();
        ReturnToLauncher();
        WaitHome();
    }
    if (s32_board.eeprom.dirty && program_frames() % 600 == 0) SaveEeprom(); // (as the PC port: every ten seconds, and when it leaves)
    PlayFrame();
    const u64 w0 = gettime();
    while (gettime() + microsecs_to_ticks(2000) < g_deadline) LWP_YieldThread(); // (to ~2 ms before: the refresh latches the next picture)
    Show();
    g_deadline += g_period;
    if (gettime() > g_deadline + 4 * g_period) g_deadline = gettime() + g_period; // far behind: start the pacing over, never drop a frame
    while (gettime() + microsecs_to_ticks(1000) < g_deadline) LWP_YieldThread();
    g_tWait += gettime() - w0;
    if (g_n % 1800 == 0) FlushHeld(); // (every half minute: a write to the card is a hitch of a few frames)
    if (++g_n % 300 == 0) {
        Log("frame %u: game %u us avg (worst %u, %u over 16667); rectangles %u, drawing them %u, sound %u, wait %u us; most draws %u, rectangles %u, textures made %u (thrown away %u), odd %x; audio ring %u, dry %u of %u; MEM2 %u KB",
            g_n, (unsigned)(ticks_to_microsecs(g_sumEmu) / 300), (unsigned)ticks_to_microsecs(g_worstEmu), g_over,
            (unsigned)(ticks_to_microsecs(g_tConv) / 300), (unsigned)(ticks_to_microsecs(g_tGx) / 300), (unsigned)(ticks_to_microsecs(g_tSound) / 300), (unsigned)(ticks_to_microsecs(g_tWait) / 300), g_mostDraws, g_mostQuads, (unsigned)g_scene.made, (unsigned)g_scene.flushes, (unsigned)g_scene.odd,
            AudioRing(), AudioDry(), AudioBlocks(), (unsigned)(Mem2Used() >> 10));
        g_sumEmu = g_worstEmu = 0;
        g_over = 0;
        g_tConv = g_tGx = g_tWait = g_tSound = 0;
        g_mostDraws = g_mostQuads = 0;
    }
    g_lastExit = gettime();
}

// the sound board runs up to where the board's time goes, in pieces: timed here
static void (*g_soundRuns)(uint64_t);
static void OnTime(uint64_t until) {
    const u64 a = gettime();
    g_soundRuns(until);
    g_tSound += gettime() - a;
}
static void OnIrq(bool asserted) { program_irq_line(asserted); }
static void OnLog(const char *) {}

int main() {
    fatInitDefault();
    InitHome(); // (the SD card first, else a USB stick)
    astropad::g_keepUsb = strcmp(g_dev, "usb:") == 0; // (Stop() must not drop the stick: the launcher is read from it on the way back)
    mkdir(HP(""), 0777);
    ReadCfg();
    VideoStart();
    PAD_Init();
    WPAD_Init();
    SYS_SetPowerCallback(PowerCb);
    printf("SegaSonic The Hedgehog for the Wii (step 1)\n\n");
    Log("---- build %s %s ---- MEM1 arena %u KB, MEM2 free %u KB", __DATE__, __TIME__,
        (unsigned)(((u32)SYS_GetArena1Hi() - (u32)SYS_GetArena1Lo()) >> 10), (unsigned)(((u32)SYS_GetArena2Hi() - (u32)SYS_GetArena2Lo()) >> 10));
    GxStart();
    AudioOpen();

    const u64 t0 = gettime();
    const char *path = HP("/segasonic.assets");
    const game_data_result r = game_data_load(path);
    if (r != GAME_DATA_LOADED) {
        Log("assets: %s: %s", path, r == GAME_DATA_MISSING ? "not there" : "damaged, or from another version");
        Log("Put segasonic.assets (made on a computer from your sonic.zip) at %s/segasonic.assets", g_home);
        WaitHome();
    }
    Log("assets loaded in %u ms (MEM2 used %u KB, MEM1 heap %u KB)", (unsigned)ticks_to_millisecs(gettime() - t0), (unsigned)(Mem2Used() >> 10), (unsigned)(mallinfo().uordblks >> 10));

    // the board, the video, the sound board and the game, as the PC port's main sets them up
    s32_board.irq_changed = OnIrq;
    s32_board.controls_update = OnControls;
    s32_board.log = OnLog;
    s32_board.frame_timing = true;
    s32_board.sound_rom = game_sound;
    if (!GxSonicInit(g_sharp) || !g_scene.Init(const_cast<uint8_t *>(game_tiles), GAME_TILES_SIZE, game_sprites, GAME_SPRITES_SIZE)) {
        Log("OUT OF MEMORY for the picture (MEM2 used %u KB)", (unsigned)(Mem2Used() >> 10));
        WaitHome();
    }
    DCFlushRange(const_cast<uint8_t *>(game_tiles), GAME_TILES_SIZE);
    s32_board.sprites_due = [](bool erase, bool draw) { g_scene.Sprites(erase, draw); };
    s32_board.frame_shown = OnFrameShown;
    g_chips[0].step = g_chips[1].step = kFmRate / kOutRate;
    g_chips[2].step = kPcmRate / kOutRate;
    sound_chips_attach();
    sound_cpu_attach();
    g_soundRuns = s32_board.time_passes;
    s32_board.time_passes = OnTime;
    s32_init(game_program);
    LoadEeprom();
    ReadAssign();
    program_reset();
    program_frame_done = OnFrameDone;
    if (IOS_GetVersion() == 58) astropad::Start();
    Log("astro pad: %s", astropad::g_status);
    Log("running; video %dx%d (efb %d)", g_mode->fbWidth, g_mode->xfbHeight, g_mode->efbHeight);

    g_period = microsecs_to_ticks(static_cast<u32>(1000000.0 / 60.0));
    g_deadline = gettime() + g_period;
    g_hold = true;
    program_run(); // never comes back: OnFrameDone leaves
    return 0;
}
