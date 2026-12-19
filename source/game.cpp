#include "game.hpp"

#include <algorithm>
#include <cmath>

#include "audio.hpp"
#include "common.hpp"
#include "draw.hpp"

namespace {

constexpr float AIM_SPEED = 720.0f;  // crosshair pixels per second at full stick
constexpr float FIRE_DELAY = 0.11f;
constexpr float SHOT_LIFE = 2.4f;    // seconds an enemy shot needs to reach the player
constexpr unsigned C_WHITE = RGBA8(255, 255, 255, 255);
constexpr unsigned C_ACCENT = RGBA8(120, 200, 255, 255);
constexpr unsigned C_DANGER = RGBA8(255, 90, 90, 255);

}  // namespace

Game::Game(Assets &assets, const GameConfig &cfg, const Sfx &sfx)
    : assets_(assets), cfg_(cfg), sfx_(sfx) {}

float Game::rnd() {
    rng_ = rng_ * 1664525u + 1013904223u;
    return static_cast<float>((rng_ >> 8) & 0xFFFF) / 65535.0f;
}

void Game::start(int level) {
    level_ = level;
    def_ = &cfg_.levels[level];
    layers_.clear();
    for (const LayerDef &l : def_->layers) layers_.push_back({&l, l.hp, 0.0f, true});
    enemies_.clear();
    shots_.clear();
    sparks_.clear();
    aim_x_ = SCREEN_W / 2.0f;
    aim_y_ = SCREEN_H / 2.0f;
    fire_cooldown_ = 0;
    muzzle_ = 0;
    spawn_timer_ = 1.5f;
    time_ = 0;
    hurt_flash_ = 0;
    shake_ = 0;
    end_timer_ = 0;
    hp_ = cfg_.player_hp;
    kills_ = 0;
    score_ = 0;
    paused_ = false;
    ending_ = Running;
    rng_ = 0x9E3779B9u ^ static_cast<unsigned>(level * 7919);
    layout_waifu();
    audio::play_music(assets_.music_path(def_->music));
    log_printf("start level %d '%s'", level, def_->name.c_str());
}

void Game::layout_waifu() {
    const Texture *base = assets_.texture(def_->waifu);
    if (base) {
        // wscale_ = screen pixels per ORIGINAL game pixel, so that layer
        // offsets in levels.json stay valid however much the extractor shrank
        // each image.
        float orig_w = base->w / base->scale, orig_h = base->h / base->scale;
        wscale_ = SCREEN_H * def_->waifu_scale / orig_h;
        wx_ = SCREEN_W * def_->waifu_x - orig_w * wscale_ / 2.0f;
        wy_ = SCREEN_H - orig_h * wscale_;
    } else {
        wscale_ = 1.0f;
        wx_ = SCREEN_W * def_->waifu_x - 256.0f;
        wy_ = 0.0f;
    }
}

bool Game::layers_done() const {
    for (const Layer &l : layers_) {
        if (l.alive) return false;
    }
    return true;
}

bool Game::goal_reached() const {
    return layers_done() && kills_ >= def_->kill_goal;
}

void Game::burst(float x, float y, unsigned color, int count) {
    for (int i = 0; i < count; i++) {
        float a = rnd() * 6.2831853f;
        float v = 80.0f + rnd() * 260.0f;
        sparks_.push_back({x, y, std::cos(a) * v, std::sin(a) * v, 0.35f + rnd() * 0.4f, color});
    }
}

void Game::spawn_enemy() {
    const std::vector<int> &pool = def_->enemies;
    int type = pool.empty() ? static_cast<int>(rnd() * cfg_.enemies.size())
                            : pool[static_cast<int>(rnd() * pool.size()) % pool.size()];
    type = std::min(type, static_cast<int>(cfg_.enemies.size()) - 1);
    const EnemyDef &d = cfg_.enemies[type];
    Enemy e;
    e.def = &d;
    bool left = rnd() < 0.5f;
    e.x = left ? -d.size : SCREEN_W + d.size;
    e.y = 60.0f + rnd() * (SCREEN_H - 220.0f);
    e.tx = 80.0f + rnd() * (SCREEN_W - 160.0f);
    e.ty = 60.0f + rnd() * (SCREEN_H - 220.0f);
    e.hp = d.hp;
    e.fire_timer = d.fire_every * (0.6f + rnd() * 0.8f);
    e.flash = 0;
    enemies_.push_back(e);
}

void Game::fire() {
    fire_cooldown_ = FIRE_DELAY;
    muzzle_ = 0.06f;
    audio::play_sound(sfx_.shot, 0.6f);

    // 1. incoming shots are the most urgent target
    for (size_t i = shots_.size(); i-- > 0;) {
        Shot &s = shots_[i];
        float t = s.age / s.life;
        float r = 14.0f + 46.0f * t;
        if (std::hypot(aim_x_ - s.x, aim_y_ - s.y) < r) {
            burst(s.x, s.y, RGBA8(255, 200, 80, 255), 10);
            score_ += 10;
            shots_.erase(shots_.begin() + static_cast<long>(i));
            return;
        }
    }

    // 2. enemies
    for (size_t i = enemies_.size(); i-- > 0;) {
        Enemy &e = enemies_[i];
        bool hit;
        const Texture *t = assets_.texture(e.def->sprite);
        if (t) {
            float s = e.def->size / std::max(t->w, t->h);
            int px = static_cast<int>((aim_x_ - (e.x - t->w * s / 2)) / s);
            int py = static_cast<int>((aim_y_ - (e.y - t->h * s / 2)) / s);
            hit = t->alpha_at(px, py) > 40 || std::hypot(aim_x_ - e.x, aim_y_ - e.y) < e.def->size * 0.25f;
        } else {
            hit = std::hypot(aim_x_ - e.x, aim_y_ - e.y) < e.def->size * 0.45f;
        }
        if (!hit) continue;
        e.flash = 0.08f;
        audio::play_sound(sfx_.hit, 0.7f);
        if (--e.hp <= 0) {
            burst(e.x, e.y, RGBA8(255, 150, 60, 255), 24);
            audio::play_sound(sfx_.explode);
            score_ += e.def->score;
            kills_++;
            enemies_.erase(enemies_.begin() + static_cast<long>(i));
        } else {
            burst(aim_x_, aim_y_, C_WHITE, 4);
        }
        return;
    }

    // 3. armour layers, topmost first
    for (size_t i = layers_.size(); i-- > 0;) {
        Layer &l = layers_[i];
        if (!l.alive) continue;
        const Texture *t = assets_.texture(l.def->sprite);
        if (!t) continue;
        float lx = wx_ + l.def->x * wscale_;
        float ly = wy_ + l.def->y * wscale_;
        float ts = wscale_ / t->scale;  // texture pixel -> screen pixel
        int px = static_cast<int>((aim_x_ - lx) / ts);
        int py = static_cast<int>((aim_y_ - ly) / ts);
        if (t->alpha_at(px, py) <= 40) continue;
        l.flash = 0.06f;
        score_ += 5;
        burst(aim_x_, aim_y_, C_ACCENT, 3);
        if (--l.hp <= 0) {
            l.alive = false;
            score_ += 250;
            burst(lx + t->w * ts / 2, ly + t->h * ts / 2, C_ACCENT, 40);
            audio::play_sound(sfx_.brk);
        } else {
            audio::play_sound(sfx_.hit, 0.5f);
        }
        return;
    }
}

Game::Result Game::update(float dt, const Input &in) {
    if (paused_) {
        if (in.hit(SCE_CTRL_UP) || in.hit(SCE_CTRL_DOWN)) pause_choice_ ^= 1;
        if (in.hit(SCE_CTRL_START) || in.cancel()) paused_ = false;
        if (in.confirm()) {
            if (pause_choice_ == 1) return Quit;
            paused_ = false;
        }
        return Running;
    }
    if (in.hit(SCE_CTRL_START) && ending_ == Running) {
        paused_ = true;
        pause_choice_ = 0;
        return Running;
    }

    time_ += dt;
    hurt_flash_ = std::max(0.0f, hurt_flash_ - dt);
    shake_ = std::max(0.0f, shake_ - dt);
    muzzle_ = std::max(0.0f, muzzle_ - dt);

    for (Spark &s : sparks_) {
        s.x += s.vx * dt;
        s.y += s.vy * dt;
        s.vy += 300.0f * dt;
        s.life -= dt;
    }
    sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(),
                                 [](const Spark &s) { return s.life <= 0; }),
                  sparks_.end());

    if (ending_ != Running) {
        end_timer_ -= dt;
        if (end_timer_ <= 0 && (in.confirm() || in.touch_started || end_timer_ < -6.0f)) return ending_;
        return Running;
    }

    // Aim: stick or d-pad, touch overrides.
    float ax = in.lx + in.rx * 0.5f, ay = in.ly + in.ry * 0.5f;
    if (in.down(SCE_CTRL_LEFT)) ax = -1;
    if (in.down(SCE_CTRL_RIGHT)) ax = 1;
    if (in.down(SCE_CTRL_UP)) ay = -1;
    if (in.down(SCE_CTRL_DOWN)) ay = 1;
    float speed = in.down(SCE_CTRL_LTRIGGER) ? AIM_SPEED * 0.4f : AIM_SPEED;  // L = precise aim
    aim_x_ += ax * speed * dt;
    aim_y_ += ay * speed * dt;
    if (in.touching) {
        aim_x_ = in.touch_x;
        aim_y_ = in.touch_y;
    }
    aim_x_ = std::min(std::max(aim_x_, 0.0f), static_cast<float>(SCREEN_W - 1));
    aim_y_ = std::min(std::max(aim_y_, 0.0f), static_cast<float>(SCREEN_H - 1));

    fire_cooldown_ -= dt;
    bool trigger = in.down(SCE_CTRL_CROSS) || in.down(SCE_CTRL_RTRIGGER) ||
                   in.down(SCE_CTRL_SQUARE) || in.touching;
    if (trigger && fire_cooldown_ <= 0) fire();

    for (Layer &l : layers_) l.flash = std::max(0.0f, l.flash - dt);

    // Enemies
    spawn_timer_ -= dt;
    if (spawn_timer_ <= 0 && static_cast<int>(enemies_.size()) < def_->max_enemies) {
        spawn_enemy();
        spawn_timer_ = def_->spawn_every * (0.7f + rnd() * 0.6f);
    }
    for (Enemy &e : enemies_) {
        e.flash = std::max(0.0f, e.flash - dt);
        float dx = e.tx - e.x, dy = e.ty - e.y;
        float dist = std::hypot(dx, dy);
        if (dist < 8.0f) {
            e.tx = 80.0f + rnd() * (SCREEN_W - 160.0f);
            e.ty = 60.0f + rnd() * (SCREEN_H - 220.0f);
        } else {
            float step = std::min(dist, e.def->speed * dt);
            e.x += dx / dist * step;
            e.y += dy / dist * step;
        }
        e.fire_timer -= dt;
        if (e.fire_timer <= 0 && e.x > 0 && e.x < SCREEN_W) {
            e.fire_timer = e.def->fire_every * (0.7f + rnd() * 0.6f);
            shots_.push_back({e.x, e.y, 0.0f, SHOT_LIFE, e.def->shot_sprite});
        }
    }

    // Incoming shots
    for (size_t i = shots_.size(); i-- > 0;) {
        Shot &s = shots_[i];
        s.age += dt;
        if (s.age >= s.life) {
            hp_--;
            hurt_flash_ = 0.35f;
            shake_ = 0.3f;
            audio::play_sound(sfx_.hurt);
            shots_.erase(shots_.begin() + static_cast<long>(i));
        }
    }

    if (hp_ <= 0) {
        ending_ = Failed;
        end_timer_ = 1.5f;
        audio::stop_music();
    } else if (goal_reached()) {
        ending_ = Cleared;
        end_timer_ = 1.5f;
        for (const Enemy &e : enemies_) burst(e.x, e.y, RGBA8(255, 150, 60, 255), 20);
        enemies_.clear();
        shots_.clear();
        audio::play_sound(sfx_.clear);
    }
    return Running;
}

void Game::draw_crosshair() {
    const Texture *t = assets_.texture(cfg_.crosshair);
    if (t) {
        float s = 64.0f / std::max(t->w, t->h);
        vita2d_draw_texture_scale(t->tex, aim_x_ - t->w * s / 2, aim_y_ - t->h * s / 2, s, s);
    } else {
        unsigned c = RGBA8(120, 255, 160, 230);
        draw::frame(aim_x_ - 18, aim_y_ - 18, 36, 36, c, 2);
        draw::rect(aim_x_ - 30, aim_y_ - 1, 18, 2, c);
        draw::rect(aim_x_ + 12, aim_y_ - 1, 18, 2, c);
        draw::rect(aim_x_ - 1, aim_y_ - 30, 2, 18, c);
        draw::rect(aim_x_ - 1, aim_y_ + 12, 2, 18, c);
    }
    if (muzzle_ > 0) vita2d_draw_fill_circle(aim_x_, aim_y_, 10, RGBA8(255, 240, 180, 200));
}

void Game::draw_hud() {
    for (int i = 0; i < cfg_.player_hp; i++) {
        unsigned c = i < hp_ ? C_DANGER : RGBA8(70, 40, 40, 200);
        draw::rect(16 + i * 22, 14, 16, 16, c);
    }
    draw::text(SCREEN_W - 16, 32, C_WHITE, 1.0f, "SCORE " + std::to_string(score_), 2);

    std::string goal;
    if (!layers_.empty()) {
        int left = 0;
        for (const Layer &l : layers_) left += l.alive ? 1 : 0;
        goal = "Armor " + std::to_string(static_cast<int>(layers_.size()) - left) + "/" +
               std::to_string(layers_.size());
    }
    if (def_->kill_goal > 0) {
        if (!goal.empty()) goal += "   ";
        goal += "Drones " + std::to_string(std::min(kills_, def_->kill_goal)) + "/" +
                std::to_string(def_->kill_goal);
    }
    draw::text(16, SCREEN_H - 14, C_ACCENT, 0.9f, def_->name + "   " + goal);
}

void Game::draw() {
    float ox = 0, oy = 0;
    if (shake_ > 0) {
        ox = (rnd() - 0.5f) * 16.0f * shake_ / 0.3f;
        oy = (rnd() - 0.5f) * 16.0f * shake_ / 0.3f;
    }

    const Texture *bg = assets_.texture(def_->background);
    if (bg) {
        draw::cover(bg, ox - 8, oy - 8, SCREEN_W + 16, SCREEN_H + 16);
    } else {
        draw::starfield(time_);
    }

    const Texture *reveal = ending_ == Cleared ? assets_.texture(def_->reveal) : nullptr;
    const Texture *base = assets_.texture(def_->waifu);
    if (reveal) {
        float w = SCREEN_H * def_->waifu_scale * reveal->w / reveal->h;
        draw::fit(reveal, SCREEN_W * def_->waifu_x - w / 2 + ox, oy, w, SCREEN_H);
    } else if (base) {
        float bs = wscale_ / base->scale;
        vita2d_draw_texture_scale(base->tex, wx_ + ox, wy_ + oy, bs, bs);
    }
    if (!reveal) {
        for (const Layer &l : layers_) {
            if (!l.alive) continue;
            const Texture *t = assets_.texture(l.def->sprite);
            if (!t) continue;
            float x = wx_ + l.def->x * wscale_ + ox, y = wy_ + l.def->y * wscale_ + oy;
            float ts = wscale_ / t->scale;
            unsigned tint = l.flash > 0 ? RGBA8(255, 160, 160, 255) : C_WHITE;
            vita2d_draw_texture_tint_scale(t->tex, x, y, ts, ts, tint);
            // Damage indicator: a thin bar over the layer once it was hit.
            if (l.hp < l.def->hp) {
                float bw = std::min(120.0f, t->w * ts);
                float bx = x + (t->w * ts - bw) / 2, by = y - 8;
                draw::rect(bx, by, bw, 4, RGBA8(0, 0, 0, 160));
                draw::rect(bx, by, bw * l.hp / l.def->hp, 4, C_ACCENT);
            }
        }
    }

    for (const Enemy &e : enemies_) {
        const Texture *t = assets_.texture(e.def->sprite);
        unsigned tint = e.flash > 0 ? RGBA8(255, 120, 120, 255) : C_WHITE;
        if (t) {
            float s = e.def->size / std::max(t->w, t->h);
            vita2d_draw_texture_tint_scale(t->tex, e.x - t->w * s / 2 + ox, e.y - t->h * s / 2 + oy, s, s, tint);
        } else {
            float r = e.def->size * 0.4f;
            vita2d_draw_fill_circle(e.x + ox, e.y + oy, r, e.flash > 0 ? C_WHITE : RGBA8(200, 70, 90, 255));
            vita2d_draw_fill_circle(e.x + ox, e.y + oy, r * 0.45f, RGBA8(255, 220, 120, 255));
        }
    }

    for (const Shot &s : shots_) {
        float t = s.age / s.life;
        float r = 14.0f + 46.0f * t;
        const Texture *tex = assets_.texture(s.sprite);
        if (tex) {
            float sc = 2 * r / std::max(tex->w, tex->h);
            vita2d_draw_texture_scale(tex->tex, s.x - tex->w * sc / 2 + ox, s.y - tex->h * sc / 2 + oy, sc, sc);
        } else {
            unsigned a = static_cast<unsigned>(120 + 135 * t);
            vita2d_draw_fill_circle(s.x + ox, s.y + oy, r, RGBA8(255, 80, 40, a / 2));
            vita2d_draw_fill_circle(s.x + ox, s.y + oy, r * 0.55f, RGBA8(255, 200, 90, a));
        }
        // Ring that closes in as the shot is about to hit.
        draw::frame(s.x - r * 1.3f + ox, s.y - r * 1.3f + oy, r * 2.6f, r * 2.6f, RGBA8(255, 60, 60, 160), 2);
    }

    for (const Spark &s : sparks_) draw::rect(s.x + ox - 2, s.y + oy - 2, 4, 4, s.color);

    if (hurt_flash_ > 0) {
        draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(255, 0, 0, static_cast<unsigned>(hurt_flash_ * 300)));
    }

    draw_hud();
    if (ending_ == Running) draw_crosshair();

    if (ending_ != Running) {
        bool win = ending_ == Cleared;
        draw::rect(0, SCREEN_H / 2 - 50, SCREEN_W, 100, RGBA8(0, 0, 0, 150));
        draw::text(SCREEN_W / 2, SCREEN_H / 2 + 8, win ? C_ACCENT : C_DANGER, 2.0f,
                   win ? "STAGE CLEAR" : "GAME OVER", 1);
        if (end_timer_ <= 0) {
            draw::text(SCREEN_W / 2, SCREEN_H / 2 + 40, C_WHITE, 0.9f, "Press X to continue", 1);
        }
    }

    if (paused_) {
        draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 170));
        draw::text(SCREEN_W / 2, 200, C_WHITE, 2.0f, "PAUSE", 1);
        const char *items[2] = {"Resume", "Quit to stage select"};
        for (int i = 0; i < 2; i++) {
            draw::text(SCREEN_W / 2, 270 + i * 40, i == pause_choice_ ? C_ACCENT : C_WHITE, 1.2f,
                       std::string(i == pause_choice_ ? "> " : "  ") + items[i], 1);
        }
    }
}
