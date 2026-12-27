// SPDX-License-Identifier: GPL-3.0-only
// SegaSonic The Hedgehog drawn by the Wii's GX: the rectangles of s32_scene.h, back to front, at the board's own size (320 or 416 x 224), and that
// picture stretched over the screen. The picture has an alpha of its own while it is drawn: how much of what is there shows through the next
// layer that mixes. Depth settles only which sprite is in front of which.
#include "gx_sonic.h"
#include "s32_scene.h"
#include <gccore.h>
#include <malloc.h>
#include <string.h>
namespace {
enum { kSlots = Scene::kPals, kH = 224, kMaxW = 416 };
GXTlutRegion g_regions[kSlots];
GXTlutRegion *Region(u32 name) { return &g_regions[name]; }
u16 (*g_in)[16]; // what each palette place of the chip holds
u8 *g_out;
bool g_sharp;
int g_w = 320;
Mtx44 g_projDraw;

void Tev(bool texture, u8 alpha) { // the texel, or a plain color; its alpha as it is, or a part of it (alpha: GX_TEV_KASEL_..)
    GX_SetNumTevStages(1);
    GX_SetTevOrder(GX_TEVSTAGE0, GX_TEXCOORD0, GX_TEXMAP0, GX_COLORNULL);
    GX_SetTevKColorSel(GX_TEVSTAGE0, GX_TEV_KCSEL_K0);
    GX_SetTevColorIn(GX_TEVSTAGE0, GX_CC_ZERO, GX_CC_ZERO, GX_CC_ZERO, texture ? GX_CC_TEXC : GX_CC_KONST);
    GX_SetTevColorOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
    GX_SetTevKAlphaSel(GX_TEVSTAGE0, alpha);
    if (texture) GX_SetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_TEXA, GX_CA_KONST, GX_CA_ZERO);
    else GX_SetTevAlphaIn(GX_TEVSTAGE0, GX_CA_ZERO, GX_CA_ZERO, GX_CA_ZERO, GX_CA_KONST);
    GX_SetTevAlphaOp(GX_TEVSTAGE0, GX_TEV_ADD, GX_TB_ZERO, GX_CS_SCALE_1, GX_TRUE, GX_TEVPREV);
}
const u8 kEighths[9] = {GX_TEV_KASEL_1_8, GX_TEV_KASEL_1_8, GX_TEV_KASEL_1_4, GX_TEV_KASEL_3_8, GX_TEV_KASEL_1_2, GX_TEV_KASEL_5_8, GX_TEV_KASEL_3_4, GX_TEV_KASEL_7_8, GX_TEV_KASEL_1};
void Mode(int mode, bool texture, int below) {
    u8 k = GX_TEV_KASEL_1;
    bool color = true, alpha = true;
    if (mode & kNoColor) {
        color = alpha = false;
        GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
        GX_SetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE);
    } else {
        if (mode & kZEqual) GX_SetZMode(GX_TRUE, GX_EQUAL, GX_FALSE);
        else GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
        if (mode & kShade) GX_SetBlendMode(GX_BM_BLEND, GX_BL_ZERO, GX_BL_INVSRCALPHA, GX_LO_CLEAR), k = GX_TEV_KASEL_1_2, alpha = false;
        else if (mode & kBlend) GX_SetBlendMode(GX_BM_BLEND, GX_BL_SRCALPHA, GX_BL_INVSRCALPHA, GX_LO_CLEAR), k = kEighths[8 - below];
        else if (mode & kBlendUnder) GX_SetBlendMode(GX_BM_BLEND, GX_BL_INVDSTALPHA, GX_BL_DSTALPHA, GX_LO_CLEAR);
        else GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
    }
    GX_SetColorUpdate(color ? GX_TRUE : GX_FALSE);
    GX_SetAlphaUpdate(alpha ? GX_TRUE : GX_FALSE);
    GX_SetDstAlpha(alpha ? GX_TRUE : GX_FALSE, mode & kUnder ? static_cast<u8>(below * 255 / 8) : 0);
    Tev(texture, k);
}
} // namespace

void *SceneBig(size_t n) { // (from 64 KB up malloc is the big memory's, mem2_c.cpp)
    n = (n + 31) & ~size_t(31);
    return n >= 65536 ? malloc(n) : memalign(32, n);
}

bool GxSonicInit(bool sharp) {
    g_sharp = sharp;
    g_out = static_cast<u8 *>(SceneBig(kMaxW * kH * 2));
    g_in = static_cast<u16(*)[16]>(SceneBig(kSlots * 32));
    if (!g_out || !g_in) return false;
    memset(g_out, 0, kMaxW * kH * 2);
    DCFlushRange(g_out, kMaxW * kH * 2);
    memset(g_in, 0x55, kSlots * 32); // (no palette the scene makes)
    for (int i = 0; i < kSlots; i++) GX_InitTlutRegion(&g_regions[i], 0xC0000 + static_cast<u32>(i) * 512, GX_TLUT_16);
    GX_SetTlutRegionCallback(Region);
    return true;
}

void GxSonicDraw() {
    Scene &s = g_scene;
    g_w = s.width;
    for (u32 i = 0; i < s.nNew; i++) DCFlushRange(const_cast<u8 *>(s.newTex[i]), s.newBytes[i]);
    if (s.nNew) GX_InvalidateTexAll();
    // the palettes that changed
    if (s.nPals) DCFlushRange(s.pals, s.nPals * 32);
    for (u32 i = 0; i < s.nPals; i++) {
        if (!memcmp(g_in[i], s.pals[i], 32)) continue;
        memcpy(g_in[i], s.pals[i], 32);
        GXTlutObj t;
        GX_InitTlutObj(&t, s.pals[i], GX_TL_RGB5A3, 16);
        GX_LoadTlut(&t, i);
    }
    GX_SetPixelFmt(GX_PF_RGBA6_Z24, GX_ZC_LINEAR);
    GX_SetDither(GX_FALSE);
    GX_SetViewport(0, 0, static_cast<f32>(g_w), kH, 0, 1);
    GX_SetScissor(0, 0, static_cast<u32>(g_w), kH);
    guOrtho(g_projDraw, 0, kH, 0, static_cast<f32>(g_w), 0, 8192);
    GX_LoadProjectionMtx(g_projDraw, GX_ORTHOGRAPHIC);
    GX_SetZCompLoc(GX_FALSE); // (a texel that is no pixel leaves no depth)
    GX_SetAlphaCompare(GX_GREATER, 0, GX_AOP_AND, GX_ALWAYS, 0);
    GX_ClearVtxDesc();
    GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_POS, GX_POS_XYZ, GX_S16, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT1, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
    int mode = -1, texture = -1;
    u32 plain = ~0u;
    const u8 *tex = nullptr;
    int pal = -1, w = 0, h = 0, fmt = -1;
    GXTexObj o;
    f32 su = 0, sv = 0;
    for (u32 i = 0; s.on && i < s.nDraws; i++) {
        const SceneDraw &d = s.draws[i];
        const int has = d.tex != nullptr;
        if (d.mode != mode || has != texture) Mode(mode = d.mode, (texture = has) != 0, s.blend);
        if (!has) {
            if (plain != d.pal) {
                plain = d.pal;
                const auto C = [](u32 v) { v &= 31; return static_cast<u8>(v << 3 | v >> 2); };
                const GXColor c = {C(plain >> 10), C(plain >> 5), C(plain), 255};
                GX_SetTevKColor(GX_KCOLOR0, c);
            }
        } else if (d.tex != tex || d.pal != pal || d.w != w || d.h != h || d.fmt != fmt) {
            if (d.w == w && d.h == h && d.fmt == fmt) { // the same kind of texture: only where it is and its palette
                if (d.tex != tex) GX_InitTexObjData(&o, const_cast<u8 *>(d.tex));
                if (d.pal != pal) GX_InitTexObjTlut(&o, d.pal);
            } else {
                GX_InitTexObjCI(&o, const_cast<u8 *>(d.tex), d.w, d.h, d.fmt ? GX_TF_CI8 : GX_TF_CI4, GX_CLAMP, GX_CLAMP, GX_FALSE, d.pal);
                GX_InitTexObjFilterMode(&o, GX_NEAR, GX_NEAR);
                su = 1.0f / d.w, sv = 1.0f / d.h;
            }
            GX_LoadTexObj(&o, GX_TEXMAP0);
            tex = d.tex, pal = d.pal, w = d.w, h = d.h, fmt = d.fmt;
        }
        const s16 z = static_cast<s16>(-static_cast<int>(d.z) - 1);
        GX_Begin(GX_QUADS, GX_VTXFMT1, static_cast<u16>(d.count * 4));
        for (const SceneQuad *q = &s.quads[d.first], *e = q + d.count; q < e; q++) {
            const f32 u0 = q->u0 * su, u1 = q->u1 * su, v0 = q->v0 * sv, v1 = q->v1 * sv;
            GX_Position3s16(q->x0, q->y0, z), GX_TexCoord2f32(u0, v0);
            GX_Position3s16(q->x1, q->y0, z), GX_TexCoord2f32(u1, v0);
            GX_Position3s16(q->x1, q->y1, z), GX_TexCoord2f32(u1, v1);
            GX_Position3s16(q->x0, q->y1, z), GX_TexCoord2f32(u0, v1);
        }
        GX_End();
    }
    // out of the frame buffer into the picture, and everything as the screen's own drawing has it
    GX_SetColorUpdate(GX_TRUE);
    GX_SetAlphaUpdate(GX_TRUE);
    GX_SetDstAlpha(GX_FALSE, 0);
    GX_SetZMode(GX_TRUE, GX_ALWAYS, GX_TRUE); // (so that the copy clears the depth too)
    GX_SetCopyFilter(GX_FALSE, nullptr, GX_FALSE, nullptr);
    GX_SetTexCopySrc(0, 0, static_cast<u16>(g_w), kH);
    GX_SetTexCopyDst(static_cast<u16>(g_w), kH, GX_TF_RGB565, GX_FALSE);
    GX_CopyTex(g_out, GX_TRUE);
    GX_PixModeSync();
    GX_InvalidateTexAll();
    GX_SetPixelFmt(GX_PF_RGB8_Z24, GX_ZC_LINEAR);
    GX_SetZMode(GX_FALSE, GX_ALWAYS, GX_FALSE);
    GX_SetZCompLoc(GX_TRUE);
    GX_SetBlendMode(GX_BM_NONE, GX_BL_ONE, GX_BL_ZERO, GX_LO_CLEAR);
    GX_SetAlphaCompare(GX_ALWAYS, 0, GX_AOP_AND, GX_ALWAYS, 0);
}

void GxSonicShow(float width, float y, float height) {
    GXTexObj o;
    GX_InitTexObj(&o, g_out, static_cast<u16>(g_w), kH, GX_TF_RGB565, GX_CLAMP, GX_CLAMP, GX_FALSE);
    GX_InitTexObjFilterMode(&o, g_sharp ? GX_NEAR : GX_LINEAR, g_sharp ? GX_NEAR : GX_LINEAR);
    GX_LoadTexObj(&o, GX_TEXMAP0);
    Tev(true, GX_TEV_KASEL_1);
    GX_ClearVtxDesc();
    GX_SetVtxDesc(GX_VA_POS, GX_DIRECT);
    GX_SetVtxDesc(GX_VA_TEX0, GX_DIRECT);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
    GX_SetVtxAttrFmt(GX_VTXFMT0, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
    GX_Begin(GX_QUADS, GX_VTXFMT0, 4);
    GX_Position3f32(0, y, 0), GX_TexCoord2f32(0, 0);
    GX_Position3f32(width, y, 0), GX_TexCoord2f32(1, 0);
    GX_Position3f32(width, y + height, 0), GX_TexCoord2f32(1, 1);
    GX_Position3f32(0, y + height, 0), GX_TexCoord2f32(0, 1);
    GX_End();
}
