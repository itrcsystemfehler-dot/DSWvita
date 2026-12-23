#include "ui.hpp"

#include <algorithm>
#include <set>
#include <cmath>
#include <cstdio>
#include <functional>

#include <vita2d.h>

#include "common.hpp"
#include "draw.hpp"
#include "stage.hpp"

namespace {

constexpr float PX = 60.0f;  // screen pixels per canvas unit (16 x 9 units visible)
constexpr float DEG = 3.14159265f / 180.0f;

float f(const Json &j, float fallback = 0.0f) { return static_cast<float>(j.num(fallback)); }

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
    n.rect = j.has("s");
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
    if (j.has("so")) {
        n.sorted = true;
        n.sort_order = j["so"].integer(0);
    }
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
    n.anim = j["anim"].str();
    n.skin_trigger = j["trig"].str();
    if (j.has("frames")) {
        const Json &fr = j["frames"];
        for (const Json &sp : fr["sp"].items()) n.frames.push_back(sp.str());
        n.frame_dt = std::max(0.01f, f(fr["dt"], 0.1f));
        n.frame_loop = fr["loop"].integer(1) != 0;
        n.frame_hide = fr["hide"].integer(0) != 0;
    }
    if (j.has("lerp")) {
        const Json &l = j["lerp"];
        for (const Json &k : l["ck"].items())
            n.lerp_c.push_back({f(k[0]), f(k[1], 1), f(k[2], 1), f(k[3], 1)});
        for (const Json &k : l["ak"].items()) n.lerp_a.push_back({f(k[0]), f(k[1], 1)});
        n.lerp_d = f(l["d"], 1);
        n.lerp_loop = l["loop"].integer(1) != 0;
    }
    if (j.has("bscale")) {
        n.bscale_x = f(j["bscale"][0], 1);
        n.bscale_y = f(j["bscale"][1], 1);
        n.bscale_to = j["bscale_to"].str();
    }
    if (j.has("bsprite")) {
        n.bsprite_to = j["bsprite"]["to"].str();
        for (const Json &sp : j["bsprite"]["sp"].items()) n.bsprite.push_back(sp.str());
    }
    if (j.has("bcolor")) {
        n.bcolor_to = j["bcolor"]["to"].str();
        for (const Json &c : j["bcolor"]["c"].items()) n.bcolor.push_back(json_color(c));
    }
    if (j.has("uv")) {
        n.uv_x = f(j["uv"][0]);
        n.uv_y = f(j["uv"][1]);
    }
    for (const auto &kv : j["nav"].members())
        if (!kv.first.empty()) n.nav[kv.first[0]] = kv.second.str();
    n.base_kx = n.kx;
    n.base_ky = n.ky;
    for (const Json &c : j["ch"].items()) {
        n.children.emplace_back();
        read_node(c, n.children.back());
    }
}

void read_curve(const Json &keys, int col, UiCurve &c) {
    for (const Json &k : keys.items()) {
        const Json &v = k[static_cast<size_t>(col)];
        if (v.is_null()) continue;
        c.t.push_back(f(k[0]));
        c.v.push_back(f(v));
    }
}

void read_hermite(const Json &keys, UiCurve &c) {
    c = UiCurve();
    for (const Json &k : keys.items()) {
        if (k[1].is_null()) continue;
        c.t.push_back(f(k[0]));
        c.v.push_back(f(k[1]));
        // a missing slope is Unity's infinite slope: hold the value
        c.in.push_back(k[2].is_null() ? NAN : f(k[2]));
        c.out.push_back(k[3].is_null() ? NAN : f(k[3]));
    }
    c.hermite = true;
}

void read_track(const std::string &path, const Json &j, UiClip::Track &t) {
    t.path = path;
    const Json &pos = j.has("pos") ? j["pos"] : j["lpos"];
    read_curve(pos, 1, t.x);
    read_curve(pos, 2, t.y);
    const Json &cv = j["curves"];
    if (cv.has("x")) read_hermite(cv["x"], t.x);
    if (cv.has("y")) read_hermite(cv["y"], t.y);
    read_curve(j["rot"], 1, t.rot);
    if (cv.has("rot")) read_hermite(cv["rot"], t.rot);
    read_curve(j["scale"], 1, t.sx);
    read_curve(j["scale"], 2, t.sy);
    const Json &col = j["color"];
    read_curve(col["r"], 1, t.r);
    read_curve(col["g"], 1, t.g);
    read_curve(col["b"], 1, t.b);
    read_curve(col["a"], 1, t.a);
    read_curve(col["alpha"], 1, t.alpha);
    read_curve(col["fill"], 1, t.fill);
    read_curve(col["w"], 1, t.w);
    read_curve(col["h"], 1, t.h);
    read_curve(j["active"], 1, t.active);
    for (const Json &k : j["sprites"].items())
        if (!k[1].is_null()) t.sprites.push_back({f(k[0]), k[1].str()});
}

float ease_out(float t) {
    t = std::min(1.0f, std::max(0.0f, t));
    return 1 - (1 - t) * (1 - t);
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

// ------------------------------------------------------------------ curves

float UiCurve::eval(float time) const {
    if (t.empty()) return 0;
    if (time <= t.front()) return v.front();
    if (time >= t.back()) return v.back();
    size_t i = 1;
    while (i < t.size() && t[i] < time) i++;
    float t0 = t[i - 1], t1 = t[i], v0 = v[i - 1], v1 = v[i];
    float dt = t1 - t0;
    if (dt <= 0) return v1;
    float u = (time - t0) / dt;
    if (!hermite) return v0 + (v1 - v0) * u;
    float o0 = out[i - 1], i1 = in[i];
    if (std::isnan(o0) || std::isnan(i1)) return v0;
    float u2 = u * u, u3 = u2 * u;
    return (2 * u3 - 3 * u2 + 1) * v0 + (u3 - 2 * u2 + u) * o0 * dt + (-2 * u3 + 3 * u2) * v1 + (u3 - u2) * i1 * dt;
}

float UiCurve::step(float time) const {
    if (t.empty()) return 0;
    float out_v = v.front();
    for (size_t i = 0; i < t.size() && t[i] <= time + 1e-4f; i++) out_v = v[i];
    return out_v;
}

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
    std::function<bool(UiNode &)> mark_below = [&](UiNode &n) {
        bool any = false;
        for (UiNode &c : n.children)
            if (mark_below(c) || (c.sorted && c.sort_order < 0)) any = true;
        n.below_inside = any;
        return any;
    };
    for (UiNode &r : roots_) mark_below(r);
    clips_.clear();
    for (const auto &kv : j["clips"].members()) {
        UiClip &c = clips_[kv.first];
        c.length = f(kv.second["length"]);
        c.loop = kv.second["loop"].boolean(false) || kv.second["loop"].integer(0) != 0;
        for (const auto &tr : kv.second["tracks"].members()) {
            c.tracks.emplace_back();
            read_track(tr.first, tr.second, c.tracks.back());
        }
        for (const Json &e : kv.second["events"].items()) c.events.push_back({f(e[0]), e[1].str()});
    }
    ctrls_.clear();
    for (const auto &kv : j["animators"].members()) {
        UiController &c = ctrls_[kv.first];
        c.name = kv.first;
        c.start = kv.second["default"].str();
        auto read_trans = [](const Json &list, std::vector<UiController::Trans> &out) {
            for (const Json &t : list.items()) {
                UiController::Trans x;
                x.to = t["to"].str();
                for (const Json &o : t["on"].items()) x.on.push_back(o.str());
                if (!x.to.empty() && x.to != "<exit>") out.push_back(x);
            }
        };
        for (const auto &st : kv.second["states"].members()) {
            UiController::State &s2 = c.states[st.first];
            s2.clip = st.second["clips"][0].str();
            s2.speed = f(st.second["speed"], 1);
            read_trans(st.second["trans"], s2.trans);
        }
        read_trans(kv.second["any_state"], c.any);
    }
    std::function<void(UiNode &)> bind = [&](UiNode &n) {
        if (!n.anim.empty()) {
            auto it = ctrls_.find(n.anim);
            if (it != ctrls_.end()) n.ctrl = &it->second;
        }
        for (UiNode &c : n.children) bind(c);
    };
    for (UiNode &r : roots_) bind(r);
    set_auto(auto_);
    log_printf("menu: %u clips, %u animators", static_cast<unsigned>(clips_.size()),
               static_cast<unsigned>(ctrls_.size()));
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

int Ui::preload(UiNode *root, bool with_clips, bool keep) {
    std::set<std::string> names;
    std::function<void(UiNode &)> walk = [&](UiNode &n) {
        if (!n.sprite.empty()) names.insert(n.sprite);
        for (const std::string &f : n.frames) names.insert(f);
        for (const std::string &f : n.bsprite) names.insert(f);
        for (UiNode &c : n.children) walk(c);
    };
    if (root) walk(*root);
    if (with_clips)
        for (const auto &c : clips_)
            for (const auto &tr : c.second.tracks)
                for (const auto &k : tr.sprites) names.insert(k.second);
    int loaded = 0;
    for (const std::string &s : names) {
        if (s.empty()) continue;
        // Lens1..3: see tex()
        if (s.size() == 5 && s.compare(0, 4, "Lens") == 0 && s[4] >= '1' && s[4] <= '3')
            assets_.request(std::string("FUNDO_LENS_FLARE_") + s[4], keep);
        else
            assets_.request(s, keep);
        loaded++;
    }
    return loaded;
}

const Texture *Ui::tex(const std::string &name) {
    // Lens1..3 are the lens flare materials (Particles/Additive) of the
    // intro: their texture is FUNDO_LENS_FLARE_N
    if (name.size() == 5 && name.compare(0, 4, "Lens") == 0 && name[4] >= '1' && name[4] <= '3')
        return assets_.find_texture(std::string("FUNDO_LENS_FLARE_") + name[4]);
    if (!async_) return assets_.find_texture(name);
    const Texture *t = assets_.texture_now(name);
    if (!t && assets_.waiting_for(name)) missing_++;
    return t;
}

Ui::Xf Ui::child_xf(const Xf &p, UiNode *pn, UiNode *n) {
    // RectTransform: the anchor point inside the parent's rect plus the
    // anchored position gives the pivot; the centre follows from the pivot.
    // (p is the parent's centre, so anchors count from the middle.)
    float lx = n->px + n->off_x, ly = n->py + n->off_y;
    if (pn && !n->rect) {
        lx += (pn->pivot_x - 0.5f) * pn->w;
        ly += (pn->pivot_y - 0.5f) * pn->h;
    } else if (pn) {
        float ax = n->amin_x + (n->amax_x - n->amin_x) * n->pivot_x;
        float ay = n->amin_y + (n->amax_y - n->amin_y) * n->pivot_y;
        lx += (ax - 0.5f) * pn->w;
        ly += (ay - 0.5f) * pn->h;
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
    layers_.clear();
    layer_seq_ = 0;
    Xf xf = world(n);
    // canvases with a negative order (backgrounds) come before everything
    if (n->below_inside) {
        collect_below(n, xf);
        std::stable_sort(layers_.begin(), layers_.end(), [](const Layer &a, const Layer &b) { return a.order < b.order; });
        std::vector<Layer> below;
        below.swap(layers_);
        for (const Layer &l : below) draw_rec(l.node, l.xf, vx, vy);
    }
    draw_rec(n, xf, vx, vy);
    // the override-sorted canvases met on the way, lowest order first
    while (!layers_.empty()) {
        size_t best = 0;
        for (size_t i = 1; i < layers_.size(); i++)
            if (layers_[i].order < layers_[best].order ||
                (layers_[i].order == layers_[best].order && layers_[i].seq < layers_[best].seq))
                best = i;
        Layer l = layers_[best];
        layers_.erase(layers_.begin() + static_cast<long>(best));
        clips_stack_ = l.clips;
        apply_clip_rect();
        draw_rec(l.node, l.xf, vx, vy);
    }
    if (!clips_stack_.empty()) {
        clips_stack_.clear();
        apply_clip_rect();
    }
}

void Ui::draw_rec(UiNode *n, const Xf &xf, float vx, float vy) {
    if (!n->on || xf.alpha <= 0.003f) return;
    float cx = SCREEN_W / 2.0f + (xf.x - vx) * PX;
    float cy = SCREEN_H / 2.0f - (xf.y - vy) * PX;
    float w = n->w * xf.sx * PX, h = n->h * xf.sy * PX;
    float aw = std::fabs(w), ah = std::fabs(h);
    float reach = std::max(aw, ah) * 0.75f + 4;
    bool visible = !(cx + reach < 0 || cx - reach > SCREEN_W || cy + reach < 0 || cy - reach > SCREEN_H);

    // a Mask shows its own graphic only when menu.json kept its sprite
    if (visible && n->has_image && (!n->mask || !n->sprite.empty())) {
        // additive lens flare (tint 0.5): about half as strong with normal blending
        float lens = n->sprite.size() == 5 && n->sprite.compare(0, 4, "Lens") == 0 ? 0.5f : 1.0f;
        unsigned col = with_alpha(mul_color(n->color, n->tint), xf.alpha * lens);
        const Texture *t = tex(n->sprite);
        if (t && t->w > 0 && t->h > 0) {
            // ImageLerpColor stars of the start screen: a black picture with
            // the material Particles/Additive (tint 0.228, the shader doubles
            // it). Only its light is added, the black must not darken the sky.
            const bool add = n->sprite == "FUNDO_STARS";
            if (add) {
                // the shader doubles the alpha as well (it stops at 1)
                float a = std::min(1.0f, ((col >> 24) & 0xFF) / 255.0f * 2);
                col = with_alpha(mul_color(col | 0xFF000000u, RGBA8(116, 116, 116, 255)), a);
                vita2d_set_blend_mode_add(1);
            }
            float amount = n->fill_x >= 0 ? n->fill_x : -1;
            if (n->uv_x != 0 || n->uv_y != 0) {
                // scrolling material texture (UiMiddlePrismAnim): 3 tiles high,
                // one tile per second
                const int tiles = 3;
                float th = ah / tiles;
                float off = n->uv_t * n->uv_y / tiles;
                off -= std::floor(off);
                clip_push(cx - aw / 2, cy - ah / 2, aw, ah);
                for (int i = 0; i <= tiles; i++)
                    vita2d_draw_texture_tint_scale(t->tex, cx - aw / 2, cy - ah / 2 + (i - off) * th, aw / t->w,
                                                   th / t->h, col);
                clip_pop();
            } else if (t->frames > 1) {
                // prismatic picture (fx.hpp): fades from look to look
                float at = std::fmod(fx_time_ * 0.8f, static_cast<float>(t->frames));
                int f0 = std::min(t->frames - 1, static_cast<int>(at)), f1 = (f0 + 1) % t->frames;
                // half a pixel inside, so that the neighbours do not shine in
                auto look = [&](int f, unsigned c) {
                    vita2d_draw_texture_part_tint_scale_rotate(t->tex, cx, cy, 0.5f, f * t->h + 0.5f, t->w - 1.0f, t->h - 1.0f,
                                                               w / (t->w - 1.0f), h / (t->h - 1.0f), -xf.rot * DEG, c);
                };
                look(f0, col);
                look(f1, with_alpha(col, at - f0));
            } else if (amount >= 0) {
                amount = std::min(1.0f, amount);
                float x = cx, y = cy, pw = aw, ph = ah;
                t->place(x, y, pw, ph, 0);
                // the filled part of the whole rectangle, as far as the picture reaches
                if (t->cut) amount = std::min(1.0f, std::max(0.0f, (amount - t->cx) / t->cw));
                if (amount > 0)
                    vita2d_draw_texture_tint_part_scale(t->tex, x - pw / 2, y - ph / 2, 0, 0, t->w * amount, t->h, pw / t->w,
                                                        ph / t->h, col);
            } else {
                float x = cx, y = cy, pw = w, ph = h;
                t->place(x, y, pw, ph, -xf.rot * DEG);
                vita2d_draw_texture_tint_scale_rotate(t->tex, x, y, pw / t->w, ph / t->h, -xf.rot * DEG, col);
            }
            if (add) vita2d_set_blend_mode_add(0);
        } else if (n->sprite.empty() && n->explicit_color) {
            // plain colour rect; a quarter turn swaps its sides (the black
            // frame lines of the selected difficulty are rotated by 90 degrees)
            float q = std::fmod(std::fabs(xf.rot), 180.0f);
            float rw = aw, rh = ah;
            if (q > 45 && q < 135) std::swap(rw, rh);
            float fw = n->fill_x >= 0 ? rw * std::min(1.0f, n->fill_x) : rw;
            draw::rect(cx - rw / 2, cy - rh / 2, fw, rh, col);
        }
    }
#ifdef UI_TRACE
    if (visible && n->has_image && !n->sprite.empty())
        std::printf("IMG|%s|%s|%.1f|%.1f|%.1f|%.1f|%.1f|%.2f\n", n->name.c_str(), n->sprite.c_str(), cx, cy, w, h, xf.rot,
                    xf.alpha * ((n->color >> 24) & 0xFF) / 255.0f);
    if (visible && n->has_text && !n->text.text.empty()) {
        std::string one = plain(n->text.text);
        std::replace(one.begin(), one.end(), '\n', ' ');
        std::printf("TXT|%s|%s|%.1f|%.1f|%.1f|%.1f|%.1f|%.2f\n", n->name.c_str(), one.c_str(), cx, cy, w, h, xf.rot,
                    xf.alpha);
    }
#endif
    if (visible && n->has_text && !n->text.text.empty()) {
        const UiText &t = n->text;
        float size = t.size * std::fabs(xf.sy) * PX;
        unsigned col = with_alpha(mul_color(t.color, n->tint), xf.alpha);
        unsigned ocol = with_alpha(t.outline_color, xf.alpha * ((t.outline_color >> 24) & 0xFF) / 255.0f);
        text(t.font, size, cx - aw / 2, cy - ah / 2, aw, ah, t.align, col, t.text, t.outline, ocol, !t.overflow);
    }
    bool clip = n->mask && std::fabs(xf.rot) < 0.5f;
    if (clip) clip_push(cx - aw / 2, cy - ah / 2, aw, ah);
    for (UiNode &c : n->children) {
        if (c.sorted && c.on && c.sort_order < 0) continue;  // drawn before (collect_below)
        if (c.sorted && c.on) {
            layers_.push_back({c.sort_order, layer_seq_++, &c, child_xf(xf, n, &c), clips_stack_});
            continue;
        }
        draw_rec(&c, child_xf(xf, n, &c), vx, vy);
    }
    if (clip) clip_pop();
}

void Ui::collect_below(UiNode *n, const Xf &xf) {
    for (UiNode &c : n->children) {
        if (!c.on) continue;
        if (c.sorted && c.sort_order < 0) {
            layers_.push_back({c.sort_order, layer_seq_++, &c, child_xf(xf, n, &c), {}});
        } else if (c.below_inside) {
            collect_below(&c, child_xf(xf, n, &c));
        }
    }
}

// Nested axis aligned clip rectangles (uGUI Mask / RectMask2D).
void Ui::clip_push(float x, float y, float w, float h) {
    Clip c{x, y, x + w, y + h};
    if (!clips_stack_.empty()) {
        const Clip &p = clips_stack_.back();
        c.x0 = std::max(c.x0, p.x0);
        c.y0 = std::max(c.y0, p.y0);
        c.x1 = std::min(c.x1, p.x1);
        c.y1 = std::min(c.y1, p.y1);
    }
    clips_stack_.push_back(c);
#ifdef UI_TRACE
    std::printf("CLIP|%.1f|%.1f|%.1f|%.1f\n", c.x0, c.y0, c.x1, c.y1);
#endif
    apply_clip_rect();
}

void Ui::clip_pop() {
    if (!clips_stack_.empty()) clips_stack_.pop_back();
    apply_clip_rect();
}

void Ui::apply_clip_rect() {
    if (clips_stack_.empty()) {
        vita2d_disable_clipping();
        return;
    }
    const Clip &c = clips_stack_.back();
    int x0 = std::max(0, static_cast<int>(c.x0)), y0 = std::max(0, static_cast<int>(c.y0));
    int x1 = std::min(SCREEN_W, static_cast<int>(c.x1 + 0.999f)), y1 = std::min(SCREEN_H, static_cast<int>(c.y1 + 0.999f));
    if (x1 <= x0 || y1 <= y0) x1 = x0 + 1, y1 = y0 + 1;  // nothing visible
    vita2d_enable_clipping();
    vita2d_set_clip_rectangle(x0, y0, x1, y1);
}

// ---------------------------------------------------------------- effects

UiNode *Ui::resolve(const std::string &path) {
    if (path.empty()) return nullptr;
    auto it = cache_.find(path);
    if (it != cache_.end()) return it->second;
    UiNode *x = find(path);
    cache_[path] = x;
    return x;
}

void Ui::set_auto(const std::vector<std::string> &controllers) {
    auto_ = controllers;
    std::function<void(UiNode &)> mark = [&](UiNode &n) {
        n.anim_auto = n.ctrl && std::find(auto_.begin(), auto_.end(), n.ctrl->name) != auto_.end();
        for (UiNode &c : n.children) mark(c);
    };
    for (UiNode &r : roots_) mark(r);
}

void Ui::set_state(UiNode *n, const std::string &state) {
    n->state = state;
    n->anim_t = 0;
    if (!n->ctrl) return;
    auto st = n->ctrl->states.find(state);
    if (st == n->ctrl->states.end()) return;
    auto c = clips_.find(st->second.clip);
    if (c != clips_.end() && st->second.speed < 0) n->anim_t = c->second.length;
}

bool Ui::trigger(UiNode *n, const std::string &name) {
    if (!n || !n->ctrl) return false;
    auto match = [&](const std::vector<UiController::Trans> &list) -> bool {
        for (const UiController::Trans &t : list)
            if (std::find(t.on.begin(), t.on.end(), name) != t.on.end()) {
                set_state(n, t.to);
                if (n->on && n->seen != frame_) n->keep_state = true;  // fresh at its next update
                return true;
            }
        return false;
    };
    if (match(n->ctrl->any)) return true;
    auto st = n->ctrl->states.find(n->state);
    return st != n->ctrl->states.end() && match(st->second.trans);
}

void Ui::select(UiNode *n, bool on) {
    if (n) n->selected = on;
}

void Ui::world_pos(UiNode *n, float &x, float &y) {
    Xf w = world(n);
    x = w.x;
    y = w.y;
}

void Ui::to_local(UiNode *parent, float wx, float wy, float &lx, float &ly) {
    Xf p = world(parent);
    lx = p.sx != 0 ? (wx - p.x) / p.sx : 0;
    ly = p.sy != 0 ? (wy - p.y) / p.sy : 0;
}

namespace {

void set_channel(unsigned &c, int i, float v) {
    unsigned b = static_cast<unsigned>(std::min(1.0f, std::max(0.0f, v)) * 255.0f + 0.5f);
    c = (c & ~(0xFFu << (i * 8))) | (b << (i * 8));
}

}  // namespace

void Ui::apply_clip(UiNode *n, const UiClip &c, float t) {
    for (const UiClip::Track &tr : c.tracks) {
        UiNode *x = tr.path.empty() ? n : n->find(tr.path);
        if (!x) continue;
        if (!tr.x.empty()) x->px = tr.x.eval(t);
        if (!tr.y.empty()) x->py = tr.y.eval(t);
        if (!tr.sx.empty()) x->kx = tr.sx.eval(t);
        if (!tr.sy.empty()) x->ky = tr.sy.eval(t);
        if (!tr.rot.empty()) x->rot = tr.rot.eval(t);
        if (!tr.w.empty()) x->w = tr.w.eval(t);
        if (!tr.h.empty()) x->h = tr.h.eval(t);
        if (!tr.alpha.empty()) x->alpha = tr.alpha.eval(t);
        if (!tr.fill.empty()) x->fill_x = tr.fill.eval(t);
        const UiCurve *ch[4] = {&tr.r, &tr.g, &tr.b, &tr.a};
        for (int i = 0; i < 4; i++) {
            if (ch[i]->empty()) continue;
            float v = ch[i]->eval(t);
            set_channel(x->color, i, v);
            if (x->has_text) set_channel(x->text.color, i, v);
            x->explicit_color = true;
        }
        if (!tr.active.empty()) x->on = tr.active.step(t) > 0.5f;
        if (!tr.sprites.empty()) {
            const std::string *sp = &tr.sprites.front().second;
            for (const auto &k : tr.sprites)
                if (k.first <= t + 1e-4f) sp = &k.second;
            if (!sp->empty()) {
                x->sprite = *sp;
                x->has_image = true;
            }
        }
    }
}

bool Ui::take_event(const std::string &name) {
    auto it = std::find(events_.begin(), events_.end(), name);
    if (it == events_.end()) return false;
    events_.erase(it);
    return true;
}

void Ui::update(UiNode *root, float dt, bool new_frame) {
    if (new_frame || frame_ == 0) {
        frame_++;
        fx_time_ = std::fmod(fx_time_ + dt, 60.0f);  // 48 looks: a multiple of 3 and 4
    }
    if (!root) return;
    for (UiNode *p = root->parent; p; p = p->parent)
        if (!p->on) return;
    update_rec(root, dt);
}

void Ui::update_rec(UiNode *n, float dt) {
    if (!n->on) return;
    bool fresh = n->seen + 1 != frame_;  // (re)enabled: effects start again
    n->seen = frame_;
    bool keep = n->keep_state;
    n->keep_state = false;

    if (n->ctrl) {
        if (fresh) {
            if (!keep) set_state(n, n->anim_auto ? n->ctrl->start : std::string());
            n->sel_anim = -1;
            if (!n->skin_trigger.empty()) trigger(n, n->skin_trigger);
        }
        int want = n->selected ? 1 : 0;
        if (n->sel_anim != want && (n->anim_auto || n->selected)) {
            n->sel_anim = want;
            trigger(n, want ? "Highlighted" : "Normal");
        }
        auto st = n->ctrl->states.find(n->state);
        auto cl = st == n->ctrl->states.end() ? clips_.end() : clips_.find(st->second.clip);
        if (cl != clips_.end()) {
            const UiClip &c = cl->second;
            float speed = st->second.speed;
            float prev = n->anim_t;
            n->anim_t += dt * speed;
            bool ended = false;
            if (c.loop && c.length > 0) {
                n->anim_t = std::fmod(n->anim_t, c.length);
                if (n->anim_t < 0) n->anim_t += c.length;
            } else if (n->anim_t >= c.length || n->anim_t <= 0) {
                n->anim_t = std::min(c.length, std::max(0.0f, n->anim_t));
                ended = speed > 0 ? n->anim_t >= c.length : n->anim_t <= 0;
            }
            bool hide = false;
            if (speed > 0)
                for (const auto &e : c.events) {
                    if (!(e.first > prev && e.first <= n->anim_t + 1e-4f)) continue;
                    if (e.second == "DisableThis") {
                        hide = true;
                    } else {
                        // nobody takes most events: keep the newest ones
                        if (events_.size() >= 64) events_.erase(events_.begin());
                        events_.push_back(e.second);
                    }
                }
            apply_clip(n, c, n->anim_t);
            if (hide) n->on = false;
            if (ended)
                for (const UiController::Trans &t : st->second.trans)
                    if (t.on.empty()) {
                        set_state(n, t.to);
                        break;
                    }
        }
    }
    if (!n->frames.empty()) {
        if (fresh) n->frame_t = 0;
        n->frame_t += dt;
        size_t i = static_cast<size_t>(n->frame_t / n->frame_dt);
        if (i >= n->frames.size()) {
            if (n->frame_loop) {
                i %= n->frames.size();
            } else {
                i = n->frames.size() - 1;
                if (n->frame_hide) n->on = false;
            }
        }
        if (!n->frames[i].empty()) {
            n->sprite = n->frames[i];
            n->has_image = true;
        }
    }
    if (!n->lerp_c.empty() && n->lerp_d > 0 && n->has_image) {
        if (fresh) n->lerp_t = 0;
        n->lerp_t += dt;
        float u = n->lerp_t / n->lerp_d;
        u = n->lerp_loop ? u - std::floor(u) : std::min(1.0f, u);
        // Unity Gradient (blend mode): colour and alpha keys separately
        const auto &ck = n->lerp_c;
        UiNode::ColorKey c = ck.back();
        if (u <= ck.front().t) c = ck.front();
        for (size_t i = 1; i < ck.size(); i++)
            if (u >= ck[i - 1].t && u <= ck[i].t) {
                float d = ck[i].t - ck[i - 1].t, k = d > 0 ? (u - ck[i - 1].t) / d : 1;
                c = {u, ck[i - 1].r + (ck[i].r - ck[i - 1].r) * k, ck[i - 1].g + (ck[i].g - ck[i - 1].g) * k,
                     ck[i - 1].b + (ck[i].b - ck[i - 1].b) * k};
                break;
            }
        float a = 1;
        const auto &ak = n->lerp_a;
        if (!ak.empty()) {
            a = u <= ak.front().first ? ak.front().second : ak.back().second;
            for (size_t i = 1; i < ak.size(); i++)
                if (u >= ak[i - 1].first && u <= ak[i].first) {
                    float d = ak[i].first - ak[i - 1].first, k = d > 0 ? (u - ak[i - 1].first) / d : 1;
                    a = ak[i - 1].second + (ak[i].second - ak[i - 1].second) * k;
                    break;
                }
        }
        set_channel(n->color, 0, c.r);
        set_channel(n->color, 1, c.g);
        set_channel(n->color, 2, c.b);
        set_channel(n->color, 3, a);
        n->explicit_color = true;
    }
    if (n->bscale_x > 0 || !n->bsprite.empty() || !n->bcolor.empty()) {
        // BtnAnimations_*: grows in 0.17 s (ease out) when selected, back at once
        n->sel_t = n->selected ? std::min(1.0f, n->sel_t + dt / 0.17f) : 0.0f;
        if (n->bscale_x > 0) {
            UiNode *t = n->bscale_to.empty() ? n : resolve(n->bscale_to);
            if (t) {
                float e = ease_out(n->sel_t);
                t->kx = t->base_kx + (n->bscale_x - t->base_kx) * e;
                t->ky = t->base_ky + (n->bscale_y - t->base_ky) * e;
            }
        }
        size_t idx = n->selected ? 1 : 0;
        if (idx < n->bsprite.size() && !n->bsprite[idx].empty()) {
            UiNode *t = n->bsprite_to.empty() ? n : resolve(n->bsprite_to);
            if (t) {
                t->sprite = n->bsprite[idx];
                t->has_image = true;
            }
        }
        if (idx < n->bcolor.size()) {
            UiNode *t = n->bcolor_to.empty() ? n : resolve(n->bcolor_to);
            if (t) {
                t->color = n->bcolor[idx];
                t->explicit_color = true;
            }
        }
    }
    if (n->uv_x != 0 || n->uv_y != 0) n->uv_t += dt;
    for (UiNode &c : n->children) update_rec(&c, dt);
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

namespace {

// Word wrap inside a box of width w (pixels); "\n" starts a new line.
template <class Width>
std::vector<std::string> wrap_lines(const std::string &s, float w, bool wrap, Width width) {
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
    return lines;
}

}  // namespace

void Ui::text(const std::string &font_name, float px_size, float x, float y, float w, float h, int align,
              unsigned color, const std::string &raw, bool outline, unsigned ocol, bool wrap) {
    int size = std::max(6, static_cast<int>(px_size + 0.5f));
    // A box made for one line (names on the cards): like Unity's Best Fit the
    // text gets smaller until it fits on one line, instead of wrapping out of
    // the box.
    if (wrap && h < px_size * 1.6f && w > 0) {
        char fk[40];
        std::snprintf(fk, sizeof fk, "\x1f%d|%d", size, static_cast<int>(w));
        std::string fit_key = font_name + "\x1f" + raw + fk;
        auto hit = fit_.find(fit_key);
        if (hit != fit_.end()) {
            size = hit->second;
        } else {
        vita2d_font *probe = static_cast<vita2d_font *>(font(font_name, size));
        std::string flat = plain(raw);
        if (flat.find('\n') == std::string::npos) {
            for (int i = 0; i < 10 && size > 8; i++) {
                float tw = probe ? static_cast<float>(vita2d_font_text_width(probe, size, flat.c_str()))
                                 : static_cast<float>(draw::text_width(size / 20.0f, flat));
                if (tw <= w * 1.02f) break;
                size = std::max(8, static_cast<int>(size * 0.9f));
                probe = static_cast<vita2d_font *>(font(font_name, size));
            }
        }
        if (fit_.size() > 600) fit_.clear();
        fit_[fit_key] = size;
        }
    }
    vita2d_font *vf = static_cast<vita2d_font *>(font(font_name, size));

    auto width = [&](const std::string &line) -> float {
        if (vf) return static_cast<float>(vita2d_font_text_width(vf, size, line.c_str()));
        return static_cast<float>(draw::text_width(size / 20.0f, line));
    };
    // Measuring text is slow on the Vita, so the wrapped lines are kept.
    char tail[48];
    std::snprintf(tail, sizeof tail, "\x1f%d|%d|%d|%p", size, static_cast<int>(w), wrap ? 1 : 0, static_cast<void *>(vf));
    std::string key = raw + tail;
    auto cached = layouts_.find(key);
    if (cached == layouts_.end()) {
        if (layouts_.size() > 600) layouts_.clear();
        TextLayout &l = layouts_[key];
        l.lines = wrap_lines(plain(raw), w, wrap, width);
        for (const std::string &line : l.lines) l.widths.push_back(line.empty() ? 0 : width(line));
        cached = layouts_.find(key);
    }
    const std::vector<std::string> &lines = cached->second.lines;
    const std::vector<float> &widths = cached->second.widths;
    float lh = size * 1.0f;
    float total = lh * lines.size();
    int col = align % 3, row = align / 3;
    float top = row == 0 ? y : (row == 1 ? y + (h - total) / 2 : y + h - total);
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string &line = lines[i];
        if (line.empty()) continue;
        float lw = widths[i];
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
