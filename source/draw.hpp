// Drawing helpers shared by menus and gameplay.
#pragma once

#include <string>

#include <vita2d.h>

#include "assets.hpp"

namespace draw {

void init();
void shutdown();

// Text with the system font; align: 0 = left, 1 = centre, 2 = right.
void text(float x, float y, unsigned color, float scale, const std::string &s, int align = 0);
int text_width(float scale, const std::string &s);

void rect(float x, float y, float w, float h, unsigned color);
void frame(float x, float y, float w, float h, unsigned color, float thickness = 2.0f);

// Scales the texture to cover (crop) or fit (letterbox) the given box.
void cover(const Texture *t, float x, float y, float w, float h, unsigned tint = 0xFFFFFFFF);
void fit(const Texture *t, float x, float y, float w, float h, unsigned tint = 0xFFFFFFFF);

// Procedural star field used for menus and as a fallback stage background.
void starfield(float time, float speed = 1.0f);

}  // namespace draw
