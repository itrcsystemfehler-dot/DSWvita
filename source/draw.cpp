#include "draw.hpp"

#include <cmath>

#include "common.hpp"

namespace draw {
namespace {

vita2d_pgf *g_font = nullptr;

struct Star {
    float x, y, z;
};
Star g_stars[160];

float rnd(unsigned &seed) {
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f;
}

}  // namespace

void init() {
    g_font = vita2d_load_default_pgf();
    unsigned seed = 1234;
    for (Star &s : g_stars) {
        s.x = rnd(seed) * SCREEN_W;
        s.y = rnd(seed) * SCREEN_H;
        s.z = 0.2f + rnd(seed) * 0.8f;
    }
}

void shutdown() {
    if (g_font) vita2d_free_pgf(g_font);
    g_font = nullptr;
}

int text_width(float scale, const std::string &s) {
    return g_font ? vita2d_pgf_text_width(g_font, scale, s.c_str()) : 0;
}

void text(float x, float y, unsigned color, float scale, const std::string &s, int align) {
    if (!g_font) return;
    if (align == 1) x -= text_width(scale, s) / 2.0f;
    if (align == 2) x -= text_width(scale, s);
    // 1px shadow keeps text readable on top of bright artwork.
    vita2d_pgf_draw_text(g_font, static_cast<int>(x) + 2, static_cast<int>(y) + 2,
                         RGBA8(0, 0, 0, (color >> 24) * 3 / 4), scale, s.c_str());
    vita2d_pgf_draw_text(g_font, static_cast<int>(x), static_cast<int>(y), color, scale, s.c_str());
}

void rect(float x, float y, float w, float h, unsigned color) {
    vita2d_draw_rectangle(x, y, w, h, color);
}

void frame(float x, float y, float w, float h, unsigned color, float t) {
    rect(x, y, w, t, color);
    rect(x, y + h - t, w, t, color);
    rect(x, y, t, h, color);
    rect(x + w - t, y, t, h, color);
}

void cover(const Texture *t, float x, float y, float w, float h, unsigned tint) {
    if (!t) return;
    float s = std::fmax(w / t->w, h / t->h);
    // Centre-crop by drawing only the visible part of the texture.
    float vis_w = w / s, vis_h = h / s;
    float tx = (t->w - vis_w) / 2.0f, ty = (t->h - vis_h) / 2.0f;
    vita2d_draw_texture_tint_part_scale(t->tex, x, y, tx, ty, vis_w, vis_h, s, s, tint);
}

void fit(const Texture *t, float x, float y, float w, float h, unsigned tint) {
    if (!t) return;
    float s = std::fmin(w / t->w, h / t->h);
    float dw = t->w * s, dh = t->h * s;
    vita2d_draw_texture_tint_scale(t->tex, x + (w - dw) / 2.0f, y + (h - dh) / 2.0f, s, s, tint);
}

void starfield(float time, float speed) {
    rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(6, 8, 22, 255));
    for (const Star &s : g_stars) {
        float x = std::fmod(s.x - time * 60.0f * speed * s.z, static_cast<float>(SCREEN_W));
        if (x < 0) x += SCREEN_W;
        unsigned b = static_cast<unsigned>(90 + 165 * s.z);
        float size = 1.0f + 2.0f * s.z;
        rect(x, s.y, size, size, RGBA8(b, b, 255, 255));
    }
}

}  // namespace draw
