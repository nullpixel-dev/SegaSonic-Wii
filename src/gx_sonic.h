// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdint>
bool GxSonicInit(bool sharp);
void GxSonicDraw();                                     // the scene (s32_scene.h) into a picture of its own, one of the board's pixels to one
void GxSonicShow(float width, float y, float height);   // that picture over the screen
