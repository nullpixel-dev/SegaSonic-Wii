#include "s32_scene.h"
#include <stdlib.h>
#include <string.h>
extern "C" {
#include "s32/machine.h"
}
#ifdef GEKKO
void *SceneBig(size_t n);
#else
static void *SceneBig(size_t n) { return aligned_alloc(32, (n + 31) & ~31u); }
#endif
Scene g_scene;
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int32_t s32;
enum { TEXT, NBG0, NBG1, NBG2, NBG3, BITMAP, SPRITES, BACK, LAYERS };
struct Area { int l, r, t, b; }; // (r and b one past)
struct Spr { s32 x, y, w, h; Area in, out; u32 addr; u16 sw, sh, color; bool fx, fy, b8, end; };
struct SprList { Spr *s; u32 n; bool flipX, flipY; };
struct Slot { u32 key[3]; u8 *tex; u16 w, h; };
struct Mix { u8 index, prio, blend, shift, off; u16 base, sprBlend; s32 group; };
static SprList m_spr[2]; static int m_shown;
static const u8 *m_tiles, *m_rom; static u32 m_tileN, m_romWords, m_banks; static u8 *m_blank;
static Slot *m_slots; static u8 *m_cache; static u32 m_cacheAt, m_slotN;
static u8 *m_text, *m_textWas, *m_bmp, *m_bmpWas; static bool m_bmpMade, m_bmp8; static u8 m_glyphBlank[512]; static u32 m_textAt = ~0u;
static u16 m_palSlot[3][0x400]; static u32 m_palStamp[3][0x400], m_stamp; static int m_offs[3][3];
static Area m_scr; static int m_side; // (the screen)

static inline bool bit(u32 v, int n) { return v >> n & 1; }
static inline u16 L16(const u8 *p) { return p[0] | p[1] << 8; }
static inline u16 vw(u32 i) { return L16(&s32_board.video_ram[(i & 0xffff) * 2]); }
static inline u16 vreg(u32 o) { return L16(&s32_board.video_ram[0x1ff00 + o]); }
static inline u16 mreg(u32 o) { return s32_board.mixer[o >> 1 & 0x3f]; }
static inline u16 sw(u32 i) { return L16(&s32_board.sprite_ram[(i & 0xffff) * 2]); }
static inline int sx(u32 v, int bits) { return (int)(v << (32 - bits)) >> (32 - bits); }
static void Clip(Area &a, const Area &b) { if (a.l < b.l) a.l = b.l; if (a.r > b.r) a.r = b.r; if (a.t < b.t) a.t = b.t; if (a.b > b.b) a.b = b.b; }

bool Scene::Init(uint8_t *tiles, uint32_t tilesSize, const uint8_t *sprites, uint32_t spritesSize) {
    draws = (SceneDraw *)SceneBig(sizeof(SceneDraw) * kDraws); quads = (SceneQuad *)SceneBig(sizeof(SceneQuad) * kQuads); pals = (u16 (*)[16])SceneBig(32 * kPals);
    m_slots = (Slot *)SceneBig(sizeof(Slot) * kSlots); m_cache = (u8 *)SceneBig(kCacheBytes); m_text = (u8 *)SceneBig(512 * 32); m_textWas = (u8 *)SceneBig(512 * 32); m_bmp = (u8 *)SceneBig(0x20000); m_bmpWas = (u8 *)SceneBig(0x20000);
    for (auto &l : m_spr) l.s = (Spr *)SceneBig(sizeof(Spr) * kSprites), l.n = 0;
    m_tileN = tilesSize / 128; m_blank = (u8 *)SceneBig(m_tileN); if (!draws || !quads || !pals || !m_slots || !m_cache || !m_text || !m_textWas || !m_bmp || !m_bmpWas || !m_spr[0].s || !m_spr[1].s || !m_blank) return false;
    memset(m_slots, 0, sizeof(Slot) * kSlots); memset(m_textWas, 0, 512 * 32);
    // a row of a tile: 8 bytes, two pens each, the middle two of each half swapped; the chip has four blocks of 8 x 8
    for (u32 i = 0; i < m_tileN; i++) { u8 *t = tiles + i * 128, o[128]; u8 any = 0; for (int y = 0; y < 16; y++) { static const u8 from[8] = {0, 2, 1, 3, 4, 6, 5, 7}; for (int k = 0; k < 8; k++) { const u8 v = t[y * 8 + from[k]]; any |= v; o[(y >> 3) * 64 + (k >> 2) * 32 + (y & 7) * 4 + (k & 3)] = v; } } memcpy(t, o, 128); m_blank[i] = !any; }
    m_tiles = tiles; m_rom = sprites; m_romWords = spritesSize / 4; m_banks = spritesSize / 0x400000; return true;
}

// ---- the sprite list, read when the board sends it ----
static u32 ReadSprite(SprList &L, u32 e, int ox, int oy, const Area &in, const Area &out, u32 &odd) {
    const u16 f = sw(e), size = sw(e + 1), hw = sw(e + 2), ww = sw(e + 3); const u32 taken = bit(f, 13) && bit(f, 12) ? 2 : 0;
    Spr s; s.b8 = bit(f, 9); s.end = !bit(f, 8); s.sw = s.b8 ? size & 0x3f : size >> 1 & 0x3f; s.sh = size >> 8; s.w = ww & 0x3ff; s.h = hw & 0x3ff; s.fx = bit(f, 6); s.fy = bit(f, 7);
    if (!s.sw || !s.sh || !s.w || !s.h || L.n >= Scene::kSprites) return taken; if (bit(f, 13) || bit(f, 10) || (bit(f, 11) && bit(s32_board.sprite_control_latched[5], 0))) { odd |= 1; return taken; }
    const u32 bank = ((ww & 0x800) >> 11 | (ww & 0x4000) >> 13) % (m_banks ? m_banks : 1); s.addr = bank << 20 | (((u32)sw(e + 6) | (u32)(hw & 0xf000) << 4) & 0xfffff); s.color = 0x8000 | (sw(e + 7) & (s.b8 ? 0x7f00 : 0x7ff0));
    s.x = sx(sw(e + 5), 12) + (bit(f, 4) ? ox : 0); s.y = sx(sw(e + 4), 12) + (bit(f, 5) ? oy : 0);
    switch (f & 3) { case 0: case 3: s.x -= (s.w - 1) / 2; break; case 1: s.x -= s.w - 1; } switch (f >> 2 & 3) { case 0: case 3: s.y -= (s.h - 1) / 2; break; case 1: s.y -= s.h - 1; }
    s.in = in; s.out = out; if (s.x >= in.r || s.y >= in.b || s.x + s.w <= in.l || s.y + s.h <= in.t) return taken; L.s[L.n++] = s; return taken;
}
void Scene::Sprites(bool erase, bool draw) {
    if (erase) m_spr[m_shown].n = 0; if (!draw) return; m_shown ^= 1; SprList &L = m_spr[m_shown ^ 1]; const u8 *c = s32_board.sprite_control_latched; L.flipX = bit(c[2], 0); L.flipY = bit(c[2], 1);
    const Area scr = {0, bit(c[6], 0) ? 416 : 320, 0, 224}; Area in = scr, out = {0, 0, 0, 0}; int ox = 0, oy = 0; u32 n = 0;
    for (int k = 0; k < 0x2000; k++) { const u32 e = 8 * (n & 0x1fff); const u16 c0 = sw(e); switch (c0 >> 14) {
        case 0: n += 1 + ReadSprite(L, e, ox, oy, in, out, odd); break;
        case 1: if (bit(c0, 12)) { in = {sx(sw(e + 2), 12), sx(sw(e + 3), 12) + 1, sx(c0, 12), sx(sw(e + 1), 12) + 1}; Clip(in, scr); } if (bit(c0, 13)) out = {sx(sw(e + 6), 12), sx(sw(e + 7), 12) + 1, sx(sw(e + 4), 12), sx(sw(e + 5), 12) + 1}; n++; break;
        case 2: if (bit(c0, 13)) oy = sx(sw(e + 1), 12), ox = sx(sw(e + 2), 12); n = c0 & 0x1fff; break;
        default: return; } }
}

// ---- palettes, draws ----
static void Fill(u16 *p, u32 k, int off, bool first) { const int *o = m_offs[off]; for (int i = 0; i < 16; i++) { const u32 c = s32_board.palette[(k & 0x3ff) << 4 | i]; int r = (c & 31) + o[0], g = (c >> 5 & 31) + o[1], b = (c >> 10 & 31) + o[2]; r = r < 0 ? 0 : r > 31 ? 31 : r; g = g < 0 ? 0 : g > 31 ? 31 : g; b = b < 0 ? 0 : b > 31 ? 31 : b; p[i] = 0x8000 | r << 10 | g << 5 | b; } if (first) p[0] = 0; }
static int Pal(Scene &s, u32 index, int off) { // 16 colors of the board's from `index`, with color offset `off`
    const u32 k = index >> 4 & 0x3ff; if (m_palStamp[off][k] == m_stamp) return m_palSlot[off][k]; if (s.nPals >= Scene::kPals) { s.odd |= 2; return 0; }
    m_palStamp[off][k] = m_stamp; m_palSlot[off][k] = s.nPals; Fill(s.pals[s.nPals], k, off, true); return s.nPals++;
}
static int Pal256(Scene &s, const struct Look &k, u32 pixel);
static struct { u8 mode; u16 z; } m_now;
static inline void Quad(Scene &s, const u8 *tex, u32 w, u32 h, int fmt, int pal, int x0, int y0, int x1, int y1, float u0, float v0, float u1, float v1) {
    SceneDraw *d = s.nDraws ? &s.draws[s.nDraws - 1] : nullptr;
    if (!d || d->tex != tex || d->pal != pal || d->mode != m_now.mode || d->z != m_now.z || d->w != w) { if (s.nDraws >= Scene::kDraws) { s.odd |= 4; return; } d = &s.draws[s.nDraws++]; *d = {tex, (u16)w, (u16)h, (u8)fmt, m_now.mode, (u16)pal, m_now.z, s.nQuads, 0}; }
    if (s.nQuads >= Scene::kQuads) { s.odd |= 4; return; } s.quads[s.nQuads++] = {(int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, u0, v0, u1, v1}; d->count++;
}

// ---- the windows of a layer, as rectangles where it is drawn ----
enum { kRects = 900 }; static Area m_rects[kRects]; static int m_nRects;
static void Rects(bool enabled, bool outside, int selected, Scene &sc) {
    m_nRects = 0; if (!enabled) { m_rects[m_nRects++] = m_scr; return; }
    const bool flip = bit(vreg(0), 9); const u16 lc = vreg(4); const bool lineW = (bit(lc, 4) && bit(selected, 2)) || (bit(lc, 5) && bit(selected, 3)); Area w[5];
    for (int i = 0; i < 5; i++) { const u32 a = 0x60 + 8 * i; w[i] = {vreg(a) & 0x1ff, (vreg(a + 4) & 0x1ff) + 1, vreg(a + 2) & 0xff, (vreg(a + 6) & 0xff) + 1}; if (flip) w[i] = {m_scr.r - w[i].r, m_scr.r - w[i].l, 224 - w[i].b, 224 - w[i].t}; Clip(w[i], m_scr); }
    u16 was[12]; int nWas = -1, top = 0; auto Emit = [&](int y) { for (int k = 0; k + 1 < nWas; k += 2) if (was[k] < was[k + 1]) { if (m_nRects < kRects) m_rects[m_nRects++] = {was[k], was[k + 1], top, y}; else sc.odd |= 8; } };
    for (int y = 0; y < 224; y++) { Area r[5]; int n = 0; for (int i = 0; i < 5; i++) if (bit(selected, i) && y >= w[i].t && y < w[i].b) { Area a = w[i]; if ((i == 2 || i == 3) && bit(lc, i + 2)) { const u32 t = (u32)(lc >> 10) * 0x400; const int line = flip ? 223 - y : y; const u16 l = vw(t + 0x100 * (i - 2) + line), q = vw(t + 0x200 + 0x100 * (i - 2) + line); if (l == 0xffff || q == 0xffff) continue; a.l = l & 0x1ff; a.r = (q & 0x1ff) + 1; if (flip) { const int k = a.l; a.l = m_scr.r - a.r; a.r = m_scr.r - k; } Clip(a, m_scr); if (a.l >= a.r) continue; } else if (a.l >= a.r && !lineW) { /* (an empty one still splits a run; nothing to draw) */ continue; } r[n++] = a; }
        for (int i = 1; i < n; i++) for (int k = i; k && r[k - 1].l > r[k].l; k--) { const Area t = r[k]; r[k] = r[k - 1]; r[k - 1] = t; }
        u16 now[12]; int c = 0; for (int i = 0; i < n; i++) if (c && r[i].l <= now[c - 1]) { if (r[i].r > now[c - 1]) now[c - 1] = r[i].r; } else now[c++] = r[i].l, now[c++] = r[i].r;
        if (outside) { u16 o[12]; int m = 0; o[m++] = m_scr.l; for (int i = 0; i < c; i++) o[m++] = now[i]; o[m++] = m_scr.r; c = m; memcpy(now, o, m * 2); }
        if (c != nWas || memcmp(was, now, c * 2)) { if (nWas >= 0) Emit(y); nWas = c; memcpy(was, now, c * 2); top = y; } }
    Emit(224);
}

// ---- the layers ----
struct Look { u16 base; u8 shift, off; }; // which palettes
static inline int LayerPal(Scene &s, const Look &k, u32 pixel) { return Pal(s, (k.base + ((pixel >> k.shift) & 0xfff0)) & 0x3ff0, k.off); }
static int Pal256(Scene &s, const Look &k, u32 pixel) { // (one after another, from a multiple of sixteen)
    const u32 at = (s.nPals + 15) & ~15u; if (at + 16 > Scene::kPals) { s.odd |= 2; return 0; } s.nPals = at + 16; for (int i = 0; i < 16; i++) Fill(s.pals[at + i], (k.base + (((pixel + i * 16) >> k.shift) & 0xfff0)) >> 4, k.off, !i); return at;
}
static void Pages(int n, int *p, u32 &bank) { const u16 a = vreg(0x40 + 4 * n), b = vreg(0x42 + 4 * n); p[0] = a & 0x7f; p[1] = a >> 8 & 0x7f; p[2] = b & 0x7f; p[3] = b >> 8 & 0x7f; bank = ((s32_board.tilebank_external & 1) << 1 | (vreg(0) >> 10 & 1)) << 13; }
static void Cells(Scene &s, const Look &k, const Area &r, int xs, int ys, const int *pages, u32 bank) { // the map at (xs, ys) shown at (0, 0), inside r
    for (int y = r.t; y < r.b;) { const int my = (y + ys) & 0x1ff, vy = my & 15; int ye = y + 16 - vy; if (ye > r.b) ye = r.b; const u32 row = (u32)(my >> 4 & 15) << 5;
        for (int x = r.l; x < r.r;) { const int mx = (x + xs) & 0x3ff, vx = mx & 15; int xe = x + 16 - vx; if (xe > r.r) xe = r.r; const u16 c = vw((u32)pages[(my >> 7 & 2) | (mx >> 9 & 1)] << 9 | row | (mx >> 4 & 31)); const u32 t = (bank | (c & 0x1fff)) % m_tileN;
            if (!m_blank[t]) { float u0 = vx, u1 = vx + xe - x, v0 = vy, v1 = vy + ye - y; if (c & 0x4000) u0 = 16 - u0, u1 = 16 - u1; if (c & 0x8000) v0 = 16 - v0, v1 = 16 - v1; Quad(s, m_tiles + t * 128, 16, 16, 0, LayerPal(s, k, (c & 0x1ff0) & 0x1fff), x, y, xe, ye, u0, v0, u1, v1); } x = xe; }
        y = ye; }
}
static void Zoomed(Scene &s, const Look &k, const Area &r, u32 X, u32 Y, u32 dx, u32 dy, const int *pages, u32 bank) { // (a cell is as many of the screen's pixels as start in it)
    const float ux = dx / 1048576.0f, uy = dy / 1048576.0f; for (int y = r.t; y < r.b;) { const u32 py = Y + (u32)y * dy; const int my = py >> 20 & 0x1ff; int ye = y + 1; while (ye < r.b && ((Y + (u32)ye * dy) >> 24) == py >> 24) ye++; const float vy = (py & 0xffffff) / 1048576.0f - 0.5f * uy + 0.002f;
        for (int x = r.l; x < r.r;) { const u32 px = X + (u32)x * dx; const int mx = px >> 20 & 0x3ff; int xe = x + 1; while (xe < r.r && ((X + (u32)xe * dx) >> 24) == px >> 24) xe++; const u16 c = vw((u32)pages[(my >> 7 & 2) | (mx >> 9 & 1)] << 9 | (u32)(my >> 4 & 15) << 5 | (mx >> 4 & 31)); const u32 t = (bank | (c & 0x1fff)) % m_tileN;
            if (!m_blank[t]) { float u0 = (px & 0xffffff) / 1048576.0f - 0.5f * ux + 0.002f, u1 = u0 + (xe - x) * ux, v0 = vy, v1 = vy + (ye - y) * uy; if (c & 0x4000) u0 = 16 - u0, u1 = 16 - u1; if (c & 0x8000) v0 = 16 - v0, v1 = 16 - v1; Quad(s, m_tiles + t * 128, 16, 16, 0, LayerPal(s, k, (c & 0x1ff0) & 0x1fff), x, y, xe, ye, u0, v0, u1, v1); } x = xe; } y = ye; }
}
static void Tilemap(Scene &s, int n, const Look &k) {
    int pages[4]; u32 bank; Pages(n, pages, bank); const u16 ctl = vreg(0); if (bit(ctl, 9) != bit(ctl, n)) s.odd |= 16; // (flipped)
    Rects(bit(vreg(2), 11 + n), bit(vreg(2), 6 + n), vreg(6) >> (4 * n) & 15, s);
    if (n < 2) { int xz = vreg(0x50 + 4 * n) & 0xfff, yz = bit(ctl, 14) ? vreg(0x52 + 4 * n) & 0xfff : xz; const u32 sc = 0x10 + 8 * n, ce = 0x30 + 4 * n;
        if (xz == 0x200 && yz == 0x200) { const int xs = (vreg(sc + 2) & 0x3ff) - sx(vreg(ce), 9), ys = (vreg(sc + 6) & 0x1ff) - sx(vreg(ce + 2), 9); for (int i = 0; i < m_nRects; i++) Cells(s, k, m_rects[i], xs, ys, pages, bank); return; }
        if (xz < 0x80) xz = 0x80; if (yz < 0x80) yz = 0x80; const u32 dx = (0x200u << 20) / xz, dy = (0x200u << 20) / yz; // (12.20)
        const u32 X = ((u32)(vreg(sc + 2) & 0x3ff) << 20) + ((u32)(vreg(sc) & 0xff00) << 4) - (u32)sx(vreg(ce), xz != 0x200 ? 10 : 9) * dx, Y = ((u32)(vreg(sc + 6) & 0x1ff) << 20) + ((u32)(vreg(sc + 4) & 0xfe00) << 4) - (u32)sx(vreg(ce + 2), yz != 0x200 ? 10 : 9) * dy;
        for (int i = 0; i < m_nRects; i++) Zoomed(s, k, m_rects[i], X, Y, dx, dy, pages, bank); return; }
    const u16 lc = vreg(4); const bool lineW = bit(lc, n + 2), rs = bit(lc, n - 2) && !lineW, sel = bit(lc, n) && !lineW; const u32 t = (u32)(lc >> 10) * 0x400 + 0x100 * (n - 2); const int xs = (vreg(0x12 + 8 * n) & 0x3ff) - (vreg(0x30 + 4 * n) & 0x1ff), ys = vreg(0x16 + 8 * n) & 0x1ff;
    for (int i = 0; i < m_nRects; i++) { const Area &r = m_rects[i]; if (!rs && !sel) { Cells(s, k, r, xs, ys, pages, bank); continue; }
        for (int y = r.t; y < r.b;) { auto At = [&](int l, int &ax, int &ay) { ax = xs + (rs ? vw(t + l) & 0x3ff : 0); ay = sel ? ys + vw(t + 0x200 + l) - l : ys; }; int ax, ay, bx, by, e = y + 1; At(y, ax, ay); for (; e < r.b; e++) { At(e, bx, by); if (bx != ax || (by & 0x1ff) != (ay & 0x1ff)) break; } const Area a = {r.l, r.r, y, e}; Cells(s, k, a, ax, ay, pages, bank); y = e; } }
}
static void Text(Scene &s, const Look &k) {
    const u16 c = vreg(0x5c); const u32 cells = (u32)(c >> 4 & 31) << 11, bank = (u32)(c & 7) << 9; const u8 *g = &s32_board.video_ram[bank * 32]; if (m_textAt != bank || memcmp(m_textWas, g, 512 * 32)) { memcpy(m_textWas, g, 512 * 32); memcpy(m_text, g, 512 * 32); m_textAt = bank; for (int i = 0; i < 512; i++) { u8 a = 0; for (int b = 0; b < 32; b++) a |= g[i * 32 + b]; m_glyphBlank[i] = !a; } if (s.nNew < 256) s.newTex[s.nNew] = m_text, s.newBytes[s.nNew++] = 512 * 32; }
    if (bit(vreg(0), 9)) s.odd |= 16; for (int y = 0; y < 28; y++) for (int x = 0; x < m_scr.r / 8; x++) { const u16 v = vw(cells | y << 6 | x); if (!m_glyphBlank[v & 0x1ff]) Quad(s, m_text + (v & 0x1ff) * 32, 8, 8, 0, LayerPal(s, k, (u32)(v >> 9 & 0x7f) << 4), x * 8, y * 8, x * 8 + 8, y * 8 + 8, 0, 0, 8, 8); }
}
static void Bitmap(Scene &s, const Look &k) {
    const bool b8 = bit(vreg(0), 11); const int xs = vreg(0x88) & 0x1ff, ys = vreg(0x8a) & (b8 ? 0xff : 0x1ff), H = b8 ? 256 : 512; const u32 color = (vreg(0x8c) << 4) & 0x1fff0 & ~((1 << (b8 ? 8 : 4)) - 1); const u8 *v = s32_board.video_ram;
    if (!m_bmpMade || m_bmp8 != b8 || memcmp(m_bmpWas, v, 0x1f000)) { // (the maps and registers at the end are seldom of the picture: 0x1f000)
        memcpy(m_bmpWas, v, 0x20000); m_bmpMade = true; m_bmp8 = b8; if (b8) { for (int y = 0; y < 256; y++) for (int x = 0; x < 64; x++) memcpy(m_bmp + (y >> 2) * 2048 + x * 32 + (y & 3) * 8, v + y * 512 + x * 8, 8); }
        else for (int y = 0; y < 512; y++) for (int x = 0; x < 64; x++) { u8 *o = m_bmp + (y >> 3) * 2048 + x * 32 + (y & 7) * 4; const u8 *q = v + y * 256 + x * 4; for (int i = 0; i < 4; i++) o[i] = q[i] << 4 | q[i] >> 4; } if (s.nNew < 256) s.newTex[s.nNew] = m_bmp, s.newBytes[s.nNew++] = 0x20000; }
    const int pal = b8 ? Pal256(s, k, color & 0x1fff) : LayerPal(s, k, color & 0x1fff);
    Rects(bit(vreg(2), 15), bit(vreg(2), 10), 0x10, s); for (int i = 0; i < m_nRects; i++) { const Area &r = m_rects[i]; for (int y = r.t; y < r.b;) { const int my = (y + ys) & (H - 1); int ye = y + H - my; if (ye > r.b) ye = r.b; for (int x = r.l; x < r.r;) { const int mx = (x + xs) & 0x1ff; int xe = x + 512 - mx; if (xe > r.r) xe = r.r; Quad(s, m_bmp, 512, H, b8, pal, x, y, xe, ye, mx, my, mx + xe - x, my + ye - y); x = xe; } y = ye; } }
}

// ---- a sprite's graphics as a texture: pens at a word's edges that are all ones are no pixels, and a word that ends with them ends the row ----
static const Slot *Texture(Scene &s, const Spr &p) {
    const u32 k0 = p.addr | 0x80000000u, k1 = p.sw | p.sh << 8 | p.b8 << 16 | p.end << 17; u32 h = (k0 * 2654435761u ^ k1 * 40503u) >> 7 & (Scene::kSlots - 1); for (;; h = (h + 1) & (Scene::kSlots - 1)) { if (!m_slots[h].key[0]) break; if (m_slots[h].key[0] == k0 && m_slots[h].key[1] == k1) return &m_slots[h]; }
    const u32 W = p.b8 ? p.sw * 4 : p.sw * 8, tw = (W + 7) & ~7u, bh = p.b8 ? 4 : 8, th = (p.sh + bh - 1) / bh * bh, bytes = p.b8 ? tw * th : tw * th / 2;
    if (m_slotN > Scene::kSlots * 3 / 4 || m_cacheAt + bytes > Scene::kCacheBytes) { memset(m_slots, 0, sizeof(Slot) * Scene::kSlots); m_slotN = m_cacheAt = 0; s.flushes++; return nullptr; }
    u8 *t = m_cache + m_cacheAt; memset(t, 0, bytes); const u32 rowB = tw / 8 * 32;
    for (int y = 0; y < p.sh; y++) for (int w = 0; w < p.sw; w++) { const u8 *q = m_rom + (p.addr + (u32)y * p.sw + w) % m_romWords * 4; u8 o[4] = {q[0], q[1], q[2], q[3]}; bool stop = false;
        if (p.end) { if (!p.b8) { if (o[0] >> 4 == 15) o[0] &= 15; if ((o[3] & 15) == 15) o[3] &= 0xf0, stop = true; } else { if (o[0] == 255) o[0] = 0; if (o[3] == 255) o[3] = 0, stop = true; } }
        u8 *d = p.b8 ? t + (y >> 2) * rowB + (w >> 1) * 32 + (y & 3) * 8 + (w & 1) * 4 : t + (y >> 3) * rowB + w * 32 + (y & 7) * 4; d[0] = o[0]; d[1] = o[1]; d[2] = o[2]; d[3] = o[3]; if (stop) break; }
    m_cacheAt += bytes; m_slotN++; s.made++; s.madeBytes += bytes; if (s.nNew < 256) s.newTex[s.nNew] = t, s.newBytes[s.nNew++] = bytes; else s.odd |= 64; m_slots[h] = {{k0, k1, 0}, t, (u16)tw, (u16)th}; return &m_slots[h];
}
static bool DrawSprite(Scene &s, const Spr &p, const Look &k, u32 bits, u32 shadePen, int phase) { // phase 0: its colors, 1: its darkening pens; false: the textures were thrown away
    const Slot *t = Texture(s, p); if (!t) return false; const u32 px = p.color & bits; int pal;
    if (p.b8) { if (phase) return true; pal = Pal256(s, k, px & ~0xffu); }
    else { const u32 ix = (k.base + (px >> k.shift & 0xfff0)) & 0x3ff0; pal = Pal(s, ix, k.off); const bool shade = (px & 0x7ff0) == (shadePen & 0x7ff0); // pens 14 and 15 of the last colors darken (15 with every bit set: nothing)
        if (shade) { if (s.nPals >= Scene::kPals) { s.odd |= 2; return true; } u16 *q = s.pals[s.nPals]; memcpy(q, s.pals[pal], 32); pal = s.nPals++; if (phase) memset(q, 0, 32), q[14] = 0x8000, q[15] = (p.color & 0x7ff0) == 0x7ff0 ? 0 : 0x8000; else q[14] = q[15] = 0; } else if (phase) return true; }
    const int W = p.sw * (p.b8 ? 4 : 8); const float ru = (float)W / p.w, rv = (float)p.sh / p.h, eu = W == p.w ? 0.5f : ((u32)W << 16) % p.w ? -0.33f / p.w : 0.33f / p.w, ev = p.sh == p.h ? 0.5f : ((u32)p.sh << 16) % p.h ? -0.33f / p.h : 0.33f / p.h; const bool fx = p.fx, fy = p.fy; // (the board starts each step at the pixel's near edge, with a step a little short of the true one where it is no round number)
    auto Put = [&](Area r) { Clip(r, p.in); if (r.l >= r.r || r.t >= r.b) return; auto U = [&](int e) { return (fx ? p.x + p.w - 0.5f - e : e - p.x - 0.5f) * ru + eu; }; auto V = [&](int e) { return (fy ? p.y + p.h - 0.5f - e : e - p.y - 0.5f) * rv + ev; }; Quad(s, t->tex, t->w, t->h, p.b8, pal, r.l, r.t, r.r, r.b, U(r.l), V(r.t), U(r.r), V(r.b)); };
    const Area a = {p.x, p.x + p.w, p.y, p.y + p.h}, &o = p.out; if (o.l >= o.r || o.t >= o.b || o.l >= a.r || o.r <= a.l || o.t >= a.b || o.b <= a.t) { Put(a); return true; }
    const int t0 = o.t > a.t ? o.t : a.t, b0 = o.b < a.b ? o.b : a.b; Put({a.l, a.r, a.t, t0}); Put({a.l, a.r, b0, a.b}); Put({a.l, o.l, t0, b0}); Put({o.r, a.r, t0, b0}); return true;
}

// ---- the picture: every layer in its place, back to front ----
static u8 Offs(bool lb, bool lf) { switch ((bit(mreg(0x3e), 15) ? 2 : 0) | (lb ? 1 : 0)) { case 1: return 2; case 2: return lf ? 0 : 2; default: return lf ? 0 : 1; } }
static u16 SprBlend(int e) { const int v = e & 15; switch (e >> 4 & 3) { case 0: return 1 << v; case 1: return (1 << v) | ((1 << v) - 1); case 2: return ~((1 << v) - 1); default: return 0xffff; } }
void Scene::Build() {
    static const u8 G[16][3] = {{14, 0, 1}, {14, 1, 2}, {13, 3, 4}, {12, 7, 8}, {14, 1, 0}, {13, 3, 0}, {12, 7, 0}, {11, 15, 0}, {14, 1, 0}, {13, 3, 0}, {12, 7, 0}, {11, 15, 0}, {13, 1, 0}, {12, 3, 0}, {11, 7, 0}, {10, 15, 0}};
    nNew = 0; for (int attempt = 0; attempt < 2; attempt++) {
    nDraws = nQuads = nPals = 0; m_stamp++; m_now = {0, 0}; on = bit(s32_board.io_cnt, 1); if (!on) return;
    width = bit(vreg(0), 15) ? 416 : 320; m_scr = {0, width, 0, 224}; const u16 ctl = vreg(0), off = vreg(2), moff = vreg(0x8e), bc = mreg(0x4e), sc = mreg(0x4c); blend = (bc >> 8 & 7) + 1; const bool blending = bit(bc, 11);
    for (int c = 0; c < 3; c++) m_offs[0][c] = sx(mreg(0x40 + 2 * c), 6), m_offs[1][c] = sx(mreg(0x46 + 2 * c), 6), m_offs[2][c] = 0;
    int drawn = 0; if (!bit(off, 0) && !bit(moff, 1)) drawn |= 1 << NBG0; if (!bit(off, 1) && !bit(moff, 2)) drawn |= 1 << NBG1; if (!bit(off, 2) && !bit(moff, 3) && !bit(ctl, 12)) drawn |= 1 << NBG2; if (!bit(off, 3) && !bit(moff, 4) && !bit(ctl, 13)) drawn |= 1 << NBG3; if (!bit(off, 4) && !bit(moff, 0)) drawn |= 1 << TEXT; if (!bit(off, 5) && !bit(moff, 5)) drawn |= 1 << BITMAP;
    Mix m[24]; int n = 0; for (int i = TEXT; i <= BITMAP; i++) { const u16 c = mreg(0x20 + 2 * i), b = mreg(0x30 + 2 * i); if (!bit(drawn, i) || !(c & 15)) continue; m[n++] = {(u8)i, (u8)((c & 15) << 3 | (6 - i)), (u8)(blending ? b >> 6 & 0xff : 0), (u8)(c >> 8 & 3), Offs(bit(mreg(0x3e), i), bit(b, 14)), (u16)((c & 0xf0) << 6), SprBlend(b & 0x3f), 0}; }
    { const u16 c = mreg(0x2c); m[n++] = {BACK, 8, 0, (u8)(c >> 8 & 3), Offs(bit(mreg(0x3e), 8), bit(mreg(0x3e), 14)), (u16)((c & 0xf0) << 6), 0, 0}; }
    // the sprites' groups that are there, each in front of the first layer of a lower priority
    const u8 *g = G[sc & 15]; const SprList &L = m_spr[m_shown]; if (L.flipX || L.flipY) odd |= 256; const u32 bits = ((1u << g[0]) - 1) & 0x3fff, shadePen = 0x7ffe & bits, shadeMask = bit(sc, 2) ? 0x8000 : 0; (void)shadeMask; int there = 0, groups = 0; for (u32 i = 0; i < L.n; i++) there |= 1 << (L.s[i].color >> g[0] & g[1]);
    for (int k = 0; k <= g[1]; k++) if (bit(there, k)) { const u16 c = mreg(2 * (g[2] | k)); const u8 pr = (c & 15) << 3 | 7; if (pr < 8) continue; m[n++] = {SPRITES, pr, 0, (u8)(c >> 8 & 3), Offs(bit(mreg(0x3e), 6), bit(sc, 15)), (u16)((((sc & 3) != 3 ? c : sc) & 0xf0) << 6), 0, k}; groups++; }
    for (int i = 1; i < n; i++) for (int k = i; k && m[k - 1].prio > m[k].prio; k--) { const Mix t = m[k]; m[k] = m[k - 1]; m[k - 1] = t; } // (back to front)
    bool again = false, ranks = false; for (int i = 1; i < n; i++) if (m[i].blend) for (int k = 0; k < i; k++) { const bool in = bit(m[i].blend, m[k].index) && (m[k].index != SPRITES || bit(m[i].sprBlend, m[k].group)); ranks |= !in; }
    // sprites of several groups: which of them is in front is settled among themselves first (z: their place in the list)
    bool order = false; if (groups > 1) for (int i = 0; i < n && !order; i++) for (int k = i + 1; k < n; k++) if (m[i].index == SPRITES && m[k].index == SPRITES && m[i].prio != m[k].prio) order = true;
    for (u32 i = 0; i < L.n && !order; i++) order = !L.s[i].b8 && ((L.s[i].color & bits) & 0x7ff0) == (shadePen & 0x7ff0); // (and with shadows: the ground under two of them is darkened once)
    const bool zuse = order; auto Look1 = [&](const Mix &x) { return Look{x.base, x.shift, x.off}; };
    if (order) for (u32 i = 0; i < L.n && !again; i++) for (int k = 0; k < n; k++) if (m[k].index == SPRITES && m[k].group == (L.s[i].color >> g[0] & g[1])) { m_now = {kNoColor, (u16)(i + 1)}; again = !DrawSprite(*this, L.s[i], Look1(m[k]), bits, 0xffff, 0); }
    auto One = [&](const Mix &x) { const Look k = Look1(x); switch (x.index) {
        case TEXT: Text(*this, k); break; case BITMAP: Bitmap(*this, k); break; case NBG0: case NBG1: case NBG2: case NBG3: Tilemap(*this, x.index - NBG0, k); break;
        case SPRITES: for (u32 i = 0; i < L.n && !again; i++) if ((L.s[i].color >> g[0] & g[1]) == (u32)x.group) { const auto was = m_now; if (zuse) m_now.mode |= kZEqual, m_now.z = i + 1; again = !DrawSprite(*this, L.s[i], k, bits, shadePen, 0); m_now.mode |= kShade; if (!again) DrawSprite(*this, L.s[i], k, bits, shadePen, 1); m_now = was; } break;
        case BACK: { const u16 c = vreg(0x5e); const bool lines = bit(c, 15); for (int y = 0; y < 224; y = lines ? y + 1 : 224) { const u32 p = (c & 0x1e00) + (lines ? (c + y) & 0x1ff : 0); const u32 q = s32_board.palette[(x.base + ((p >> x.shift) & 0xfff0) + (p & 15)) & 0x3fff]; int v[3] = {(int)(q & 31) + m_offs[x.off][0], (int)(q >> 5 & 31) + m_offs[x.off][1], (int)(q >> 10 & 31) + m_offs[x.off][2]}; for (int &z : v) z = z < 0 ? 0 : z > 31 ? 31 : z; const int Y = bit(vreg(0), 9) ? 223 - y : y; Quad(*this, nullptr, 0, 0, 0, 0x8000 | v[0] << 10 | v[1] << 5 | v[2], 0, lines ? Y : 0, width, lines ? Y + 1 : 224, 0, 0, 0, 0); } } } };
    // what each lets show: said by the layer under, for the first that mixes above it (they agree, or it is odd)
    auto In = [&](int i, int k) { return bit(m[i].blend, m[k].index) && (m[k].index != SPRITES || bit(m[i].sprBlend, m[k].group)); };
    for (int i = 0; i < n && !again; i++) { const Mix &x = m[i]; int under = -1; for (int k = i + 1; k < n; k++) if (m[k].blend) { if (under < 0) under = In(k, i); else if (under != (int)In(k, i)) odd |= 512; } m_now = {(u8)((under > 0 ? kUnder : 0) | (x.blend && i ? ranks ? kBlendUnder : kBlend : 0)), 0}; One(x); }
    if (!again) break; } }
