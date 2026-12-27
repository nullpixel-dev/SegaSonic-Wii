// SegaSonic's picture as rectangles for a graphics chip: what Sega's System 32 video draws for this game (cheviman's segasonic-port, runtime/src/video.c,
// BSD-3-Clause, after MAME's segas32_v.cpp by Aaron Giles, BSD-3-Clause), each tile and sprite one rectangle, back to front, instead of pixel by pixel.
// Our part: GPL-3.0-only.
#pragma once
#include <stdint.h>
struct SceneQuad { int16_t x0, y0, x1, y1; float u0, v0, u1, v1; }; // (texels)
struct SceneDraw {
    const uint8_t *tex; uint16_t w, h; // the texture (null: a plain color, `pal`)
    uint8_t fmt;                       // 0: 4 bits a pixel (blocks of 8 x 8), 1: 8 bits (8 x 4)
    uint8_t mode;                      // kBlend.. below
    uint16_t pal;                      // a palette of Scene::pals (16 colors on; for 8 bits 16 of them), or the color
    uint16_t z; uint32_t first, count;
};
// mixed with what is there; halves it; only where z is this; draws z alone; the next layer above that mixes does so with this one (kept in the picture's
// alpha, which says how much of what is there shows through); mixed only where that is so
enum { kBlend = 1, kShade = 2, kZEqual = 4, kNoColor = 16, kUnder = 32, kBlendUnder = 64 };
struct Scene {
    enum { kDraws = 16384, kQuads = 24576, kPals = 512, kSprites = 2048, kSlots = 1024, kCacheBytes = 6 << 20 };
    SceneDraw *draws; SceneQuad *quads; uint32_t nDraws = 0, nQuads = 0;
    uint16_t (*pals)[16]; uint32_t nPals = 0;    // RGB5A3 (in this machine's order)
    int width = 320, blend = 0; bool on = false; // blend: eighths of what is below
    uint32_t odd = 0, made = 0, madeBytes = 0, flushes = 0; // odd: things of the board's this does not draw (bits)
    const uint8_t *newTex[256]; uint32_t newBytes[256], nNew = 0; // textures written since the last frame (for the cache of the processor)
    bool Init(uint8_t *tiles, uint32_t tilesSize, const uint8_t *sprites, uint32_t spritesSize); // (the tiles are put into the chip's order in place, once)
    void Sprites(bool erase, bool draw); // s32_board.sprites_due
    void Build();                        // s32_board.frame_shown
};
extern Scene g_scene;
