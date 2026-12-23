// Pictures the original draws with a prismatic material, made once on the
// loader thread because vita2d has no shaders of its own:
//   CARDFX_<card>   girl's card with the shiny foil where <mask> is black
//   PRISMFX_<name>  the HUD diamond, every facet with its own rainbow
// The result is a strip of `frames` looks below each other; Ui fades from one
// to the next. Only assets.cpp includes this file.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace fx {

// Mask and foil colour of the card materials ("Girl N - Prismatic E").
// No mask: the card's own is not among the exported pictures (GIRL_15_MASK
// and so on are other pictures of that name); the foil then goes where the
// card has its flat grey background.
struct Card {
    const char *card, *mask;
    float r, g, b;
};
inline const Card *card(const std::string &name) {
    static const Card kCards[] = {
        {"GIRL_1_HD", "GIRL_1_MASK", 0.867f, 0.745f, 0.247f},  {"GIRL_2_HD", "GIRL_2_MASK", 0.078f, 0.251f, 0.298f},
        {"GIRL_3_HD", "GIRL_3_MASK", 0.141f, 0.431f, 0.435f},  {"GIRL_4_HD", "GIRL_4_MASK", 0.451f, 0.149f, 0.243f},
        {"GIRL_5_HD", "GIRL_5_MASK", 0.529f, 0.098f, 0.094f},  {"GIRL_6_HD", "GIRL_6_MASK", 0.376f, 0.118f, 0.122f},
        {"GIRL_7_HD", "GIRL_7_MASK", 0.510f, 0.239f, 0.486f},  {"GIRL_8_HD", "GIRL_8_MASK", 0.035f, 0.188f, 0.255f},
        {"GIRL_9_HD", "GIRL_9_MASK", 0.078f, 0.094f, 0.118f},  {"GIRL_13_HD", "GIRL_13_MASK", 0.012f, 0.400f, 0.267f},
        {"CARD_GIRL_10", "GIRL_10_MASK", 0.322f, 0.282f, 0.145f}, {"CARD_GIRL_11", "GIRL_11_MASK", 0.294f, 0.282f, 0.157f},
        {"CARD_GIRL_12", "GIRL_12_MASK", 0.106f, 0.294f, 0.502f}, {"GIRL_15", nullptr, 0.456f, 0.232f, 0.044f},
        {"GIRL_16", nullptr, 0.0f, 0.699f, 0.670f},     {"GIRL_17", nullptr, 0.485f, 0.007f, 0.274f},
        {"GIRL_18", "GIRL_18_MASK", 0.0f, 0.683f, 0.779f},     {"GIRL_19", nullptr, 0.277f, 0.0f, 0.618f},
        {"GIRL_20", "GIRL_20_MASK", 0.559f, 0.074f, 0.074f},   {"CARD_GIRL_21", nullptr, 0.0f, 0.669f, 0.032f},
    };
    for (const Card &c : kCards)
        if (name == c.card) return &c;
    return nullptr;
}

constexpr int kCardFrames = 3, kPrismFrames = 4;

// "CARDFX_x" / "PRISMFX_x" -> 1 / 2 and x; 0 for a normal picture
inline int kind(const std::string &name, std::string *base = nullptr) {
    int k = 0;
    size_t skip = 0;
    if (name.compare(0, 7, "CARDFX_") == 0) k = 1, skip = 7;
    if (name.compare(0, 8, "PRISMFX_") == 0) k = 2, skip = 8;
    if (k && base) *base = name.substr(skip);
    return k;
}

inline int frames(int kind) { return kind == 1 ? kCardFrames : (kind == 2 ? kPrismFrames : 1); }

// Average of the source pixels below one target pixel (premultiplied), so
// that a 1024 pixel card stays smooth at 150 pixels.
inline void sample(const unsigned char *src, unsigned w, unsigned h, unsigned size, unsigned x, unsigned y, float out[4]) {
    unsigned x0 = x * w / size, x1 = std::max(x0 + 1, (x + 1) * w / size);
    unsigned y0 = y * h / size, y1 = std::max(y0 + 1, (y + 1) * h / size);
    x1 = std::min(x1, w);
    y1 = std::min(y1, h);
    unsigned long sum[4] = {0, 0, 0, 0};
    for (unsigned j = y0; j < y1; j++)
        for (unsigned i = x0; i < x1; i++) {
            const unsigned char *p = src + (static_cast<size_t>(j) * w + i) * 4;
            for (int c = 0; c < 3; c++) sum[c] += static_cast<unsigned long>(p[c]) * p[3];
            sum[3] += p[3];
        }
    float n = static_cast<float>((x1 - x0) * (y1 - y0));
    out[3] = sum[3] / n / 255.0f;
    for (int c = 0; c < 3; c++) out[c] = sum[3] ? static_cast<float>(sum[c]) / sum[3] / 255.0f : 0.0f;
}

// The same for a card without a mask: out is the average of the pixels that are
// not background, the result the share of the background (the foil).
inline float sample_key(const unsigned char *src, unsigned w, unsigned h, unsigned size, unsigned x, unsigned y, float out[4]) {
    // the frame around the picture shines through a little, as in the masks
    const unsigned in0 = size * 57 / 1000, in1 = size * 943 / 1000;
    if (x < in0 || x > in1 || y < in0 || y > in1) {
        sample(src, w, h, size, x, y, out);
        return 0.32f;
    }
    unsigned x0 = x * w / size, x1 = std::min(w, std::max(x0 + 1, (x + 1) * w / size));
    unsigned y0 = y * h / size, y1 = std::min(h, std::max(y0 + 1, (y + 1) * h / size));
    unsigned long sum[3] = {0, 0, 0}, rest = 0, all = 0;
    for (unsigned j = y0; j < y1; j++)
        for (unsigned i = x0; i < x1; i++) {
            const unsigned char *p = src + (static_cast<size_t>(j) * w + i) * 4;
            all++;
            if (std::abs(p[0] - 183) <= 4 && std::abs(p[1] - 183) <= 4 && std::abs(p[2] - 183) <= 4) continue;
            rest++;
            for (int c = 0; c < 3; c++) sum[c] += p[c];
        }
    for (int c = 0; c < 3; c++) out[c] = rest ? static_cast<float>(sum[c]) / rest / 255.0f : 0.0f;
    out[3] = 1;
    return all ? 1 - static_cast<float>(rest) / all : 0.0f;
}

inline unsigned char byte(float v) { return static_cast<unsigned char>(std::min(1.0f, std::max(0.0f, v)) * 255.0f + 0.5f); }

// Both return a malloc'ed RGBA strip (w x h) or nullptr. mask may be nullptr.
inline unsigned char *make_card(const unsigned char *src, unsigned sw, unsigned sh, const unsigned char *mask, unsigned mw,
                                unsigned mh, const float col[3], unsigned &w, unsigned &h) {
    constexpr unsigned S = 256;
    constexpr float kTiles = 19.4f;
    w = S;
    h = S * kCardFrames;
    unsigned char *out = static_cast<unsigned char *>(std::malloc(static_cast<size_t>(w) * h * 4));
    if (!out) return nullptr;
    const float top = std::max(0.01f, std::max(col[0], std::max(col[1], col[2])));
    for (unsigned y = 0; y < S; y++)
        for (unsigned x = 0; x < S; x++) {
            float c[4], m[4];
            float a;
            if (mask) {
                sample(src, sw, sh, S, x, y, c);
                sample(mask, mw, mh, S, x, y, m);
                a = 1 - (m[0] + m[1] + m[2]) / 3;  // black in the mask: all foil
            } else {
                a = sample_key(src, sw, sh, S, x, y, c);
            }
            const float fx = (x + 0.5f) / S, fy = (y + 0.5f) / S;
            const float u = fx * kTiles - std::floor(fx * kTiles) - 0.5f, v = fy * kTiles - std::floor(fy * kTiles) - 0.5f;
            const float ang = a > 0.004f ? std::atan2(v, u) : 0;
            for (int f = 0; f < kCardFrames; f++) {
                unsigned char *p = out + (static_cast<size_t>(f * S + y) * S + x) * 4;
                float k = 0;
                if (a > 0.004f) {
                    k = 0.5f + 0.5f * std::cos(2 * ang - (f * 2.0943951f + 0.9f * fx + 0.6f * fy + 1.6f));
                    k = k * k * (3 - 2 * k) * (0.775f + 0.375f * fy);
                }
                for (int i = 0; i < 3; i++) {
                    float base = i == 2 ? 0.25f : 0.20f;
                    float hi = 0.5f * (1 - fy) + (0.1f + 0.8f * col[i] / top) * fy;  // grey above, coloured below
                    p[i] = byte(c[i] * (1 - a) + (base + (hi - base) * k) * a);
                }
                p[3] = byte(c[3]);
            }
        }
    return out;
}

inline unsigned char *make_prism(const unsigned char *src, unsigned sw, unsigned sh, unsigned &w, unsigned &h) {
    constexpr unsigned S = 128;
    w = S;
    h = S * kPrismFrames;
    unsigned char *out = static_cast<unsigned char *>(std::malloc(static_cast<size_t>(w) * h * 4));
    if (!out) return nullptr;
    for (unsigned y = 0; y < S; y++)
        for (unsigned x = 0; x < S; x++) {
            float c[4];
            sample(src, sw, sh, S, x, y, c);
            const float grey = std::pow(c[0], 0.8f);
            const float tx = (x + 0.5f) * 3 / S, ty = (y + 0.5f) * 3 / S;  // 3 x 3 facets
            const float ang = std::atan2(ty - std::floor(ty) - 0.5f, tx - std::floor(tx) - 0.5f);
            for (int f = 0; f < kPrismFrames; f++) {
                float hue = ang / 6.2831853f + static_cast<float>(f) / kPrismFrames + 0.15f * std::floor(tx) + 0.1f * std::floor(ty);
                hue = (hue - std::floor(hue)) * 6;
                unsigned char *p = out + (static_cast<size_t>(f * S + y) * S + x) * 4;
                for (int i = 0; i < 3; i++) {
                    float d = std::fmod(hue - 2 * i + 12, 6.0f);
                    float k = std::min(1.0f, std::max(0.0f, std::fabs(d - 3) - 1));
                    p[i] = byte(grey * (0.5f + 0.55f * k));
                }
                p[3] = byte(c[3]);
            }
        }
    return out;
}

}  // namespace fx
