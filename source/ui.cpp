#include "ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <vita2d.h>

#include "common.hpp"
#include "draw.hpp"
#include "stage.hpp"

namespace {

constexpr float PX = 60.0f;  // screen pixels per canvas unit (16 x 9 units visible)
constexpr float DEG = 3.14159265f / 180.0f;

float f(const Json &j, float fallback = 0.0f) { return static_cast<float>(j.num(fallback)); }

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    return s;
}

unsigned mul_color(unsigned a, unsigned b) {
    unsigned out = 0;
    for (int i = 0; i < 4; i++) {
        unsigned ca = (a >> (i * 8)) & 0xFF, cb = (b >> (i * 8)) & 0xFF;
        out |= ((ca * cb + 127) / 255) << (i * 8);
    }
    return out;
}

unsigned with_alpha(unsigned c, float a) {
    a = std::min(1.0f, std::max(0.0f, a));
    unsigned base = static_cast<unsigned>(((c >> 24) & 0xFF) * a);
    return (c & 0x00FFFFFF) | (base << 24);
}

void read_node(const Json &j, UiNode &n) {
    n.name = j["n"].str();
    n.on = j["on"].integer(1) != 0;
    n.px = f(j["p"][0]);
    n.py = f(j["p"][1]);
    n.w = f(j["s"][0]);
    n.h = f(j["s"][1]);
    if (j.has("am")) {
        n.amin_x = f(j["am"][0][0], 0.5f);
        n.amin_y = f(j["am"][0][1], 0.5f);
        n.amax_x = f(j["am"][1][0], 0.5f);
        n.amax_y = f(j["am"][1][1], 0.5f);
    }
    if (j.has("pv")) {
        n.pivot_x = f(j["pv"][0], 0.5f);
        n.pivot_y = f(j["pv"][1], 0.5f);
    }
    if (j.has("k")) {
        n.kx = f(j["k"][0], 1);
        n.ky = f(j["k"][1], 1);
    }
    n.rot = f(j["r"]);
    n.alpha = f(j["a"], 1);
    if (j.has("img")) {
        n.has_image = true;
        n.sprite = j["img"].str();
    }
    if (j.has("col")) {
        n.explicit_color = true;
        n.color = json_color(j["col"]);
    }
    n.fill = f(j["fill"], -1);
    n.mask = j.has("mask");
    n.button = j.has("btn");
    if (j.has("t")) {
        const Json &t = j["t"];
        n.has_text = true;
        n.text.text = t["t"].str();
        n.text.font = t["f"].str();
        n.text.size = f(t["z"], 30);
        n.text.align = t["a"].integer(4);
        n.text.color = json_color(t["c"]);
        n.text.line_spacing = f(t["ls"], 1);
        n.text.overflow = t.has("ho");
        if (t.has("o")) {
            n.text.outline = true;
            n.text.outline_color = json_color(t["o"], 0xFF000000);
        }
    }
    for (const Json &c : j["ch"].items()) {
        n.children.emplace_back();
        read_node(c, n.children.back());
    }
}

void link(UiNode &n, UiNode *parent) {
    n.parent = parent;
    for (UiNode &c : n.children) link(c, &n);
}

// Removes rich text tags (<size=60>, <color=#fff>, <b> ...) and carriage returns.
std::string plain(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '<') {
            size_t end = s.find('>', i);
            if (end != std::string::npos && end - i < 40) {
                i = end;
                continue;
            }
        }
        if (c == '\r') continue;
        out += c;
    }
    return out;
}

}  // namespace

// ------------------------------------------------------------------ nodes

UiNode *UiNode::child(const std::string &n) {
    for (UiNode &c : children)
        if (c.name == n) return &c;
    return nullptr;
}

UiNode *UiNode::find(const std::string &path) {
    UiNode *cur = this;
    size_t start = 0;
    while (cur && start <= path.size()) {
        size_t slash = path.find('/', start);
        std::string part = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!part.empty()) cur = cur->child(part);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return cur;
}

// --------------------------------------------------------------------- ui

Ui::Ui(Assets &assets) : assets_(assets) {
    for (const auto &kv : assets_.manifest()["textures"].members()) tex_names_[lower(kv.first)] = kv.first;
}

Ui::~Ui() {
    for (auto &kv : fonts_)
        for (auto &s : kv.second.sizes) vita2d_free_font(static_cast<vita2d_font *>(s.second));
}

bool Ui::load(const std::string &path, std::string &error) {
    std::string text, perr;
    if (!read_file(path, text)) {
        error = "Missing " + path;
        return false;
    }
    Json j = Json::parse(text, &perr);
    if (!j.is_object()) {
        error = path + " is broken: " + perr;
        return false;
    }
    girls_ = j["girls"];
    roots_.clear();
    for (const auto &kv : j["nodes"].members()) {
        roots_.emplace_back();
        read_node(kv.second, roots_.back());
    }
    for (UiNode &r : roots_) link(r, nullptr);
    log_printf("menu: %u trees, %u girls", static_cast<unsigned>(roots_.size()),
               static_cast<unsigned>(girls_.size()));
    return !roots_.empty();
}

UiNode *Ui::find(const std::string &path) {
    size_t slash = path.find('/');
    std::string first = path.substr(0, slash);
    for (UiNode &r : roots_) {
        if (r.name != first) continue;
        return slash == std::string::npos ? &r : r.find(path.substr(slash + 1));
    }
    return nullptr;
}

const Texture *Ui::tex(const std::string &name) {
    if (name.empty()) return nullptr;
    auto it = tex_names_.find(lower(name));
    return assets_.texture(it == tex_names_.end() ? name : it->second);
}

Ui::Xf Ui::child_xf(const Xf &p, UiNode *pn, UiNode *n) {
    // RectTransform: the anchor point inside the parent's rect plus the
    // anchored position gives the pivot; the centre follows from the pivot.
    float lx = n->px + n->off_x, ly = n->py + n->off_y;
    if (pn) {
        float ax = n->amin_x + (n->amax_x - n->amin_x) * n->pivot_x;
        float ay = n->amin_y + (n->amax_y - n->amin_y) * n->pivot_y;
        lx += (ax - pn->pivot_x) * pn->w;
        ly += (ay - pn->pivot_y) * pn->h;
    }
    lx += (0.5f - n->pivot_x) * n->w * n->kx;
    ly += (0.5f - n->pivot_y) * n->h * n->ky;
    float c = std::cos(p.rot * DEG), s = std::sin(p.rot * DEG);
    float x = lx * p.sx, y = ly * p.sy;
    Xf o;
    o.x = p.x + x * c - y * s;
    o.y = p.y + x * s + y * c;
    o.sx = p.sx * n->kx * n->scale;
    o.sy = p.sy * n->ky * n->scale;
    o.rot = p.rot + n->rot + n->extra_rot;
    o.alpha = p.alpha * n->alpha * n->fade;
    return o;
}

Ui::Xf Ui::world(UiNode *n) {
    if (!n->parent) {
        Xf root{0, 0, 1, 1, 0, 1};
        return child_xf(root, nullptr, n);
    }
    return child_xf(world(n->parent), n->parent, n);
}

bool Ui::screen_rect(UiNode *n, float vx, float vy, float &x, float &y, float &w, float &h) {
    if (!n) return false;
    Xf xf = world(n);
    x = SCREEN_W / 2.0f + (xf.x - vx) * PX;
    y = SCREEN_H / 2.0f - (xf.y - vy) * PX;
    w = n->w * std::fabs(xf.sx) * PX;
    h = n->h * std::fabs(xf.sy) * PX;
    return true;
}

void Ui::draw(UiNode *n, float vx, float vy) {
    if (!n) return;
    for (UiNode *p = n; p; p = p->parent)
        if (!p->on) return;
    draw_rec(n, world(n), vx, vy);
}

void Ui::draw_rec(UiNode *n, const Xf &xf, float vx, float vy) {
    if (!n->on || xf.alpha <= 0.003f) return;
    float cx = SCREEN_W / 2.0f + (xf.x - vx) * PX;
    float cy = SCREEN_H / 2.0f - (xf.y - vy) * PX;
    float w = n->w * xf.sx * PX, h = n->h * xf.sy * PX;
    float aw = std::fabs(w), ah = std::fabs(h);
    float reach = std::max(aw, ah) * 0.75f + 4;
    bool visible = !(cx + reach < 0 || cx - reach > SCREEN_W || cy + reach < 0 || cy - reach > SCREEN_H);

    if (visible && n->has_image && !n->mask) {
        unsigned col = with_alpha(mul_color(n->color, n->tint), xf.alpha);
        const Texture *t = tex(n->sprite);
        if (t && t->w > 0 && t->h > 0) {
            float scx = w / t->w, scy = h / t->h;
            float amount = n->fill_x >= 0 ? n->fill_x : -1;
            if (amount >= 0) {
                amount = std::min(1.0f, amount);
                vita2d_draw_texture_tint_part_scale(t->tex, cx - aw / 2, cy - ah / 2, 0, 0, t->w * amount, t->h,
                                                    std::fabs(scx), std::fabs(scy), col);
            } else {
                vita2d_draw_texture_tint_scale_rotate(t->tex, cx, cy, scx, scy, -xf.rot * DEG, col);
            }
        } else if (n->sprite.empty() && n->explicit_color) {
            float fw = n->fill_x >= 0 ? aw * std::min(1.0f, n->fill_x) : aw;
            draw::rect(cx - aw / 2, cy - ah / 2, fw, ah, col);
        }
    }
    if (visible && n->has_text && !n->text.text.empty()) {
        const UiText &t = n->text;
        float size = t.size * std::fabs(xf.sy) * PX;
        unsigned col = with_alpha(mul_color(t.color, n->tint), xf.alpha);
        unsigned ocol = with_alpha(t.outline_color, xf.alpha * ((t.outline_color >> 24) & 0xFF) / 255.0f);
        text(t.font, size, cx - aw / 2, cy - ah / 2, aw, ah, t.align, col, t.text, t.outline, ocol, !t.overflow);
    }
    for (UiNode &c : n->children) draw_rec(&c, child_xf(xf, n, &c), vx, vy);
}

// ------------------------------------------------------------------ fonts

void *Ui::font(const std::string &name, int px) {
    static const char *kFallback = "upheavtt";
    std::string key = name;
    if (key.compare(0, 8, "builtin:") == 0 || key.empty()) key = "Blogger_Sans-Medium";
    if (key.find("Blogger_Sans") != std::string::npos) key = "Blogger_Sans-Medium";
    if (key.find("SF_Cartoonist") != std::string::npos) key = kFallback;
    FontFile &ff = fonts_[key];
    if (!ff.tried) {
        ff.tried = true;
        for (const char *ext : {".ttf", ".otf"}) {
            std::string data;
            if (read_file(data_path("fonts/" + key + ext), data)) {
                ff.data.assign(data.begin(), data.end());
                break;
            }
        }
        if (ff.data.empty()) log_printf("font %s not found in fonts/", key.c_str());
    }
    if (ff.data.empty()) return key == kFallback ? nullptr : font(kFallback, px);
    // One vita2d font per size step: its glyph cache keeps the first size.
    static const int kSteps[] = {14, 20, 28, 40, 56, 80};
    int step = kSteps[5];
    for (int s : kSteps) {
        if (px <= s * 1.2f) {
            step = s;
            break;
        }
    }
    auto it = ff.sizes.find(step);
    if (it != ff.sizes.end()) return it->second;
    vita2d_font *vf = vita2d_load_font_mem(ff.data.data(), static_cast<unsigned>(ff.data.size()));
    ff.sizes[step] = vf;
    return vf;
}

void Ui::text(const std::string &font_name, float px_size, float x, float y, float w, float h, int align,
              unsigned color, const std::string &raw, bool outline, unsigned ocol, bool wrap) {
    std::string s = plain(raw);
    int size = std::max(6, static_cast<int>(px_size + 0.5f));
    vita2d_font *vf = static_cast<vita2d_font *>(font(font_name, size));

    auto width = [&](const std::string &line) -> float {
        if (vf) return static_cast<float>(vita2d_font_text_width(vf, size, line.c_str()));
        return static_cast<float>(draw::text_width(size / 20.0f, line));
    };
    // word wrap inside the box
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= s.size()) {
        size_t nl = s.find('\n', start);
        std::string para = s.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        std::string line;
        size_t p = 0;
        while (p <= para.size()) {
            size_t sp = para.find(' ', p);
            std::string word = para.substr(p, sp == std::string::npos ? std::string::npos : sp - p);
            std::string cand = line.empty() ? word : line + " " + word;
            // a little overflow is allowed: the Vita fonts are not exactly Unity's
            if (wrap && !line.empty() && w > 0 && width(cand) > w * 1.12f + 2) {
                lines.push_back(line);
                line = word;
            } else {
                line = cand;
            }
            if (sp == std::string::npos) break;
            p = sp + 1;
        }
        lines.push_back(line);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    float lh = size * 1.0f;
    float total = lh * lines.size();
    int col = align % 3, row = align / 3;
    float top = row == 0 ? y : (row == 1 ? y + (h - total) / 2 : y + h - total);
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string &line = lines[i];
        if (line.empty()) continue;
        float lw = width(line);
        float lx = col == 0 ? x : (col == 1 ? x + (w - lw) / 2 : x + w - lw);
        float base = top + lh * i + size * 0.82f;
        if (vf) {
            if (outline) {
                int o = std::max(1, size / 22);
                vita2d_font_draw_text(vf, static_cast<int>(lx) - o, static_cast<int>(base), ocol, size, line.c_str());
                vita2d_font_draw_text(vf, static_cast<int>(lx) + o, static_cast<int>(base), ocol, size, line.c_str());
                vita2d_font_draw_text(vf, static_cast<int>(lx), static_cast<int>(base) - o, ocol, size, line.c_str());
                vita2d_font_draw_text(vf, static_cast<int>(lx), static_cast<int>(base) + o, ocol, size, line.c_str());
            }
            vita2d_font_draw_text(vf, static_cast<int>(lx), static_cast<int>(base), color, size, line.c_str());
        } else {
            draw::text(lx, base, color, size / 20.0f, line);
        }
    }
}
