#include "rail.hpp"

#include <algorithm>
#include <unordered_map>
#include <cmath>
#include <cstdio>

#include <psp2/kernel/processmgr.h>
#include <vita2d.h>

#include "audio.hpp"
#include "bikes.hpp"
#include "common.hpp"
#include "draw.hpp"
#include "ui.hpp"

namespace {

// The PC camera shows 16 x 9 canvas units; on the 960 x 544 screen that is
// 60 pixels per unit (a few pixels more are visible at the top and bottom).
constexpr float PX = 60.0f;
constexpr float DEG = 3.14159265f / 180.0f;
constexpr float BULLET_SPEED = 33.0f / 1.11034f;  // see UNIT_SCALE  // bulletspeed of the pooled player shots
constexpr int CLOTH_DAMAGE = 5;                   // DamageManager 1000 / 1000 * 5
// DamageManager values of the bikes' shots: focus, spread, magnetic
constexpr int kShotDamage[3] = {1500, 1000, 1200};
constexpr int BALL_DAMAGE = 10000;
constexpr int kClothDamage[3] = {7, 5, 6};  // per hit on a garment, by bike
constexpr float UNIT_SCALE = 1.11034f;  // bulletspeed / UNIT_SCALE = canvas units per second
constexpr float ITEM_GRAVITY = 0.05f * 9.81f / UNIT_SCALE;  // Rigidbody2D gravityScale 0.05
constexpr float CAMERA_TRIGGER = 0.6f;  // half size of the camera's trigger box
constexpr float PLAYER_RADIUS = 0.12f;
constexpr float BULLET_RADIUS = 0.09f;

constexpr unsigned C_WHITE = RGBA8(255, 255, 255, 255);
constexpr unsigned C_DIM = RGBA8(170, 175, 200, 255);
constexpr unsigned C_ACCENT = RGBA8(255, 120, 200, 255);

unsigned lerp_color(unsigned a, unsigned b, float t) {
    unsigned out = 0;
    for (int i = 0; i < 4; i++) {
        float ca = (a >> (i * 8)) & 0xFF, cb = (b >> (i * 8)) & 0xFF;
        out |= static_cast<unsigned>(ca + (cb - ca) * t) << (i * 8);
    }
    return out;
}

unsigned with_alpha(unsigned c, float a) {
    float base = ((c >> 24) & 0xFF) * std::min(1.0f, std::max(0.0f, a));
    return (c & 0x00FFFFFF) | (static_cast<unsigned>(base) << 24);
}

bool starts_with(const std::string &s, const std::string &p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

// Coloured triangles collected into one draw call. Positions in pixels, the
// colours are interpolated (alpha 0 at the rim makes a soft glow).
class Mesh {
public:
    void tri(float x0, float y0, unsigned c0, float x1, float y1, unsigned c1, float x2, float y2, unsigned c2) {
        put(x0, y0, c0);
        put(x1, y1, c1);
        put(x2, y2, c2);
    }
    // a, b on one side, c, d on the other (a-b-d-c around the quad)
    void quad(float ax, float ay, unsigned ca, float bx, float by, unsigned cb, float cx, float cy, unsigned cc, float dx,
              float dy, unsigned cd) {
        tri(ax, ay, ca, bx, by, cb, cx, cy, cc);
        tri(bx, by, cb, cx, cy, cc, dx, dy, cd);
    }
    void line(float x0, float y0, float x1, float y1, float width, unsigned c) {
        float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.01f) return;
        float nx = -dy / len * width / 2, ny = dx / len * width / 2;
        quad(x0 + nx, y0 + ny, c, x1 + nx, y1 + ny, c, x0 - nx, y0 - ny, c, x1 - nx, y1 - ny, c);
    }
    void flush() {
        // the index buffer of vita2d is 16 bit; keep a reserve in its pool for
        // the HUD, which is drawn later in the same frame
        constexpr unsigned kReserve = 256 * 1024;
        size_t n = std::min<size_t>(v_.size(), 65535 / 3 * 3);
        unsigned bytes = static_cast<unsigned>(n * sizeof(vita2d_color_vertex));
        if (n > 0 && vita2d_pool_free_space() > bytes + kReserve) {
            void *p = vita2d_pool_memalign(bytes, sizeof(vita2d_color_vertex));
            if (p) {
                std::copy(v_.begin(), v_.begin() + static_cast<long>(n), static_cast<vita2d_color_vertex *>(p));
                vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLES, static_cast<vita2d_color_vertex *>(p), n);
            }
        }
        v_.clear();
    }

private:
    void put(float x, float y, unsigned c) {
        vita2d_color_vertex p;
        p.x = x;
        p.y = y;
        p.z = 0.5f;
        p.color = c;
        v_.push_back(p);
    }
    std::vector<vita2d_color_vertex> v_;
};
Mesh mesh;  // shared, keeps its memory

const char *kSpikeAI[] = {"Spike1_CircleLeft_AI", "Spike2_Left_AI", "Spike3_Down_AI", "Spike4_Right_AI",
                          "Spike5_CircleRight_AI"};

}  // namespace

RailGame::RailGame(Assets &assets, const GameData &data) : assets_(assets), data_(data) {
    std::string path = data_path("stages/hud.json"), error;
    std::string probe;
    if (read_file(path, probe)) {
        hud_.reset(new Ui(assets_));
        if (!hud_->load(path, error)) {
            log_printf("hud.json: %s", error.c_str());
            hud_.reset();
        } else {
            // only the ones that play by themselves; the code drives the rest
            hud_->set_auto({"Topbar_Points", "Glitch", "SpecialOnGame", "Title_Letters", "Transition", "Ready"});
            trans_root_ = hud_->find("Transition_Main");
            // the GO! flash is a plain white Image without a sprite
            if (UiNode *f = trans_root_ ? trans_root_->find("GoTransition/FlashGoBG") : nullptr) f->has_image = true;
            hud_root_ = hud_->find("HUD");
            pause_root_ = hud_->find("Pause_Main");
            if (pause_root_) {
                // Events/Pause_Main sits in the camera's world canvas; measured
                // against the original's screenshot the group is 2.06 times
                // bigger than its own scale says.
                pause_root_->kx = pause_root_->ky = 2.06f;
                for (const char *off : {"PauseGroup/Select_Option/Btn_OpenSSFolder", "PauseGroup/Sounds",
                                        "PauseGroup/Options_Menu", "PauseGroup/Controls/Btn_InputChanger",
                                        "PauseGroup/Controls/[Mobile] BG_Controls"})
                    if (UiNode *n = pause_root_->find(off)) n->on = false;
            }
            hud_skip_ = hud_->find("BtnSkipIntro");
            log_printf("hud.json loaded");
        }
    }
    path = data_path("stages/warning.json");
    if (read_file(path, probe)) {
        warn_ui_.reset(new Ui(assets_));
        warn_root_ = warn_ui_->load(path, error) ? warn_ui_->find("WarningBoss_Main") : nullptr;
        warn_ = warn_root_ ? warn_root_->find("Warning") : nullptr;
        if (!warn_) {
            log_printf("warning.json: %s", error.empty() ? "no WarningBoss_Main/Warning" : error.c_str());
            warn_ui_.reset();
            warn_root_ = nullptr;
        } else {
            warn_->on = false;
            warn_city_ = warn_->find("mask/imgWarning");
            // upheavtt has capitals only: the original shows the texts in capitals
            for (const char *t : {"WarningText/txtWarning", "BlackBands/imgBandTop/txtWarning_TopBand",
                                  "BlackBands/imgBandBot/txtWarning_BotBand"})
                if (UiNode *n = warn_->find(t))
                    for (char &c : n->text.text) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            log_printf("warning.json loaded");
        }
    }
}

RailGame::~RailGame() {
    free_cyan();
    if (scene_) {
        vita2d_wait_rendering_done();
        vita2d_free_texture(scene_);
    }
}

float RailGame::rnd() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return (rng_ & 0xFFFFFF) / 16777216.0f;
}

// ------------------------------------------------------------------ assets

const Texture *RailGame::tex(const std::string &name) {
    return assets_.find_texture(name);
}

void RailGame::sprite(const std::string &name, float x, float y, float w, float h, float rot_deg, unsigned color,
                      bool flip, bool whole) {
    float r = std::max(w, h) * 0.75f;
    if (x + r < 0 || x - r > SCREEN_W || y + r < 0 || y - r > SCREEN_H) return;
    if (name.empty()) {
        draw::rect(x - w / 2, y - h / 2, w, h, color);
        return;
    }
    sprite(tex(name), x, y, w, h, rot_deg, color, flip, whole);
}

void RailGame::sprite(const Texture *t, float x, float y, float w, float h, float rot_deg, unsigned color, bool flip,
                      bool whole) {
    if (!t || t->w <= 0 || t->h <= 0) return;
    if (flip) w = -w;
    if (whole) t->place(x, y, w, h, -rot_deg * DEG);
    vita2d_draw_texture_tint_scale_rotate(t->tex, x, y, w / t->w, h / t->h, -rot_deg * DEG, color);
}

int RailGame::sound(const std::string &keyword) {
    auto it = sounds_.find(keyword);
    if (it != sounds_.end()) return it->second;
    int handle = -1;
    auto clip = data_.sound_clips.find(keyword);
    if (clip != data_.sound_clips.end() && !clip->second.empty()) {
        std::string key = safe_name(clip->second);
        std::string path = assets_.sound_path(key);
        if (path.empty()) path = assets_.music_path(key);
        if (!path.empty()) handle = audio::load_sound(path);
        if (handle < 0) log_printf("sound %s (%s) not available", keyword.c_str(), key.c_str());
    }
    sounds_[keyword] = handle;
    return handle;
}

void RailGame::play(const std::string &keyword, float volume) {
    int h = sound(keyword);
    if (h >= 0) audio::play_sound(h, volume);
}

std::string RailGame::music_path(const std::string &keyword) {
    auto clip = data_.music_clips.find(keyword);
    if (clip == data_.music_clips.end()) return "";
    std::string key = safe_name(clip->second);
    std::string path = assets_.music_path(key);
    return path.empty() ? assets_.sound_path(key) : path;
}

// Tracks that are not in the data (the DLC's, for instance) are left out.
void RailGame::play_random_music(const std::string &prefix, int count) {
    std::vector<std::string> paths;
    for (int i = 0; i < count; i++) {
        std::string m = music_path(prefix + std::to_string(i));
        if (!m.empty()) paths.push_back(m);
    }
    if (paths.empty()) return;
    audio::play_music(paths[static_cast<size_t>(rnd() * paths.size()) % paths.size()]);
}

// ------------------------------------------------------------------- setup

void RailGame::start(const StageDef *stage, int difficulty, bool gallery, const Options &opts) {
    st_ = stage;
    // the time until a stage is chosen differs from launch to launch
    rng_ ^= static_cast<unsigned>(sceKernelGetProcessTimeWide());
    if (rng_ == 0) rng_ = 0x2545F491u;  // xorshift never leaves 0
    free_cyan();  // another bike, other pictures
    opts_ = opts;
    opts_.bike = std::min(bikes::kCount - 1, std::max(0, opts_.bike));
    opts_.special = std::min(bikes::kSpecials - 1, std::max(0, opts_.special));
    slow_on_ = glitch_on_ = false;
    glitch_lock_ = 0;
    waifu_t_ = -1;
    waifu_cleared_ = waifu_ring_ = false;
    bomb_hearts_ = false;
    // The bonus girls (3 Gisele, 6 Shannon, 10 Arouse-chan) have the special
    // MONEY and shoot notes. The original's PlayerSpecial.SpecialBomb leaves
    // out Shannon and shows the plain bomb there although the menu and the
    // HUD say MONEY; the port rains money for all three.
    money_ = opts_.money;
    money_t_ = -1;
    money_emit_ = 0;
    puffs_.clear();
    glitch_emit_ = 0;
    glitch_fx_t_ = -1;
    ready_t_ = 0;
    balls_.clear();
    point_texts_.clear();
    booms_.clear();
    diff_index_ = std::max(0, std::min(difficulty, static_cast<int>(data_.difficulty.size()) - 1));
    diff_ = data_.difficulty[diff_index_];
    gallery_ = gallery;
    if (diff_.name == "Gentleman") opts_.one_hand = false;
    // the bike's sprites, when this data has them
    const bikes::Bike &bk = bikes::get(opts_.bike);
    auto pick = [&](const std::vector<const char *> &own, const std::vector<std::string> &fallback,
                    std::vector<std::string> &out) {
        out.clear();
        for (const char *n : own)
            if (tex(n)) out.push_back(n);
        if (out.size() != own.size()) out = fallback;
    };
    pick(bk.idle, data_.ship_idle, ship_idle_);
    pick(bk.left, data_.ship_left, ship_left_);
    pick(bk.right, data_.ship_right, ship_right_);
    shot_sprite_ = tex(bk.shot) ? std::string(bk.shot) : data_.bullet_sprite;
    paused_ = false;
    warn_t_ = -1;
    warn_music_.clear();
    if (warn_) warn_->on = false;
    time_ = 0;
    score_ = 0;
    stars_ = 0;
    special_ = 0;
    charges_ = diff_.name == "Easy" ? 1 : 0;
    lives_ = diff_.lives;
    dead_timer_ = 0;
    invuln_ = 0;
    fire_cd_ = 0;
    flash_screen_ = 0;
    shake_ = 0;
    bomb_t_ = -1;
    px_ = 0;
    py_ = -2.5f;
    pvx_ = 0;
    player_visible_ = false;
    bullets_.clear();
    shots_.clear();
    coins_.clear();
    sparks_.clear();
    volleys_.clear();
    hidden_paths_.clear();
    boss_enemy_ = -1;
    items_.clear();
    helper_shots_.clear();
    for (Helper &h : helpers_) h = Helper();
    socket_ = 0;
    pickup_lock_ = 0;
    pickup_timer_ = 0;
    powerup_state_.assign(st_->powerups.size(), 0);
    spawn_point_.clear();
    for (const MinibossSpawnDef &sp : st_->miniboss_spawns)
        spawn_point_.push_back(static_cast<int>(rnd() * sp.points.size()) % static_cast<int>(sp.points.size()));
    away_done_.assign(st_->miniboss_away.size(), false);

    float hp_mult = diff_.name == "Hard" ? 0.5f : 1.0f;  // GirlsClothes: only Hard changes the clothes' HP
    groups_.assign(st_->group_count, PartRt());
    pieces_.assign(st_->piece_count, PartRt());
    for (const GroupDef &gd : st_->groups) {
        // GirlsClothes doubles the scene value in Start().
        groups_[gd.id].hp = groups_[gd.id].max_hp = std::max(1, static_cast<int>(gd.hp * 2 * hp_mult));
        for (const PieceDef &p : gd.pieces) {
            if (p.id < 0 || p.id >= st_->piece_count) continue;
            pieces_[p.id].hp = pieces_[p.id].max_hp = std::max(1, static_cast<int>(p.hp * 2 * hp_mult));
        }
    }

    enemies_.clear();
    total_enemy_score_ = 0;
    for (const RailEnemyDef &d : st_->enemies) {
        if (d.phase == 2) continue;  // summoned at the MinibossSpawnPoints (spawn_minibosses)
        EnemyRt e;
        e.def = &d;
        e.tmpl = &st_->templates[d.tmpl];
        e.follow = !d.stopped;
        for (const UnitDef &u : e.tmpl->units) {
            UnitRt r;
            r.hp = u.hp;
            r.x = u.ox;
            r.y = u.oy;
            r.sprite = u.sprite;
            if (u.stopped) e.follow = false;
            e.units.push_back(r);
            total_enemy_score_ += u.score;
        }
        if (!e.units.empty()) enemies_.push_back(e);
    }

    // Preload the sounds that are played during the fight.
    for (const char *k : {"ClothDestroy", "SmallExplosion", "BigExplosion", "WarningBoss", "StarPickup",
                          "SpecialUse", "NoSpecial", "PhotoSound", "GameOver", "OnPlayerDeath", "GetPowerUp",
                          "ShootMissile", "ShootLayser", "MissileExplosion", "VoiceSpecialReady", "SpecialSlowUse",
                          "FeedbackNoSpecial"})
        sound(k);
    setup_hud();

    preload();
    cam_x_ = st_->cam_x;
    cam_y_ = st_->cam_y;
    if (gallery_) {
        for (auto &g : groups_) g.alive = false;
        for (auto &p : pieces_) p.alive = false;
        for (auto &e : enemies_) e.state = 3;
        enter(Photo);
        audio::play_music(music_path("MenuSound"));
        return;
    }
    play_random_music("GameSound", 5);  // OnStartGirlStage
    enter(Intro);
    log_printf("rail stage %d started, difficulty %s, %u enemies", st_->index, diff_.name.c_str(),
               static_cast<unsigned>(enemies_.size()));
}

// Every picture of the stage itself (the girl, her clothes, the enemies and
// their animations, the power-ups), the girl first: she takes longest.
std::vector<std::string> RailGame::stage_pictures(const StageDef *st) const {
    std::vector<std::string> out;
    std::set<std::string> seen;
    auto add = [&](const std::string &s) {
        if (!s.empty() && seen.insert(s).second) out.push_back(s);
    };
    std::set<std::string> clips(std::begin(kSpikeAI), std::end(kSpikeAI));
    for (const DrawItem &d : st->girl_draw) add(d.sprite);
    for (const GroupDef &g : st->groups) {
        add(g.sprite);
        add(g.flash_sprite);
    }
    for (const RailEnemyDef &d : st->enemies) {
        if (d.tmpl < 0 || d.tmpl >= static_cast<int>(st->templates.size())) continue;
        const EnemyTemplate &t = st->templates[d.tmpl];
        for (const UnitDef &u : t.units) add(u.sprite);
        clips.insert(t.chain.begin(), t.chain.end());
    }
    for (const std::string &name : clips)
        if (const Clip *c = data_.clip(name))
            for (const auto &kv : c->tracks)
                for (const auto &k : kv.second.sprites) add(k.second);
    for (const PowerUpDef &p : st->powerups) add(p.sprite);
    return out;
}

// A girl was chosen in the menu: her stage loads while the bike and the
// special are picked. Pictures that do not fit next to the menu are left out
// (Assets::prefetch) and come with the loading screen as before.
void RailGame::prefetch(const StageDef *st) {
    if (!st) return;
    std::vector<std::string> names = stage_pictures(st);
    for (const std::string &s : names) assets_.prefetch(s);
    log_printf("stage %d: %u pictures prefetched in the menu", st->index, static_cast<unsigned>(names.size()));
}

// Decodes every image the stage can show before it starts. Loading a PNG
// from the memory card takes a noticeable part of a second, so images that
// were first loaded when an enemy or power-up appeared made the game stutter.
void RailGame::preload() {
    std::vector<std::string> names = stage_pictures(st_);
    std::set<std::string> seen(names.begin(), names.end());
    auto add = [&](const std::string &s) {
        if (!s.empty() && seen.insert(s).second) names.push_back(s);
    };
    add("SHOOT_3_66e724");  // the bomb's ring
    for (const char *s : {"ASSISTANT_1", "ASSISTANT_2", "ASSISTANT_3", "ASSISTANT_4", "MISSILE_SHOT_31e93d", "SHOOT_9"})
        add(s);
    for (const GameData::Assistant &a : data_.assistants) {
        add(a.bullet_sprite);
        add(a.trail_sprite);
    }
    for (const auto *list : {&data_.ship_idle, &data_.ship_left, &data_.ship_right, &data_.ship_down, &data_.enemy_bullet_frames})
        for (const std::string &s : *list) add(s);
    for (const char *s : {"Explosion2", "sprite_toonGlow_a", "particles", "mira", "star_1_3", "star_2_4", "star_3_4",
                          "star_4_4", "star_5_4"})
        add(s);
    for (const char *s : {"FRONT", "PRISMFX_FRONT", "STAR_BAR", "STAR_BAR_EMPTY"}) add(s);
    // the pictures of the chosen special
    if (money_) add("MONEY_RAIN"), add("MONEY_Flat");
    switch (opts_.money ? bikes::Bomb : opts_.special) {
        case bikes::Slow:
            for (const char *s : {"BAR_EMPTY_2", "BAR_FILL_1"}) add(s);
            break;
        case bikes::IncSpeed:
            for (const char *s : {"BAR_EMPTY_2", "BAR_FILL_1", "SPEED_PARTICLE", "GLITCH"}) add(s);
            break;
        case bikes::Ball:
            for (const char *s : {"explosion_2", "explosion_2_00"}) add(s);
            break;
        case bikes::Waifu:
            for (const char *s : {"PW", "PA", "PI", "PF", "PU", "PH"}) add(s);
            break;
        default:
            break;
    }
    for (const std::string &s : {data_.bullet_sprite, data_.enemy_bullet_sprite, data_.coin_sprite, data_.reticle_sprite,
                                 data_.star_empty, data_.star_full, data_.special_bar, diff_.icon})
        add(s);
    // decoded in the background while the loading screen is shown
    int loaded = 0;
    for (const std::string &s : names) {
        assets_.request(s);
        loaded++;
    }
    // the HUD, READY?/GO!, pause menu and their animations
    int ui = 0;
    if (hud_) {
        bool clips = true;
        for (UiNode *r : {hud_root_, hud_skip_, trans_root_, pause_root_}) {
            ui += hud_->preload(r, clips, true);  // the same in every stage: kept
            clips = false;
        }
    }
    if (warn_ui_) ui += warn_ui_->preload(warn_root_, true);
    log_printf("stage %d: %d of %u images requested, %d HUD images", st_->index, loaded,
               static_cast<unsigned>(names.size()), ui);
    loading_ = assets_.busy();
    loading_t_ = 0;
}

void RailGame::enter(Phase p) {
    static const char *names[] = {"intro", "go", "level", "warning", "boss", "boss dead", "results", "photo", "game over"};
    int started = 0;
    for (const EnemyRt &e : enemies_) started += e.state >= 2 ? 1 : 0;
    log_printf("phase %s at %.1fs: camera %.2f,%.2f, %d/%u enemies appeared, score %d, clothes %d%%", names[p], time_,
               cam_x_, cam_y_, started, static_cast<unsigned>(enemies_.size()), score_, cloth_percent());
    phase_ = p;
    phase_time_ = 0;
    switch (p) {
        case Intro:
            player_visible_ = false;
            if (st_->intro.empty()) {
                enter(Go);
                return;
            }
            set_path(st_->intro, false);
            break;
        case Go:
            if (!st_->intro.empty()) {
                cam_x_ = st_->intro.back().x;
                cam_y_ = st_->intro.back().y;
            }
            player_visible_ = true;
            px_ = 0;
            py_ = trans_root_ ? -2.5f : -4.5f;
            invuln_ = 1.7f;
            shield_ = false;
            if (trans_root_) {
                // the intro skipped before the curtain was through: GoTransition
                // does not touch the curtain, so it would stay where it stopped
                if (UiNode *c = trans_root_->find("TransitionReady")) c->on = false;
                if (UiNode *c = trans_root_->find("TRANSITION")) c->on = false;
                hud_->trigger(trans_root_, "goGo");  // GO! banner with its flash
                play("VoiceGo");
            }
            break;
        case Level:
            set_path(st_->level, false);
            break;
        case Warning:
            if (warn_) {
                start_warning();
            } else {
                play("WarningBoss");
            }
            break;
        case Boss: {
            bullets_.clear();
            volleys_.clear();
            set_path(st_->boss, true);
            for (size_t i = 0; i < enemies_.size(); i++) {
                EnemyRt &e = enemies_[i];
                if (e.def->phase == 1) {
                    start_enemy(e);
                    if (boss_enemy_ < 0 || e.def->boss) boss_enemy_ = static_cast<int>(i);
                } else if (e.state < 3 && e.def->phase == 0 && e.state != 2) {
                    e.state = 3;  // never reached
                }
            }
            std::string m = music_path(st_->boss_music.empty() ? "BossSound" : st_->boss_music);
            if (warn_t_ >= 0) {
                warn_music_ = m;  // after the warning, as in the original
            } else if (!m.empty()) {
                audio::play_music(m);
            }
            break;
        }
        case BossDead:
            bullets_to_coins();
            volleys_.clear();
            warn_music_.clear();  // the boss fell before the warning ended
            if (boss_enemy_ >= 0) play_random_music("EndBoss", data_.end_boss_tracks);  // RandomEndBossSound
            break;
        case Results:
            finish_results();
            break;
        case Photo:
            player_visible_ = false;
            bullets_.clear();
            coins_.clear();
            break;
        case GameOver:
            play("GameOver");
            break;
    }
}

void RailGame::set_path(const std::vector<Waypoint> &path, bool loop) {
    mover_.path = &path;
    mover_.next = 0;
    mover_.wait = 0;
    mover_.loop = loop;
    mover_.done = path.empty();
}

void RailGame::move_camera(float dt, float mult) {
    if (mover_.done || !mover_.path) return;
    const std::vector<Waypoint> &p = *mover_.path;
    if (mover_.wait > 0) {
        mover_.wait -= dt;
        if (mover_.wait > 0) return;
        mover_.next++;
        if (mover_.next >= p.size()) {
            if (mover_.loop) {
                mover_.next = 0;
            } else {
                mover_.done = true;
                return;
            }
        }
    }
    const Waypoint &w = p[mover_.next];
    // speedToNextWaypoint belongs to the waypoint the camera is leaving.
    const Waypoint &from = mover_.next > 0 ? p[mover_.next - 1] : (mover_.loop ? p.back() : w);
    float dx = w.x - cam_x_, dy = w.y - cam_y_;
    float dist = std::sqrt(dx * dx + dy * dy);
    float step = from.speed * mult * dt;
    if (dist <= step) {
        cam_x_ = w.x;
        cam_y_ = w.y;
        mover_.wait = std::max(0.0001f, w.wait);
    } else {
        cam_x_ += dx / dist * step;
        cam_y_ += dy / dist * step;
    }
}

int RailGame::cloth_percent() const {
    int total = 0, gone = 0;
    if (!st_) return 0;
    for (const GroupDef &g : st_->groups) {
        total++;
        gone += groups_[g.id].alive ? 0 : 1;
        for (const PieceDef &p : g.pieces) {
            total++;
            gone += pieces_[p.id].alive ? 0 : 1;
        }
    }
    if (total == 0) return 0;
    int pct = gone * 100 / total;
    return pct > 97 ? 100 : pct;
}

void RailGame::finish_results() {
    // Every enemy adds a sixth of its score to the star thresholds.
    float step = std::max(1.0f, total_enemy_score_ * diff_.points / 6.0f);
    stars_ = std::min(5, static_cast<int>(score_ / step));
}

// ------------------------------------------------------------------ update

// The music pauses, the warning sound plays and the clip WarningBossAnim
// runs: fade in for 1 s, WARNING and the red city blink every 0.5 s, the
// bands scroll, fade out from 4 s; at 5 s the boss music starts.
void RailGame::start_warning() {
    warn_->on = true;
    warn_ui_->restart(warn_);
    warn_ui_->trigger(warn_, "Go");
    warn_t_ = 0;
    warn_x_ = warn_y_ = 0;
    audio::stop_music();
    play("WarningBoss");
}

void RailGame::update_warning(float dt, const Input &in) {
    if (!warn_ || warn_t_ < 0) return;
    warn_t_ += dt;
    warn_ui_->update(warn_root_, dt);
    // WarningBossMovement: the city in the band moves against the stick
    float mx = in.lx, my = -in.ly;
    if (in.held & SCE_CTRL_LEFT) mx = -1;
    if (in.held & SCE_CTRL_RIGHT) mx = 1;
    if (in.held & SCE_CTRL_UP) my = 1;
    if (in.held & SCE_CTRL_DOWN) my = -1;
    float len = std::sqrt(mx * mx + my * my);
    if (len < 0.2f) {
        mx = my = 0;
    } else {
        mx /= len;
        my /= len;
    }
    warn_x_ = std::max(-2.09f, std::min(2.09f, warn_x_ - mx * 2 * dt));
    warn_y_ = std::max(-4.06f, std::min(4.06f, warn_y_ - my * 2 * dt));
    if (warn_city_) {
        warn_city_->off_x = warn_x_ * 100;
        warn_city_->off_y = warn_y_ * 100;
    }
    if (warn_t_ >= 5.0f) {
        warn_->on = false;
        warn_t_ = -1;
        if (!warn_music_.empty()) audio::play_music(warn_music_);
        warn_music_.clear();
    }
}

RailGame::Result RailGame::update(float dt, const Input &in) {
    if (!st_) return Quit;
    if (loading_) {
        loading_t_ += dt;
        if (assets_.busy()) return Running;
        loading_ = false;
        log_printf("stage %d: pictures loaded in %.1f s", st_->index, loading_t_);
        assets_.log_load_stats("stage");
        phase_time_ = 0;
    }
    if (paused_) {
        pause_t_ += dt;
        if (pause_root_) {
            // the HUD stands still but stays "seen" (no restart after the pause)
            hud_->update(pause_root_, dt);
            for (UiNode *r : {hud_root_, hud_skip_, trans_root_})
                if (r) hud_->update(r, 0, false);
        }
        return update_pause(in);
    }
    if (in.hit(SCE_CTRL_START) && phase_ != Intro && phase_ != Photo && phase_ != Results && phase_ != GameOver) {
        paused_ = true;
        pause_choice_ = 2;
        pause_confirm_ = -1;
        pause_controls_ = false;
        pause_t_ = 0;
        if (pause_root_) {
            if (UiNode *t = pause_root_->find("PauseGroup/Title_Letters")) hud_->restart(t);
        }
        return Running;
    }

    if (hud_) {
        if (hud_root_) hud_->update(hud_root_, dt);
        if (hud_skip_) hud_->update(hud_skip_, dt, !hud_root_);
        if (trans_root_) hud_->update(trans_root_, dt, false);
    }
    update_warning(dt, in);
    if (slow_on_) dt *= 0.5f;  // slow motion: the whole game at half speed
    time_ += dt;
    phase_time_ += dt;
    float speed_mult = diff_.name == "Hard" ? 2.0f : 1.0f;
    if (glitch_on_) speed_mult *= 2.0f;  // the camera rail at double speed
    flash_screen_ = std::max(0.0f, flash_screen_ - dt * 3);
    shake_ = std::max(0.0f, shake_ - dt);

    switch (phase_) {
        case Intro:
            // with the original transition: 1 s black, 2 s the curtain slides
            // away, READY? from 3 s, "Are you ready?" at 3.5 s, the camera
            // starts at 4 s
            if (trans_root_ && !ready_voice_ && phase_time_ >= 3.5f) {
                ready_voice_ = true;
                play("VoiceReady");
            }
            if (!trans_root_ || phase_time_ >= 4.0f) move_camera(dt, 1.0f);
            if (mover_.done || in.hit(SCE_CTRL_START) || in.confirm() || in.hit(SCE_CTRL_RTRIGGER)) enter(Go);
            break;
        case Go:
            if (!trans_root_) py_ = std::min(-2.5f, -4.5f + phase_time_ * 2.0f / 1.7f);
            if (phase_time_ >= 1.7f) enter(Level);
            break;
        case Level:
            move_camera(dt, speed_mult);
            if (mover_.done) enter(Warning);
            break;
        case Warning:
            // the original's boss comes 0.3 s after the warning appears
            if (phase_time_ > (warn_ ? 0.3f : 2.3f)) enter(Boss);
            break;
        case Boss:
            move_camera(dt, 1.0f);
            if (boss_enemy_ < 0 && phase_time_ > 3.0f) enter(BossDead);  // stage without a boss
            break;
        case BossDead:
            if (phase_time_ > 1.5f) py_ += dt * 6;  // the ship flies off
            if (phase_time_ > 4.0f) enter(Results);
            break;
        case Results:
            if (phase_time_ > 1.0f && (in.confirm() || in.hit(SCE_CTRL_START))) enter(Photo);
            break;
        case Photo: {
            float mx = in.lx, my = -in.ly;
            if (in.down(SCE_CTRL_LEFT)) mx = -1;
            if (in.down(SCE_CTRL_RIGHT)) mx = 1;
            if (in.down(SCE_CTRL_UP)) my = 1;
            if (in.down(SCE_CTRL_DOWN)) my = -1;
            cam_x_ += mx * st_->free_speed * 0.6f * dt;
            cam_y_ += my * st_->free_speed * 0.6f * dt;
            cam_x_ = std::min(st_->free_max_x, std::max(st_->free_min_x, cam_x_));
            cam_y_ = std::min(st_->free_max_y, std::max(st_->free_min_y, cam_y_));
            if (in.confirm()) {
                flash_screen_ = 1;
                play("PhotoSound");
            }
            if (in.cancel() || in.hit(SCE_CTRL_START)) return gallery_ ? Quit : Cleared;
            break;
        }
        case GameOver:
            if (phase_time_ > 1.5f) {
                if (in.confirm()) {
                    start(st_, diff_index_, false, opts_);
                    return Running;
                }
                if (in.cancel()) return Failed;
            }
            break;
    }

    if (phase_ == Go || phase_ == Level || phase_ == Warning || phase_ == Boss || phase_ == BossDead) {
        if (phase_ != BossDead) update_player(dt, in);
        bool shooting = phase_ != BossDead && phase_ != Go && player_visible_ && dead_timer_ <= 0 &&
                        (opts_.one_hand || in.down(SCE_CTRL_SQUARE) || in.down(SCE_CTRL_CROSS) ||
                         in.down(SCE_CTRL_RTRIGGER));
        update_specials(dt);
        update_helpers(dt, shooting);
        // at 30 fps a shot flies 1.1 units a frame: two half steps keep it
        // from jumping over small enemies and garments
        int steps = dt > 1.0f / 45 ? 2 : 1;
        for (int k = 0; k < steps; k++) {
            update_shots(dt / steps);
            update_helper_shots(dt / steps);
        }
        update_balls(dt);
        spawn_minibosses();
        update_enemies(dt);
        update_items(dt);
        for (int k = 0; k < steps; k++) update_bullets(dt / steps);
        update_coins(dt);
    }
    update_sparks(dt);
    update_money(dt);
    update_puffs(dt);
    update_booms(dt);
    update_bomb(dt);

    // Animated skirt: toggles between its two frames (GirlSpriteSystem).
    return Running;
}

void RailGame::update_player(float dt, const Input &in) {
    if (dead_timer_ > 0) {
        dead_timer_ -= dt;
        if (dead_timer_ <= 0) {
            if (lives_ <= 0) {
                enter(GameOver);
                return;
            }
            player_visible_ = true;
            px_ = 0;
            py_ = -2.5f;
            invuln_ = 3.6f;
            shield_ = true;
        }
        return;
    }
    invuln_ = std::max(0.0f, invuln_ - dt);
    if (phase_ == Go) return;

    float mx = in.lx, my = -in.ly;
    if (in.down(SCE_CTRL_LEFT)) mx = -1;
    if (in.down(SCE_CTRL_RIGHT)) mx = 1;
    if (in.down(SCE_CTRL_UP)) my = 1;
    if (in.down(SCE_CTRL_DOWN)) my = -1;
    float len = std::sqrt(mx * mx + my * my);
    if (len > 1) {
        mx /= len;
        my /= len;
    }
    // DEADZONE of the pause menu: stick moves under it do nothing
    bool dpad = in.down(SCE_CTRL_LEFT) || in.down(SCE_CTRL_RIGHT) || in.down(SCE_CTRL_UP) || in.down(SCE_CTRL_DOWN);
    if (!dpad && std::sqrt(in.lx * in.lx + in.ly * in.ly) < opts_.deadzone * 0.1f) mx = my = 0;
    float speed = data_.player_speed * 0.72f * opts_.speed / 10.0f;
    px_ = std::min(data_.max_x, std::max(data_.min_x, px_ + mx * speed * dt));
    py_ = std::min(data_.max_y, std::max(data_.min_y, py_ + my * speed * dt));
    pvx_ = mx;

    fire_cd_ -= dt;
    bool shooting = opts_.one_hand || in.down(SCE_CTRL_SQUARE) || in.down(SCE_CTRL_CROSS) || in.down(SCE_CTRL_RTRIGGER);
    if (shooting && fire_cd_ <= 0 && shots_.size() < 120) {
        fire_cd_ = data_.fire_rate;
        float y = py_ + 0.2f;
        switch (opts_.bike) {
            case 1:
                // spread: five beams side by side, turned by -80..-100
                // degrees; the whole group flies straight up and grows by 7
                // per second around its middle
                cone_next_ = (cone_next_ + 1) % 64;
                cones_[cone_next_] = Cone();
                cones_[cone_next_].beams = 31;
                for (int k = 0; k < bikes::kSpread; k++) {
                    const bikes::SpreadBeam &b = bikes::spread(k);
                    shots_.push_back({px_ + b.x, py_ + b.y, b.x * 7, BULLET_SPEED + b.y * 7, 1, 1, 0, nullptr, -1});
                    Shot &s = shots_.back();
                    s.cone = cone_next_;
                    s.beam = k;
                    s.len = b.len;
                    s.wid = b.wid;
                    s.rot = b.rot;
                }
                break;
            case 2:
                shots_.push_back({px_, y, 0, BULLET_SPEED * 15 / 18, 3, 2, 0, nullptr, -1});
                break;
            default:
                shots_.push_back({px_, y, 0, BULLET_SPEED, 3, 0, 0, nullptr, -1});
                break;
        }
    }
    if (in.hit(SCE_CTRL_TRIANGLE) || in.hit(SCE_CTRL_CIRCLE) || in.hit(SCE_CTRL_LTRIGGER)) use_special();
}

void RailGame::use_special() {
    int sp = opts_.money ? bikes::Bomb : opts_.special;
    auto no_special = [&]() {
        play("NoSpecial");
        play("FeedbackNoSpecial");
    };
    if (sp == bikes::Slow || sp == bikes::IncSpeed) {
        // the same key switches the bar special on and off
        bool &on = sp == bikes::Slow ? slow_on_ : glitch_on_;
        if (on) {
            on = false;
            if (sp == bikes::IncSpeed) {
                glitch_lock_ = 1.0f;
                glitch_fx_t_ = 0;  // GlitchPowerUpExit
            }
            return;
        }
        if (glitch_lock_ > 0) return;
        if (special_ <= 0 && charges_ <= 0) {
            no_special();
            return;
        }
        if (special_ <= 0) {
            charges_--;
            special_ = 1;
        }
        on = true;
        play("SpecialUse");
        if (sp == bikes::IncSpeed) glitch_fx_t_ = 0;  // GlitchPowerUp
        if (hud_) {
            UiNode *fx = hud_node(sp == bikes::Slow ? "SlowMotion" : "SpecialGlitch");
            if (fx) {
                // the clip switches the parts on and off again (DisableThis)
                fx->on = true;
                hud_->restart(fx);
                hud_->trigger(fx, "GoScale");
                if (UiNode *a = hud_node("SpecialGlitch/SpeedGlitch_Anim")) {
                    a->on = true;
                    hud_->trigger(a, "GoScale");
                }
            }
        }
        return;
    }
    if (sp == bikes::Ball) {
        // costs 0.4 of the bar; a charge pays when the bar is too low
        if (special_ + charges_ < 0.4f) {
            no_special();
            return;
        }
        special_ -= 0.4f;
        if (special_ < 0) {
            charges_--;
            special_ += 1;
        }
        // ObjectPingPong: speed 30, first straight up
        Ball b{};
        b.x = px_;
        b.y = py_ + 0.3f;
        b.vy = 30.0f / UNIT_SCALE;
        balls_.push_back(b);
        play("SpecialUse");
        return;
    }
    // bomb and love letter: one charge
    if (charges_ <= 0) {
        no_special();
        return;
    }
    charges_--;
    play("SpecialUse");
    if (sp == bikes::Waifu && !opts_.money) {
        // PlayerSpecialWaifu: the letters do the work (update_waifu)
        waifu_t_ = 0;
        waifu_cleared_ = waifu_ring_ = false;
        return;
    }
    bullets_to_coins();
    volleys_.clear();
    if (sp == bikes::Bomb && money_) {
        // money rain; the enemies and bullets go now and once more after 1 s
        money_t_ = 0;
        money_emit_ = 0;
        kill_all_normal();
        // prewarmed: the rain already fills the screen
        for (int i = 0; i < 200; i++) {
            float age = rnd() * 1.47f;
            puffs_.push_back({-8.5f + rnd() * 17, 4.9f - 0.5f * 9.81f / UNIT_SCALE * age * age, 0,
                              -9.81f / UNIT_SCALE * age, 1.47f - age, 1.47f, 1.09f, rnd() * 360, C_WHITE, 1.0f,
                              "MONEY_RAIN"});
        }
        return;
    }
    if (sp == bikes::Bomb) {
        bomb_t_ = 0;
        bomb_x_ = px_;
        bomb_y_ = py_;
        bomb_second_clear_ = false;
        shake_ = std::max(shake_, 0.05f);
        return;
    }
    flash_screen_ = 1;
    shake_ = 0.4f;
    kill_all_normal();
}

void RailGame::kill_all_normal() {
    for (EnemyRt &e : enemies_) {
        if (e.state != 2 || e.def->boss || e.def->miniboss || e.def->phase == 1) continue;
        for (UnitRt &u : e.units)
            if (u.alive) kill_unit(e, u, true);
    }
}

void RailGame::update_money(float dt) {
    if (money_t_ < 0) return;
    float t0 = money_t_;
    money_t_ += dt;
    // the collider covers the screen for the whole 1.5 s
    kill_all_normal();
    if (t0 < 1.0f && money_t_ >= 1.0f) {
        bullets_to_coins();
        volleys_.clear();
    }
    // 200 notes a second from above the screen, gravity 1, 1.47 s
    money_emit_ += dt * 200;
    while (money_emit_ >= 1) {
        money_emit_ -= 1;
        puffs_.push_back({-8.5f + rnd() * 17, 4.9f, 0, -0.67f / UNIT_SCALE, 1.47f, 1.47f, 1.09f, rnd() * 360, C_WHITE,
                          1.0f, "MONEY_RAIN"});
    }
    if (money_t_ >= 1.5f) money_t_ = -1;
}

// A full bar: one more charge.
void RailGame::special_gained() {
    while (special_ >= 1) {
        special_ -= 1;
        charges_++;
        ready_t_ = 3.0f;
        play("VoiceSpecialReady");
    }
}

void RailGame::update_specials(float dt) {
    glitch_lock_ = std::max(0.0f, glitch_lock_ - dt);
    update_waifu(dt);
    if (glitch_fx_t_ >= 0) {
        glitch_fx_t_ += dt;
        if (glitch_fx_t_ > 0.5f) glitch_fx_t_ = -1;
    }
    // SpecialGlitch: two speed-line emitters at the top corners shoot
    // SPEED_PARTICLE down (25 per second each, speed 43.1, 0.6 s, 25 degree cone)
    if (glitch_on_) {
        glitch_emit_ += dt * 25.21f;
        while (glitch_emit_ >= 1) {
            glitch_emit_ -= 1;
            for (float ex : {-6.41f, 6.46f}) {
                float a = (rnd() - 0.5f) * 25 * DEG;
                float v = 43.1f / UNIT_SCALE;
                puffs_.push_back({ex + (rnd() - 0.5f) * 1.6f, 3.62f, std::sin(a) * v, -std::cos(a) * v, 0.6f, 0.6f, 1.0f,
                                  -90, C_WHITE, 1.0f, "SPEED_PARTICLE"});
            }
        }
    }
    ready_t_ = std::max(0.0f, ready_t_ - dt);
    for (int k = 0; k < 2; k++) {
        bool &on = k == 0 ? slow_on_ : glitch_on_;
        if (!on) continue;
        // slow motion empties the bar in 5 game seconds (10 real), the glitch in 10
        special_ -= (k == 0 ? 0.2f : 0.1f) * dt;
        if (special_ > 0) continue;
        if (charges_ > 0) {
            charges_--;
            special_ += 1;
            if (k == 0) play("SpecialSlowUse");
        } else {
            special_ = 0;
            on = false;
            if (k == 1) {
                glitch_lock_ = 1.0f;
                glitch_fx_t_ = 0;
            }
        }
    }
}

void RailGame::update_balls(float dt) {
    const float v = 30.0f / UNIT_SCALE;
    for (size_t i = 0; i < balls_.size();) {
        Ball &b = balls_[i];
        b.age += dt;
        b.x += b.vx * dt;
        b.y += b.vy * dt;
        // ObjectPingPong: at a screen wall a new random direction of -70..70
        // degrees (not -30..30) away from it; no more bounces after 6
        if (b.bounces < 6) {
            int wall = 0;
            if (b.x < -7.9f && b.vx < 0) wall = 1;
            if (b.x > 7.9f && b.vx > 0) wall = 2;
            if (b.y < -4.4f && b.vy < 0) wall = 3;
            if (b.y > 4.4f && b.vy > 0) wall = 4;
            if (wall) {
                float ang;
                do {
                    ang = -70 + rnd() * 140;
                } while (std::fabs(ang) < 30);
                b.vx = std::sin(ang * DEG) * v;
                b.vy = std::cos(ang * DEG) * v;
                if (wall == 1) b.vx = std::fabs(b.vx);
                if (wall == 2) b.vx = -std::fabs(b.vx);
                if (wall == 3) b.vy = std::fabs(b.vy);
                if (wall == 4) b.vy = -std::fabs(b.vy);
                b.bounces++;
            }
        }
        // 10000 to every enemy part it flies into (box 2 x 2), it stays
        constexpr float kHalf = 1.0f / UNIT_SCALE;
        for (EnemyRt &e : enemies_) {
            if (e.state != 2) continue;
            for (size_t u = 0; u < e.units.size(); u++) {
                UnitRt &r = e.units[u];
                if (!r.alive) continue;
                bool known = false;
                for (int k = 0; k < b.nseen; k++) known = known || b.seen[k] == &r;
                if (known) continue;
                float ux, uy;
                unit_local(e, r, ux, uy);
                const UnitDef &d = e.tmpl->units[u];
                if (std::fabs(ux + d.col.cx - b.x) * 2 > d.col.w + kHalf * 2 ||
                    std::fabs(uy + d.col.cy - b.y) * 2 > d.col.h + kHalf * 2)
                    continue;
                if (b.nseen < 48) b.seen[b.nseen++] = &r;
                r.hp -= BALL_DAMAGE;
                r.flash = 0.08f;
                if (r.hp <= 0) kill_unit(e, r, true);
            }
        }
        // 50 HP to every garment it flies into
        int id = hit_clothes(b.x + cam_x_, b.y + cam_y_, b.cloth_hit, b.ncloth, 50);
        if (id >= 0 && b.ncloth < 8) b.cloth_hit[b.ncloth++] = id;
        // path points, newest first (one per frame, at most about 60 a second)
        if (b.ntrail < 2 || b.age - b.trail_t[1] > 0.016f) {
            for (int k = std::min(b.ntrail, Ball::kTrail - 1); k > 0; k--) {
                b.trail_x[k] = b.trail_x[k - 1];
                b.trail_y[k] = b.trail_y[k - 1];
                b.trail_t[k] = b.trail_t[k - 1];
            }
            b.ntrail = std::min<int>(Ball::kTrail, b.ntrail + 1);
        }
        b.trail_x[0] = b.x;
        b.trail_y[0] = b.y;
        b.trail_t[0] = b.age;
        bool gone = b.age > 5 || std::fabs(b.x) > 10 || std::fabs(b.y) > 6;
        if (gone) {
            balls_[i] = balls_.back();
            balls_.pop_back();
        } else {
            i++;
        }
    }
}

void RailGame::update_puffs(float dt) {
    for (size_t i = 0; i < puffs_.size();) {
        Puff &p = puffs_[i];
        p.life -= dt;
        if (p.sprite[0] == 'M') p.vy -= 9.81f / UNIT_SCALE * dt;  // the money falls (gravity 1)
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        if (p.life <= 0) {
            puffs_[i] = puffs_.back();
            puffs_.pop_back();
        } else {
            i++;
        }
    }
    if (puffs_.size() > 700) puffs_.erase(puffs_.begin(), puffs_.begin() + (puffs_.size() - 700));
}

void RailGame::draw_puffs() {
    for (const Puff &p : puffs_) {
        float k = p.life / p.max_life;
        const Texture *t = tex(p.sprite);
        if (!t) continue;
        float w = p.size * PX, h = w;
        if (p.sprite[0] == 'e') w = h = p.size * PX * (0.3f + 0.7f * k);  // the ball's fire shrinks
        if (t->w > 0 && t->h > 0) h = w * t->h / t->w;
        sprite(p.sprite, sx(p.x), sy(p.y), w, h, p.rot, with_alpha(p.color, p.alpha * k), false, false);
    }
}

// PlayerSpecialWaifu (clip PlayerSpecialHentai_Idle, 9.97 s): six letters fly
// across the screen one after the other, blinking, each with a trail of its
// own picture. While its collider is on, a letter blows up every normal
// enemy it touches (tag PlayerBomb). At 8.03 s ClearEnemiesAndBullets (white
// flash, shake, enemy bullets gone), from 8 s the heart ring of the bomb.
namespace {
struct Key {
    float t, v;
};
struct LetterDef {
    const char *sprite;
    std::vector<Key> x, y;
    float on0, on1, hit0, hit1;
};
const LetterDef kLetters[6] = {
    {"PW", {{0, 9.04f}, {4, -9.04f}}, {{0, 5.31f}, {4, -5.31f}}, 0, 4, 1.033f, 3.1f},                       // H
    {"PA", {{0, 0}, {1, -9.04f}, {5, 9.04f}}, {{0, 7.73f}, {1, 5.31f}, {5, -5.31f}}, 1, 5, 1.8f, 4.467f},     // E
    {"PI", {{0, 0}, {1.967f, -9.4f}, {5.967f, 9.4f}}, {{0, 7.73f}, {1.967f, 0}}, 1.967f, 5.967f, 2.767f, 5.167f},  // N
    {"PF", {{0, 0}, {3, -8.9f}, {7, 8.9f}}, {{0, 7.73f}, {3, -5.5f}, {7, 5.5f}}, 3, 7, 3.933f, 5.8f},        // T
    {"PU", {{0, 0}, {4.733f, 9.5f}, {8.733f, -9.5f}}, {{0, 7.73f}, {4.733f, 0}}, 4.733f, 8.733f, 5.167f, 8.267f},  // I
    {"PH", {{0, 0}}, {{0, 7.73f}, {5.967f, -5.48f}, {9.967f, 5.48f}}, 5.967f, 8.067f, 6.933f, 8.767f},     // A
};
constexpr float kWaifuTime = 9.967f;

float curve(const std::vector<Key> &k, float t) {
    if (t <= k.front().t) return k.front().v;
    for (size_t i = 0; i + 1 < k.size(); i++)
        if (t <= k[i + 1].t) return k[i].v + (k[i + 1].v - k[i].v) * (t - k[i].t) / (k[i + 1].t - k[i].t);
    return k.back().v;
}
}  // namespace

void RailGame::update_waifu(float dt) {
    if (waifu_t_ < 0) return;
    float t0 = waifu_t_;
    waifu_t_ += dt;
    float t = waifu_t_;
    for (const LetterDef &l : kLetters) {
        if (t < l.on0 || t >= l.on1) continue;
        float x = curve(l.x, t), y = curve(l.y, t);
        // trail: its own picture, 20 per second, 0.4 s, size 1.7
        int n = static_cast<int>(t * 20) - static_cast<int>(std::max(t0, l.on0) * 20);
        for (int k = 0; k < n; k++)
            puffs_.push_back({x, y, 0, 0, 0.4f, 0.4f, 1.7f, 0, C_WHITE, 1.0f, l.sprite});
        if (t < l.hit0 || t >= l.hit1) continue;
        constexpr float kHalf = 1.0f;  // box 1 x 1 at scale 2
        for (EnemyRt &e : enemies_) {
            if (e.state != 2 || e.def->boss || e.def->miniboss || e.def->phase == 1) continue;
            for (size_t u = 0; u < e.units.size(); u++) {
                UnitRt &r = e.units[u];
                if (!r.alive) continue;
                float ux, uy;
                unit_local(e, r, ux, uy);
                const UnitDef &d = e.tmpl->units[u];
                if (std::fabs(ux + d.col.cx - x) * 2 > d.col.w + kHalf * 2 ||
                    std::fabs(uy + d.col.cy - y) * 2 > d.col.h + kHalf * 2)
                    continue;
                kill_unit(e, r, true);
            }
        }
    }
    if (!waifu_ring_ && t >= 8.0f) {
        waifu_ring_ = true;
        bomb_t_ = 0;
        bomb_x_ = bomb_y_ = 0;
        bomb_hearts_ = true;
        bomb_second_clear_ = true;
    }
    if (!waifu_cleared_ && t >= 8.033f) {
        waifu_cleared_ = true;
        flash_screen_ = 1;
        shake_ = std::max(shake_, 0.4f);
        play("SpecialUse");
        bullets_to_coins();
        volleys_.clear();
    }
    if (t >= kWaifuTime) waifu_t_ = -1;
}

void RailGame::draw_waifu() {
    if (waifu_t_ < 0) return;
    float t = waifu_t_;
    // grey blink every 0.05 s: white -> 0.478 -> white
    float ph = std::fmod(t, 0.05f) / 0.05f;
    float g = 1 - 0.522f * (ph < 0.5f ? ph * 2 : 2 - ph * 2);
    int c = static_cast<int>(255 * g);
    for (const LetterDef &l : kLetters) {
        if (t < l.on0 || t >= l.on1) continue;
        float x = curve(l.x, t), y = curve(l.y, t);
        sprite(l.sprite, sx(x), sy(y), 3.0f * PX, 3.0f * PX, 0, RGBA8(c, c, c, 255));
    }
}

// Feedback_SlowBar: the small bar under the bike while slow motion or the
// speed glitch is on (BAR EMPTY_2 / BAR FILL 1, 1.12 x 0.1, filled from the left)
void RailGame::draw_special_bar() {
    if (!(slow_on_ || glitch_on_) || !player_visible_ || dead_timer_ > 0) return;
    float w = 1.12f * PX, h = 0.1f * PX;
    float x = sx(px_ + 0.019f), y = sy(py_ - 1.084f);
    float k = std::max(0.0f, std::min(1.0f, special_));
    if (tex("BAR_EMPTY_2")) {
        sprite("BAR_EMPTY_2", x, y, w, h, 0, C_WHITE);
    } else {
        draw::rect(x - w / 2, y - h / 2, w, h, RGBA8(40, 40, 40, 200));
    }
    if (k <= 0) return;
    float fw = w * k;
    if (tex("BAR_FILL_1")) {
        sprite("BAR_FILL_1", x - w / 2 + fw / 2, y, fw, h, 0, C_WHITE);
    } else {
        draw::rect(x - w / 2, y - h / 2, fw, h, RGBA8(255, 220, 0, 255));
    }
}

void RailGame::update_shots(float dt) {
    for (size_t i = 0; i < shots_.size();) {
        Shot &s = shots_[i];
        s.age += dt;
        if (s.kind == 2 && s.age > 0.08f) {
            // magnetic: a circle (radius 3) around the shot, live from 0.08 s.
            // Every enemy that comes into it pushes the shot towards its side
            // for 0.3 s (+0.03 of its x direction per 50 Hz step); the shot
            // then flies on at that slant, it does not follow the enemy.
            constexpr float kRadius = 3.0f / UNIT_SCALE;
            const float kAccel = 0.03f * 50.0f * s.vy;  // x direction grows, the speed is the forward one
            for (EnemyRt &e : enemies_) {
                if (e.state != 2) continue;
                for (UnitRt &r : e.units) {
                    float ux, uy;
                    if (!r.alive || !unit_local(e, r, ux, uy)) continue;
                    float dx = ux - s.x, dy = uy - s.y;
                    if (dx * dx + dy * dy > kRadius * kRadius) continue;
                    bool known = false;
                    for (int k = 0; k < s.nseen; k++) known = known || s.seen[k] == &r;
                    if (known || s.nseen >= 8) continue;
                    s.seen[s.nseen++] = &r;
                    for (int k = 0; k < 4; k++)
                        if (s.push_t[k] <= 0) {
                            s.push_t[k] = 0.3f;
                            s.push_dir[k] = dx > 0 ? 1.0f : -1.0f;
                            break;
                        }
                }
            }
            for (int k = 0; k < 4; k++) {
                if (s.push_t[k] <= 0) continue;
                float step = std::min(dt, s.push_t[k]);
                s.vx += s.push_dir[k] * kAccel * step;
                s.push_t[k] -= dt;
            }
        }
        s.x += s.vx * dt;
        s.y += s.vy * dt;
        bool gone = s.y > 5.5f || std::fabs(s.x) > 9;
        // a beam of the spread shot that a garment has used up
        if (s.cone >= 0 && !(cones_[s.cone].beams & (1u << s.beam))) gone = true;
        float reach = s.kind == 1 ? 0.15f * std::min(4.0f, 1 + s.age * 7) : 0.2f;
        // SPEED GLITCH sets the main shot (PlayerBullet) to 2000
        int damage = glitch_on_ && s.kind == 0 ? 2000 : kShotDamage[s.kind];
        // enemies first (they fly above the girl)
        for (size_t k = 0; !gone && k < enemies_.size(); k++) {
            EnemyRt &e = enemies_[k];
            if (e.state != 2) continue;
            bool hit = false;
            for (size_t u = 0; u < e.units.size(); u++) {
                UnitRt &r = e.units[u];
                if (!r.alive || &r == s.last_hit) continue;
                float ux, uy;
                if (!unit_local(e, r, ux, uy)) continue;
                const UnitDef &d = e.tmpl->units[u];
                Box b{ux + d.col.cx, uy + d.col.cy, d.col.w, d.col.h, true};
                if (!b.contains(s.x, s.y, reach)) continue;
                r.hp -= damage;
                r.flash = 0.08f;
                if (s.kind == 2) {
                    s.last_hit = &r;  // flies on
                } else {
                    gone = true;
                }
                if (r.hp <= 0) kill_unit(e, r, true);
                hit = true;
                break;
            }
            if (hit) break;
        }
        // BulletPlayerController: the box of the whole shot, not its middle,
        // touches the clothes. Every garment it flies into takes one hit and
        // uses up one beam (several garments in one frame: several beams); the
        // rest flies on, without beams the shot is gone.
        auto cloth_spark = [&](float x, float y) {
            for (int k = 0; k < 3; k++) explode(x, y, 0.5f, RGBA8(255, 225, 110, 255));
        };
        if (!gone && s.cone >= 0) {
            Cone &c = cones_[s.cone];
            const unsigned bit = 1u << s.beam;
            if ((c.beams & (~c.beams + 1)) == bit) {  // the leftmost beam left tests for all five
                // BoxCollider2D 0.98 x 0.48 at (0, 0.36), growing with the group
                const float k = 1 + s.age * 7;
                const bikes::SpreadBeam &b = bikes::spread(s.beam);
                const float x = s.x - b.x * k, y = s.y - b.y * k + 0.36f * k;
                while (c.beams) {
                    int id = hit_clothes(x + cam_x_, y + cam_y_, c.cloth_hit, c.ncloth, kClothDamage[s.kind], 0.49f * k, 0.24f * k);
                    if (id < 0) break;
                    if (c.ncloth < 6) c.cloth_hit[c.ncloth++] = id;  // five beams: never full
                    unsigned last = 16;
                    while (!(c.beams & last)) last >>= 1;
                    c.beams &= ~last;
                    cloth_spark(x, y);
                }
                if (!(c.beams & bit)) gone = true;
            }
        } else if (!gone) {
            // BoxCollider2D 1.13 x 0.75 at (0, -0.06), focus and magnetic
            while (s.beams > 0) {
                int id = hit_clothes(s.x + cam_x_, s.y - 0.06f + cam_y_, s.cloth_hit, s.ncloth, kClothDamage[s.kind], 0.565f, 0.375f);
                if (id < 0) break;
                if (s.ncloth < 6) s.cloth_hit[s.ncloth++] = id;  // three beams: never full
                s.beams--;
                cloth_spark(s.x, s.y);
            }
            if (s.beams <= 0) gone = true;
        }
        if (gone && s.cone >= 0) cones_[s.cone].beams &= ~(1u << s.beam);
        if (gone) {
            shots_[i] = shots_.back();
            shots_.pop_back();
        } else {
            i++;
        }
    }
}

bool RailGame::deps_done(const GroupDef &g) const {
    for (int d : g.depends)
        if (d >= 0 && d < static_cast<int>(groups_.size()) && groups_[d].alive) return false;
    return true;
}

bool RailGame::piece_open(const GroupDef &g, const PieceDef &p) const {
    if (!groups_[g.id].alive || !pieces_[p.id].alive || !p.col.valid) return false;
    if (g.under && phase_ != Boss && phase_ != BossDead) return false;
    return deps_done(g);
}

bool RailGame::group_open(const GroupDef &g) const {
    if (!groups_[g.id].alive || !g.col.valid) return false;
    if (g.under && phase_ != Boss && phase_ != BossDead) return false;
    for (const PieceDef &p : g.pieces)
        if (pieces_[p.id].alive) return false;
    return deps_done(g);
}

int RailGame::hit_clothes(float x, float y, int skip, int damage) {
    // the old meaning of skip: that garment, when it is the first, is not hit again
    for (const GroupDef &g : st_->groups) {
        for (const PieceDef &p : g.pieces)
            if (piece_open(g, p) && p.col.contains(x, y)) return p.id == skip ? skip : hit_clothes(x, y, nullptr, 0, damage);
        if (group_open(g) && g.col.contains(x, y))
            return 100000 + g.id == skip ? skip : hit_clothes(x, y, nullptr, 0, damage);
    }
    return -1;
}

int RailGame::hit_clothes(float x, float y, const int *skip, int nskip, int damage, float hw, float hh) {
    if (damage <= 0) damage = CLOTH_DAMAGE;
    const Box shot{x, y, hw * 2, hh * 2, true};
    auto skipped = [&](int id) {
        for (int k = 0; k < nskip; k++)
            if (skip[k] == id) return true;
        return false;
    };
    for (const GroupDef &g : st_->groups) {
        for (const PieceDef &p : g.pieces) {
            if (!piece_open(g, p) || !p.col.overlaps(shot)) continue;
            if (skipped(p.id)) continue;
            PartRt &r = pieces_[p.id];
            r.hp -= damage;
            r.seen = true;
            r.shake = 0.1f;
            r.flash = 0.04f;
            groups_[g.id].flash = 0.04f;
            if (r.hp <= 0) {
                r.alive = false;
                if (!p.skirt_to_disable.empty()) hidden_paths_.insert(p.skirt_to_disable);
                cloth_burst(x - cam_x_, y - cam_y_, false);
                play("SmallExplosion", 0.5f);
            }
            return p.id;
        }
        if (group_open(g) && g.col.overlaps(shot)) {
            if (skipped(100000 + g.id)) continue;
            PartRt &r = groups_[g.id];
            r.hp -= damage;
            r.seen = true;
            r.shake = 0.1f;
            r.flash = 0.04f;
            if (r.hp <= 0) {
                r.alive = false;
                play("RandomOnCrashClotch" + std::to_string(1 + static_cast<int>(rnd() * 10) % 10));
                play("ClothDestroy");
                bullets_to_coins();
                score_ += static_cast<int>(10000 * diff_.points);
                cloth_burst(x - cam_x_, y - cam_y_, true);
                shake_ = 0.25f;
                if (diff_.name == "Gentleman" && g.date_over_on_gentleman) {
                    lives_ = 0;
                    player_visible_ = false;
                    dead_timer_ = 1.5f;
                }
            }
            return 100000 + g.id;
        }
    }
    return -1;
}

bool RailGame::unit_local(const EnemyRt &e, const UnitRt &u, float &x, float &y) const {
    if (e.follow) {
        x = u.x;
        y = u.y;
    } else {
        x = e.def->cx + u.x - cam_x_;
        y = e.def->cy + u.y - cam_y_;
    }
    return true;
}

void RailGame::start_enemy(EnemyRt &e) {
    e.state = 2;
    e.age = 0;
    e.chain = 0;
    e.clip = nullptr;
    if (!e.tmpl->chain.empty()) play_clip(e, e.tmpl->chain[0]);
}

void RailGame::play_clip(EnemyRt &e, const std::string &name) {
    e.clip = data_.clip(name);
    e.t = 0;
    e.next_event = 0;
    if (!e.clip) log_printf("animation clip %s missing", name.c_str());
}

void RailGame::update_enemies(float dt) {
    for (size_t i = 0; i < enemies_.size(); i++) {
        EnemyRt &e = enemies_[i];
        if (e.state == 0) {
            if (e.def->phase != 0 || phase_ != Level) continue;
            if (!e.def->trigger.contains(cam_x_, cam_y_, CAMERA_TRIGGER)) continue;
            e.state = 1;
            e.delay = e.def->delay;
        }
        if (e.state == 1) {
            e.delay -= dt;
            if (e.delay > 0) continue;
            start_enemy(e);
        }
        if (e.state != 2) continue;
        e.age += dt;
        for (UnitRt &u : e.units) u.flash = std::max(0.0f, u.flash - dt);
        if (e.goaway >= 0) {
            // "GoAway": the miniboss leaves upwards and is switched off after 10 s.
            e.goaway += dt;
            for (UnitRt &u : e.units) u.y += std::min(8.0f, 1.0f + e.goaway * 3) * dt;
            if (e.goaway > 10) e.state = 3;
        } else if (e.clip) {
            e.t += dt;
            while (e.next_event < e.clip->events.size() && e.clip->events[e.next_event].t <= e.t) {
                const ClipEvent ev = e.clip->events[e.next_event++];
                enemy_event(static_cast<int>(i), ev);
                if (e.state != 2) break;
            }
            if (e.state != 2) continue;
            if (e.t >= e.clip->length) {
                if (e.chain + 1 < e.tmpl->chain.size()) {
                    e.chain++;
                    play_clip(e, e.tmpl->chain[e.chain]);
                } else if (e.clip->loop || e.tmpl->chain_loops) {
                    e.t = std::fmod(e.t, e.clip->length);
                    e.next_event = 0;
                } else {
                    e.t = e.clip->length;
                }
            }
            if (e.clip) {
                for (size_t u = 0; u < e.units.size(); u++) {
                    const UnitDef &d = e.tmpl->units[u];
                    UnitRt &r = e.units[u];
                    auto it = e.clip->tracks.find(d.path);
                    if (it != e.clip->tracks.end()) {
                        if (!it->second.x.empty()) r.x = it->second.x.eval(e.t);
                        if (!it->second.y.empty()) r.y = it->second.y.eval(e.t);
                    }
                    for (const auto &kv : e.clip->tracks) {
                        if (kv.second.sprites.empty()) continue;
                        if (kv.first != d.path && !starts_with(kv.first, d.path + "/")) continue;
                        for (const auto &k : kv.second.sprites)
                            if (k.first <= e.t && !k.second.empty()) r.sprite = k.second;
                    }
                }
            }
        }
        // Safety net for enemies whose script would have removed them.
        bool any = false;
        for (UnitRt &u : e.units) {
            if (!u.alive) continue;
            float x, y;
            unit_local(e, u, x, y);
            bool far = std::fabs(x) > 14 || std::fabs(y) > 10;
            if (!(far && e.age > 3)) any = true;
        }
        if (!any || (e.age > 60 && e.def->phase == 0 && !e.def->miniboss)) e.state = 3;
    }

    for (size_t i = 0; i < volleys_.size();) {
        Volley &v = volleys_[i];
        v.timer -= dt;
        if (v.timer <= 0) {
            EnemyRt &e = enemies_[v.enemy];
            const AttackDef &atk = e.tmpl->attacks[v.attack];
            v.left--;
            v.timer = atk.interval;
            if (e.state == 2) {
                for (size_t u = 0; u < e.units.size(); u++) {
                    if (e.tmpl->units[u].path != atk.unit || !e.units[u].alive) continue;
                    float ux, uy;
                    unit_local(e, e.units[u], ux, uy);
                    float ox = ux + atk.ox, oy = uy + atk.oy;
                    float base = atk.aimed ? std::atan2(py_ - oy, px_ - ox) : -90 * DEG;
                    // BulletMovement: red starts at 6 and slows to 3, blue flies at 3 (5 when
                    // fast); every bullet that is not a "fast" one moves at half that speed.
                    float sp = (atk.red ? 6.0f : (atk.fast ? 5.0f : 3.0f)) * (atk.fast ? 1.0f : 0.5f);
                    for (int n = 0; n < atk.count; n++) {
                        float ang = base + (n - (atk.count - 1) / 2.0f) * atk.off_angle * DEG;
                        bullets_.push_back({ox, oy, std::cos(ang), std::sin(ang), sp, atk.red ? sp * 0.5f : sp, atk.red, 0});
                    }
                }
            }
            if (v.left <= 0 || e.state != 2) {
                volleys_[i] = volleys_.back();
                volleys_.pop_back();
                continue;
            }
        }
        i++;
    }
}

void RailGame::enemy_event(int index, const ClipEvent &ev) {
    EnemyRt &e = enemies_[index];
    const std::string &fn = ev.fn;
    if (fn == "DisableThis") {
        e.state = 3;
    } else if (fn == "NextAnim") {
        if (e.chain + 1 < e.tmpl->chain.size()) e.chain++;
        play_clip(e, e.tmpl->chain[e.chain]);
    } else if (fn == "SetAI") {
        // Spikes pick one of their flight patterns in script and fire once.
        play_clip(e, kSpikeAI[static_cast<int>(rnd() * 5) % 5]);
        for (size_t a = 0; a < e.tmpl->attacks.size(); a++) fire(index, static_cast<int>(a));
    } else if (fn == "CallShoot") {
        int n = static_cast<int>(e.tmpl->attacks.size());
        if (ev.ival >= 0 && ev.ival < n) {
            fire(index, ev.ival);
        } else {
            for (int a = 0; a < n; a++) fire(index, a);
        }
    } else if (fn == "CallEnemyAtack" || fn == "CallShootAll" || fn == "CallMainShoot") {
        for (size_t a = 0; a < e.tmpl->attacks.size(); a++) fire(index, static_cast<int>(a));
    } else if (fn == "SetAudioEffect" && !ev.sval.empty()) {
        play(ev.sval);
    }
}

void RailGame::fire(int enemy, int attack) {
    if (phase_ != Level && phase_ != Boss) return;
    const AttackDef &a = enemies_[enemy].tmpl->attacks[attack];
    volleys_.push_back({enemy, attack, a.volley ? a.volley_count : 1, 0});
}

void RailGame::kill_unit(EnemyRt &e, UnitRt &u, bool give_coins) {
    u.alive = false;
    float x, y;
    unit_local(e, u, x, y);
    bool big = e.def->boss || e.def->miniboss || e.def->phase == 1;
    burst(x, y, big);
    for (int n = 0; n < (big ? 20 : 6); n++) explode(x, y, big ? 3.0f : 1.0f, RGBA8(255, 180, 80, 255));
    play(big ? "BigExplosion" : "SmallExplosion", big ? 1.0f : 0.6f);
    shake_ = std::max(shake_, big ? 0.6f : 0.1f);
    const UnitDef &d = e.tmpl->units[&u - &e.units[0]];
    if (give_coins) {
        int coins = std::max(1, std::min(25, d.score / 1000));
        for (int n = 0; n < coins; n++) {
            float ang = rnd() * 6.2832f, sp = 1.5f + rnd() * 3;
            coins_.push_back({x, y, std::cos(ang) * sp, std::sin(ang) * sp, 0});
        }
    }
    bool all_dead = true;
    for (const UnitRt &r : e.units) all_dead = all_dead && !r.alive;
    if (all_dead) e.state = 3;
    if (all_dead && phase_ == Boss && boss_enemy_ >= 0 && &e == &enemies_[boss_enemy_]) {
        // other boss-phase enemies go down with it
        for (EnemyRt &o : enemies_)
            if (o.state == 2) o.state = 3;
        flash_screen_ = 1;
        enter(BossDead);
    }
}

void RailGame::bullets_to_coins() {
    for (const Bullet &b : bullets_) coins_.push_back({b.x, b.y, 0, 0.5f, 0.3f});
    bullets_.clear();
}

void RailGame::update_bullets(float dt) {
    bool can_hit = player_visible_ && dead_timer_ <= 0 && invuln_ <= 0 && phase_ != BossDead;
    for (size_t i = 0; i < bullets_.size();) {
        Bullet &b = bullets_[i];
        b.age += dt;
        if (b.red && b.speed > b.min_speed) b.speed = std::max(b.min_speed, b.speed / std::pow(1.05f, dt * 60));
        b.x += b.vx * b.speed * dt;
        b.y += b.vy * b.speed * dt;
        bool gone = std::fabs(b.x) > 9 || std::fabs(b.y) > 5.5f;
        if (!gone && can_hit) {
            float dx = b.x - px_, dy = b.y - py_;
            float r = PLAYER_RADIUS + BULLET_RADIUS;
            if (dx * dx + dy * dy < r * r) {
                gone = true;
                hurt_player();
                can_hit = false;
            }
        }
        if (gone) {
            bullets_[i] = bullets_.back();
            bullets_.pop_back();
        } else {
            i++;
        }
    }
    // touching an enemy also costs a life
    if (can_hit) {
        for (EnemyRt &e : enemies_) {
            if (e.state != 2) continue;
            for (size_t u = 0; u < e.units.size(); u++) {
                if (!e.units[u].alive) continue;
                float ux, uy;
                unit_local(e, e.units[u], ux, uy);
                const UnitDef &d = e.tmpl->units[u];
                Box b{ux + d.col.cx, uy + d.col.cy, d.col.w * 0.7f, d.col.h * 0.7f, true};
                if (b.contains(px_, py_)) {
                    hurt_player();
                    return;
                }
            }
        }
    }
}

void RailGame::hurt_player() {
    // PlayerAssistent: every helper is thrown off and can be caught again.
    for (Helper &h : helpers_)
        if (h.as) eject_helper(h);
    lives_--;
    player_visible_ = false;
    dead_timer_ = 2.0f;
    for (int n = 0; n < 40; n++) explode(px_, py_, 2.0f, RGBA8(120, 200, 255, 255));
    play("OnPlayerDeath");
    play("BigExplosion", 0.7f);
    shake_ = 0.5f;
    if (lives_ <= 0) dead_timer_ = 2.5f;
}

void RailGame::update_coins(float dt) {
    for (size_t i = 0; i < coins_.size();) {
        Coin &c = coins_[i];
        c.age += dt;
        if (c.age < 0.5f || !player_visible_) {
            c.vx *= std::pow(0.1f, dt);
            c.vy *= std::pow(0.1f, dt);
            c.vy -= 0.5f * dt;
        } else {
            float dx = px_ - c.x, dy = py_ - c.y;
            float d = std::sqrt(dx * dx + dy * dy) + 0.001f;
            float sp = std::min(25.0f, 6 + (c.age - 0.5f) * 30);
            c.vx = dx / d * sp;
            c.vy = dy / d * sp;
        }
        c.x += c.vx * dt;
        c.y += c.vy * dt;
        float dx = px_ - c.x, dy = py_ - c.y;
        bool got = player_visible_ && dx * dx + dy * dy < 0.36f;
        if (got) {
            score_ += static_cast<int>(1000 * diff_.points);
            if (point_texts_.size() < 10) point_texts_.push_back({c.x, c.y, 0, static_cast<int>(1000 * diff_.points)});
            special_ += diff_.name == "Hard" ? 0.012f : 0.008f;
            special_gained();
            play("StarPickup", 0.4f);
        }
        if (got || c.age > 5) {
            coins_[i] = coins_.back();
            coins_.pop_back();
        } else {
            i++;
        }
    }
}

// ExplosionBurstHD: four explosions of the 8-frame sheet 0.03 s apart, a
// little apart from each other, and one short flash; minibosses get five
// at fixed offsets on top.
void RailGame::burst(float x, float y, bool miniboss) {
    if (booms_.size() > 160) return;
    const float k = 0.745f;  // prefab scale
    auto one = [&](float ox, float oy, float delay) {
        float a = rnd() * 6.2832f, r = rnd() * 0.69f * k;
        float life = 0.3f + rnd() * 0.5f;
        booms_.push_back({0, x + ox + std::cos(a) * r, y + oy + std::sin(a) * r, std::cos(a) * 0.5f, std::sin(a) * 0.5f,
                          delay, 0, life, (1 + rnd() * 2) * k, 0, 0, 0});
    };
    for (int i = 0; i < 4; i++) one(0, 0, i * 0.03f);
    booms_.push_back({1, x, y, 0, 0, 0, 0, 0.15f, (5 + rnd() * 4) * k, 0, 0, 0});
    if (miniboss) {
        static const float kOff[5][2] = {{0, 0}, {-0.52f, 0.46f}, {-0.73f, -0.54f}, {0.56f, 0.6f}, {0.58f, -0.77f}};
        for (const auto &o : kOff) one(o[0], o[1], rnd() * 0.1f);
    }
}

// ParticleClotchDestroyed(Big): spinning "particles" pieces; the big one for
// a whole garment flies wider and falls down.
void RailGame::cloth_burst(float x, float y, bool big) {
    int n = big ? 8 : 1;
    for (int i = 0; i < n && booms_.size() < 200; i++) {
        float a = rnd() * 6.2832f, sp = big ? 5 + rnd() * 10 : 0.5f + rnd() * 0.87f;
        float r = rnd() * (big ? 9.38f : 2.18f) * 0.2f;
        booms_.push_back({2, x + std::cos(a) * r, y + std::sin(a) * r, std::cos(a) * sp * 0.3f, std::sin(a) * sp * 0.3f,
                          big ? rnd() * 0.3f : 0, 0, big ? 2.0f : 0.6f + rnd() * 0.4f, (1 + rnd() * 2) * 0.828f,
                          rnd() * 360, (0.79f + rnd() * 6.27f) * 57.3f * (rnd() < 0.5f ? -1 : 1), big ? 3.0f : 0});
    }
}

void RailGame::update_booms(float dt) {
    for (size_t i = 0; i < booms_.size();) {
        Boom &b = booms_[i];
        if (b.delay > 0) {
            b.delay -= dt;
            i++;
            continue;
        }
        b.age += dt;
        b.x += b.vx * dt;
        b.y += b.vy * dt;
        b.vy -= b.gravity * dt;
        b.rot += b.spin * dt;
        if (b.age >= b.life) {
            booms_[i] = booms_.back();
            booms_.pop_back();
        } else {
            i++;
        }
    }
}

void RailGame::draw_booms() {
    const Texture *sheet = tex("Explosion2"), *glow = tex("sprite_toonGlow_a");
    for (const Boom &b : booms_) {
        if (b.delay > 0) continue;
        float t = b.age / b.life;
        float x = sx(b.x), y = sy(b.y), size = b.size * PX;
        if (b.kind == 0) {
            if (!sheet) {
                vita2d_draw_fill_circle(x, y, size * 0.4f * (1 - t), RGBA8(255, 170, 60, 220));
                continue;
            }
            int f = std::min(7, static_cast<int>(t * 8));  // left to right, top to bottom
            float cw = sheet->w / 4.0f, ch = sheet->h / 2.0f;
            vita2d_draw_texture_tint_part_scale(sheet->tex, x - size / 2, y - size / 2, (f % 4) * cw, (f / 4) * ch, cw, ch,
                                                size / cw, size / ch, C_WHITE);
        } else if (b.kind == 1) {
            if (!glow) continue;
            float s = size * (0.09f + 0.91f * t);
            float a = t < 0.47f ? 0.5f : 0.5f * (1 - (t - 0.47f) / 0.53f);
            sprite("sprite_toonGlow_a", x, y, s, s, 0, with_alpha(C_WHITE, a), false, false);
        } else {
            float a = t > 0.7f ? (1 - t) / 0.3f : 1.0f;
            if (tex("particles")) {
                sprite("particles", x, y, size, size, b.rot, with_alpha(C_WHITE, a), false, false);
            } else {
                draw::rect(x - size / 6, y - size / 6, size / 3, size / 3, with_alpha(RGBA8(255, 220, 235, 255), a));
            }
        }
    }
}

void RailGame::explode(float x, float y, float size, unsigned color) {
    if (sparks_.size() >= 400) return;
    float ang = rnd() * 6.2832f, sp = (0.5f + rnd()) * size * 2.5f;
    float life = 0.25f + rnd() * 0.45f;
    sparks_.push_back({x, y, std::cos(ang) * sp, std::sin(ang) * sp, life, life, color, 3 + rnd() * 5 * size});
}

void RailGame::update_sparks(float dt) {
    for (size_t i = 0; i < sparks_.size();) {
        Spark &s = sparks_[i];
        s.life -= dt;
        s.x += s.vx * dt;
        s.y += s.vy * dt;
        if (s.life <= 0) {
            sparks_[i] = sparks_.back();
            sparks_.pop_back();
        } else {
            i++;
        }
    }
    for (std::vector<PartRt> *list : {&groups_, &pieces_}) {
        for (PartRt &p : *list) {
            p.flash = std::max(0.0f, p.flash - dt);
            p.shake = std::max(0.0f, p.shake - dt);
            if (p.seen) p.grow += (1 - p.grow) * std::min(1.0f, 8 * dt);
        }
    }
    for (size_t i = 0; i < point_texts_.size();) {
        point_texts_[i].age += dt;
        if (point_texts_[i].age > 2.5f) {
            point_texts_[i] = point_texts_.back();
            point_texts_.pop_back();
        } else {
            i++;
        }
    }
}

// ------------------------------------------------------ power-ups / helpers

void RailGame::update_items(float dt) {
    // EnemiesTriggerToStart with a boxItem: the box appears at a random x
    // at the camera's height and sinks slowly (Rigidbody2D, gravityScale 0.05).
    int want = phase_ == Boss ? 1 : (phase_ == Level ? 0 : -1);
    for (size_t i = 0; i < st_->powerups.size(); i++) {
        const PowerUpDef &d = st_->powerups[i];
        if (powerup_state_[i] != 0 || d.phase != want) continue;
        if (!d.trigger.contains(cam_x_, cam_y_, CAMERA_TRIGGER)) continue;
        powerup_state_[i] = 1;
        const GameData::Assistant *as = data_.assistant(d.type);
        if (!as) {
            log_printf("power-up %s: no helper of that type", d.type.c_str());
            continue;
        }
        Item it;
        it.as = as;
        it.sprite = d.sprite;
        it.x = -7 + rnd() * 11.5f;
        it.y = 0;
        it.w = d.w;
        it.h = d.h;
        it.cw = d.col_w;
        it.ch = d.col_h;
        items_.push_back(it);
    }
    pickup_lock_ = std::max(0.0f, pickup_lock_ - dt);
    pickup_timer_ = std::max(0.0f, pickup_timer_ - dt);
    bool can_take = player_visible_ && dead_timer_ <= 0 && phase_ != BossDead;
    for (size_t i = 0; i < items_.size();) {
        Item &it = items_[i];
        it.age += dt;
        it.vy -= ITEM_GRAVITY * dt;
        it.x += it.vx * dt;
        it.y += it.vy * dt;
        bool gone = it.y < -6 || std::fabs(it.x) > 10 || it.y > 7;
        bool full = helpers_[0].as && helpers_[1].as;
        if (!gone && can_take && !(full && pickup_lock_ > 0) && (!it.ejected || it.age > 0.6f) &&
            std::fabs(px_ - it.x) * 2 < it.cw + 0.3f && std::fabs(py_ - it.y) * 2 < it.ch + 0.3f) {
            // copy: add_helper may eject a helper into items_, which can move `it`
            const GameData::Assistant *as = it.as;
            std::string sprite = it.sprite;
            add_helper(as, sprite);
            gone = true;
        }
        if (gone) {
            items_[i] = std::move(items_.back());
            items_.pop_back();
        } else {
            i++;
        }
    }
}

void RailGame::add_helper(const GameData::Assistant *as, const std::string &sprite) {
    bool full = helpers_[0].as && helpers_[1].as;
    Helper &h = helpers_[socket_];
    if (h.as) eject_helper(h);
    socket_ = (socket_ + 1) % 2;
    h = Helper();
    h.as = as;
    h.sprite = sprite;
    h.fx = h.x = px_;
    h.fy = h.y = py_;
    if (full) pickup_lock_ = 1.1f;
    pickup_text_ = as->text;
    pickup_color_ = as->text_color;
    pickup_timer_ = 1.6f;
    play("GetPowerUp");
    if (!as->voice.empty()) play(as->voice);
    for (int n = 0; n < 16; n++) explode(px_, py_, 1.0f, RGBA8(120, 220, 255, 255));
}

void RailGame::eject_helper(Helper &h) {
    Item it;
    it.as = h.as;
    it.sprite = h.sprite;
    it.x = h.x;
    it.y = h.y;
    it.vx = (h.x >= px_ ? 1.0f : -1.0f) * (1.5f + rnd());
    it.vy = 1.0f + rnd();
    it.ejected = true;
    items_.push_back(it);
    h = Helper();
}

void RailGame::update_helpers(float dt, bool shooting) {
    for (int k = 0; k < 2; k++) {
        Helper &h = helpers_[k];
        if (!h.as) continue;
        // socket 0 sits right of the ship, socket 1 left; a new helper glides
        // in over 2 s (20 lerp steps of 0.1 s with a growing factor).
        float tx = px_ + (k == 0 ? 1.0f : -1.0f), ty = py_;
        h.slide += dt;
        if (h.slide < 2.0f) {
            float a = std::min(1.0f, h.slide * h.slide / 4.0f + h.slide * 0.25f);
            h.x = h.fx + (tx - h.fx) * a;
            h.y = h.fy + (ty - h.fy) * a;
        } else {
            h.x = tx;
            h.y = ty;
        }
        h.cd -= dt;
        h.retarget -= dt;
        if (h.as->fire_rate <= 0 || !shooting || h.cd > 0) continue;
        const GameData::Assistant &a = *h.as;
        float ang = 90 * DEG;
        if (a.name == "Laser") {
            // The laser picks a random enemy on screen and keeps it while it lives.
            auto valid = [&](int idx) {
                if (idx < 0 || idx >= static_cast<int>(enemies_.size()) || enemies_[idx].state != 2) return false;
                for (const UnitRt &u : enemies_[idx].units)
                    if (u.alive) return true;
                return false;
            };
            if (!valid(h.target)) {
                h.target = -1;
                if (h.retarget > 0) continue;
                std::vector<int> list;
                for (size_t i = 0; i < enemies_.size(); i++) {
                    if (!valid(static_cast<int>(i))) continue;
                    for (const UnitRt &u : enemies_[i].units) {
                        float ux, uy;
                        unit_local(enemies_[i], u, ux, uy);
                        if (u.alive && std::fabs(ux) < 8.5f && std::fabs(uy) < 5) {
                            list.push_back(static_cast<int>(i));
                            break;
                        }
                    }
                }
                if (list.empty()) {
                    h.retarget = 0.2f;
                    continue;
                }
                h.target = list[static_cast<int>(rnd() * list.size()) % list.size()];
            }
            const EnemyRt &e = enemies_[h.target];
            for (size_t u = 0; u < e.units.size(); u++) {
                if (!e.units[u].alive) continue;
                float ux, uy;
                unit_local(e, e.units[u], ux, uy);
                const UnitDef &d = e.tmpl->units[u];
                ang = std::atan2(uy + d.col.cy - h.y, ux + d.col.cx - h.x);
                break;
            }
        }
        h.cd = a.fire_rate;
        float sp = a.bullet_speed / UNIT_SCALE;
        helper_shots_.push_back({h.as, h.x, h.y, std::cos(ang) * sp, std::sin(ang) * sp, ang / DEG - 90});
        if (!a.shoot_sound.empty()) play(a.shoot_sound, 0.6f);
    }
}

bool RailGame::hit_enemy(float x, float y, float hw, float hh, int damage) {
    for (size_t k = 0; k < enemies_.size(); k++) {
        EnemyRt &e = enemies_[k];
        if (e.state != 2) continue;
        for (size_t u = 0; u < e.units.size(); u++) {
            UnitRt &r = e.units[u];
            if (!r.alive) continue;
            float ux, uy;
            unit_local(e, r, ux, uy);
            const UnitDef &d = e.tmpl->units[u];
            if (std::fabs(ux + d.col.cx - x) * 2 > d.col.w + hw * 2 || std::fabs(uy + d.col.cy - y) * 2 > d.col.h + hh * 2)
                continue;
            r.hp -= static_cast<int>(damage * damage_mult());
            r.flash = 0.08f;
            if (r.hp <= 0) kill_unit(e, r, true);
            return true;
        }
    }
    return false;
}

void RailGame::update_helper_shots(float dt) {
    for (size_t i = 0; i < helper_shots_.size();) {
        HelperShot &s = helper_shots_[i];
        s.x += s.vx * dt;
        s.y += s.vy * dt;
        const GameData::Assistant &a = *s.as;
        bool gone = std::fabs(s.x) > 10 || std::fabs(s.y) > 6.5f;
        if (!gone && hit_enemy(s.x, s.y, a.col_w / 2, a.col_h / 2, a.damage)) {
            gone = true;
            if (a.name == "Missile") {
                for (int n = 0; n < 30; n++) explode(s.x, s.y, 1.8f, RGBA8(255, 200, 90, 255));
                play("MissileExplosion", 0.8f);
                shake_ = std::max(shake_, 0.2f);
            }
        }
        if (!gone && a.hits_cloth && hit_clothes(s.x + cam_x_, s.y + cam_y_) >= 0) gone = true;
        if (gone) {
            helper_shots_[i] = helper_shots_.back();
            helper_shots_.pop_back();
        } else {
            i++;
        }
    }
}

void RailGame::spawn_minibosses() {
    if (phase_ != Level) return;
    // MiniBossActive: one random point of each group summons a random miniboss.
    for (size_t g = 0; g < spawn_point_.size(); g++) {
        if (spawn_point_[g] < 0) continue;
        const auto &pt = st_->miniboss_spawns[g].points[spawn_point_[g]];
        Box b{pt.first, pt.second, 0.5f, 0.5f, true};
        if (!b.contains(cam_x_, cam_y_, CAMERA_TRIGGER)) continue;
        spawn_point_[g] = -1;
        std::vector<const RailEnemyDef *> pool;
        for (const RailEnemyDef &d : st_->enemies)
            if (d.phase == 2 && d.miniboss) pool.push_back(&d);
        if (pool.empty()) continue;
        const RailEnemyDef *d = pool[static_cast<int>(rnd() * pool.size()) % pool.size()];
        EnemyRt e;
        e.def = d;
        e.tmpl = &st_->templates[d->tmpl];
        e.follow = true;
        for (const UnitDef &u : e.tmpl->units) {
            UnitRt r;
            r.hp = u.hp;
            r.x = u.ox;
            r.y = u.oy;
            r.sprite = u.sprite;
            e.units.push_back(r);
            total_enemy_score_ += u.score;
        }
        if (e.units.empty()) continue;
        enemies_.push_back(e);
        start_enemy(enemies_.back());
        log_printf("miniboss %s summoned", d->name.c_str());
    }
    // EnemiesTriggerToEnd: the current miniboss flies off.
    for (size_t k = 0; k < st_->miniboss_away.size(); k++) {
        if (away_done_[k] || !st_->miniboss_away[k].contains(cam_x_, cam_y_, CAMERA_TRIGGER)) continue;
        away_done_[k] = true;
        for (EnemyRt &e : enemies_)
            if (e.state == 2 && e.def->miniboss && e.def->phase != 1 && e.goaway < 0) e.goaway = 0;
    }
}

void RailGame::draw_items() {
    for (const Item &it : items_) {
        float x = sx(it.x), y = sy(it.y);
        // PowerUpColorClap: the box cycles its colour every 0.2 s.
        bool alt = std::fmod(it.age, 0.4f) < 0.2f;
        unsigned c = alt ? C_WHITE : it.as->text_color;
        if (it.ejected) c = with_alpha(c, std::fmod(it.age, 0.2f) < 0.1f ? 0.35f : 0.7f);
        sprite(it.sprite, x, y, it.w * PX, it.h * PX, 0, c);
        if (!tex(it.sprite)) draw::frame(x - it.w * PX / 2, y - it.h * PX / 2, it.w * PX, it.h * PX, c, 2);
    }
}

// -------------------------------------------------------------------- draw

float RailGame::sx(float lx) const {
    float shake = shake_ > 0 ? std::sin(time_ * 70) * shake_ * 8 : 0;
    return SCREEN_W / 2.0f + lx * PX + shake;
}

float RailGame::sy(float ly) const {
    float shake = shake_ > 0 ? std::cos(time_ * 53) * shake_ * 8 : 0;
    return SCREEN_H / 2.0f - ly * PX + shake;
}

// The original's "LOADING... PLEASE WAIT :)" while the stage's pictures are
// decoded; it pulses so that the Vita does not look frozen.
void RailGame::draw_loading() {
    draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(13, 13, 13, 255));
    const Texture *pic = tex("loading");
    float a = 0.75f + 0.25f * std::sin(loading_t_ * 4.0f);
    if (pic) {
        float w = pic->w * SCREEN_W / 1920.0f * 1.4f, h = pic->h * SCREEN_W / 1920.0f * 1.4f;
        draw::fit(pic, (SCREEN_W - w) / 2, (SCREEN_H - h) / 2, w, h, RGBA8(255, 255, 255, static_cast<int>(255 * a)));
    } else {
        draw::text(SCREEN_W / 2, SCREEN_H / 2, C_WHITE, 1.4f, "LOADING...", 1);
    }
    int total = assets_.requested_total(), done = assets_.requested_done();
    if (total > 0) {
        float f = static_cast<float>(done) / total;
        draw::rect(SCREEN_W / 2 - 150, SCREEN_H - 70, 300, 4, RGBA8(60, 60, 60, 255));
        draw::rect(SCREEN_W / 2 - 150, SCREEN_H - 70, 300 * f, 4, RGBA8(255, 60, 120, 255));
    }
}

void RailGame::draw() {
    if (!st_) return;
    if (loading_) {
        draw_loading();
        return;
    }
    const bool torn = scene_begin();
    draw_background();
    draw_girl();
    if (phase_ != Photo && phase_ != Results) {
        draw_reticles();
        draw_enemies();
        draw_booms();  // the original's shots and ship fly above the explosions
        draw_bullets();
        draw_player();
        draw_special_bar();
    } else {
        draw_booms();
    }
    draw_puffs();
    draw_waifu();
    draw_bomb();
    for (const Spark &s : sparks_) {
        float a = s.life / s.max_life;
        float r = s.size * a;
        draw::rect(sx(s.x) - r / 2, sy(s.y) - r / 2, r, r, with_alpha(s.color, a));
    }
    if (flash_screen_ > 0) draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(255, 255, 255, static_cast<int>(flash_screen_ * 160)));
    if (glitch_fx_t_ >= 0 && !torn) {
        // GlitchPowerUp / Exit without the scene texture: 0.5 s of scanline jitter and digital glitch,
        // strongest in the middle; here torn colour strips across the screen
        float k = 1 - std::fabs(glitch_fx_t_ / 0.25f - 1);
        unsigned seed = static_cast<unsigned>(glitch_fx_t_ * 60) * 2654435761u + 7;
        int strips = 2 + static_cast<int>(k * 8);
        for (int i = 0; i < strips; i++) {
            seed = seed * 1664525u + 1013904223u;
            float y = (seed >> 8) % SCREEN_H;
            seed = seed * 1664525u + 1013904223u;
            float h = 2 + (seed >> 8) % 14;
            float off = (static_cast<int>((seed >> 4) % 61) - 30) * k;
            unsigned c = i % 2 ? RGBA8(0, 255, 255, static_cast<int>(70 * k)) : RGBA8(255, 0, 160, static_cast<int>(70 * k));
            draw::rect(off, y, SCREEN_W, h, c);
        }
    }
    if (warn_ && warn_t_ >= 0) warn_ui_->draw(warn_root_, 0, 0);
    draw_hud();
    draw_overlay();
    if (torn) scene_end();
}

// From here on everything is drawn into scene_. False: straight to the
// screen as always.
bool RailGame::scene_begin() {
    if (!glitch_on_ && glitch_fx_t_ < 0) return false;
    if (!scene_ && !scene_failed_) {
        scene_ = vita2d_create_empty_texture_rendertarget(SCREEN_W, SCREEN_H, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
        scene_failed_ = !scene_;
        if (scene_) vita2d_texture_set_filters(scene_, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
        if (!scene_) log_printf("glitch: no memory for the scene texture");
    }
    if (!scene_) return false;
    // not vita2d_start_drawing: that would empty the vertex pool in mid-frame
    vita2d_end_drawing();
    vita2d_start_drawing_advanced(scene_, 0);
    draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 255));  // the last frame is still in it
    return true;
}

void RailGame::scene_end() {
    // blending left holes in the alpha channel: fill it (adds black, alpha 1)
    vita2d_set_blend_mode_add(1);
    draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 255));
    vita2d_set_blend_mode_add(0);
    vita2d_end_drawing();
    vita2d_start_drawing_advanced(nullptr, 0);

    // k: 0.5 s of torn lines when the glitch goes on or off, strongest in the middle
    const float k = glitch_fx_t_ >= 0 ? std::max(0.0f, 1 - std::fabs(glitch_fx_t_ / 0.25f - 1)) : 0;
    const float split = (glitch_on_ ? 2.5f + std::sin(time_ * 9) : 0) + 5 * k;
    const unsigned frame_seed = static_cast<unsigned>(time_ * 30) * 2654435761u + 7;
    auto next = [](unsigned &s) {
        s = s * 1664525u + 1013904223u;
        return ((s >> 8) & 0xFFFF) / 65535.0f;
    };
    // the whole picture a little wider, so that no edge stays empty
    auto layer = [&](float dx, unsigned tint) {
        if (k <= 0.02f) {
            vita2d_draw_texture_tint_scale(scene_, dx - split, 0, (SCREEN_W + 2 * split) / SCREEN_W, 1, tint);
            return;
        }
        constexpr int kLine = 4;
        const float reach = 26 * k;
        unsigned seed = frame_seed;  // the same lines for both colours
        for (int y = 0; y < SCREEN_H; y += kLine) {
            float off = (next(seed) * 2 - 1) * reach;
            vita2d_draw_texture_tint_part_scale(scene_, dx - split - reach + off, y, 0, y, SCREEN_W, kLine,
                                                (SCREEN_W + 2 * (split + reach)) / SCREEN_W, 1, tint);
        }
    };
    layer(-split, RGBA8(255, 0, 255, 255));
    vita2d_set_blend_mode_add(1);
    layer(split, RGBA8(0, 255, 0, 255));
    vita2d_set_blend_mode_add(0);
    if (k <= 0.02f) return;
    // digital glitch: black bars and bars of wrong colours
    unsigned seed = frame_seed ^ 0x5bd1e995u;
    const int bars = 3 + static_cast<int>(k * 7);
    for (int i = 0; i < bars; i++) {
        float x = next(seed) * SCREEN_W - 60, y = next(seed) * SCREEN_H, w = 14 + next(seed) * 130;
        static const unsigned kCol[] = {static_cast<unsigned>(RGBA8(0, 0, 0, 255)), static_cast<unsigned>(RGBA8(94, 122, 150, 220)),
                                        static_cast<unsigned>(RGBA8(0, 0, 0, 255)), static_cast<unsigned>(RGBA8(130, 20, 90, 200)),
                                        static_cast<unsigned>(RGBA8(30, 120, 60, 200))};
        draw::rect(x, y, w, 8, kCol[i % 5]);
    }
}

void RailGame::draw_background() {
    unsigned c = RGBA8(18, 10, 36, 255);
    const auto &g = st_->bg_gradient;
    if (!g.empty()) {
        float t = std::fmod(time_ / st_->bg_duration, 1.0f);
        c = g.front().second;
        for (size_t i = 0; i + 1 < g.size(); i++) {
            if (t >= g[i].first && t <= g[i + 1].first) {
                float span = g[i + 1].first - g[i].first;
                c = lerp_color(g[i].second, g[i + 1].second, span > 0 ? (t - g[i].first) / span : 0);
                break;
            }
        }
        if (t > g.back().first) c = g.back().second;
    }
    draw::rect(0, 0, SCREEN_W, SCREEN_H, c);
    // Star particles drifting past the camera ("Stars" layer).
    unsigned seed = 77;
    for (int i = 0; i < 90; i++) {
        seed = seed * 1664525u + 1013904223u;
        float x = (seed >> 8) % SCREEN_W;
        seed = seed * 1664525u + 1013904223u;
        float y0 = (seed >> 8) % SCREEN_H;
        float depth = 0.3f + ((seed >> 4) % 100) / 140.0f;
        float y = std::fmod(y0 + time_ * 40 * depth - cam_y_ * 8 * depth, static_cast<float>(SCREEN_H));
        if (y < 0) y += SCREEN_H;
        float xs = std::fmod(x - cam_x_ * 8 * depth, static_cast<float>(SCREEN_W));
        if (xs < 0) xs += SCREEN_W;
        draw::rect(xs, y, 2 * depth, 2 * depth + 3, RGBA8(255, 255, 255, static_cast<int>(100 * depth)));
    }
}

void RailGame::draw_girl() {
    bool skirt_frame = std::fmod(time_, 0.2f) < 0.1f;
    for (const DrawItem &d : st_->girl_draw) {
        if (d.group >= 0 && d.group < static_cast<int>(groups_.size()) && !groups_[d.group].alive) continue;
        if (d.piece >= 0 && d.piece < static_cast<int>(pieces_.size()) && !pieces_[d.piece].alive) continue;
        bool skirt = d.path.size() >= 9 && d.path.compare(d.path.size() - 9, 9, "SkirtAnim") == 0;
        if (skirt && (hidden_paths_.count(d.path) || !skirt_frame)) continue;
        sprite(d.sprite, wx(d.cx), wy(d.cy), d.w * PX, d.h * PX, d.rot, d.color, d.flip);
    }
    // hit flash: the white silhouette of the garment
    for (const GroupDef &g : st_->groups) {
        const PartRt &r = groups_[g.id];
        if (!r.alive || r.flash <= 0 || g.flash_sprite.empty()) continue;
        for (const DrawItem &d : st_->girl_draw) {
            if (d.group == g.id && d.piece < 0 && d.sprite == g.sprite) {
                sprite(g.flash_sprite, wx(d.cx), wy(d.cy), d.w * PX, d.h * PX, d.rot, RGBA8(255, 255, 255, 170), d.flip);
                break;
            }
        }
    }
}

void RailGame::draw_reticles() {
    if (phase_ == Intro) return;
    // Girl_Sight: after the first hit a frame grows to the size of the part,
    // pink-red at full HP, yellow when almost gone, with the HP left inside.
    auto mark = [&](const Box &b, PartRt &r) {
        if (!r.seen) return;
        float x = wx(b.cx), y = wy(b.cy);
        float w = b.w * PX * r.grow, h = b.h * PX * r.grow;
        if (x + w / 2 < 0 || x - w / 2 > SCREEN_W || y + h / 2 < 0 || y - h / 2 > SCREEN_H) return;
        float k = std::max(0.0f, static_cast<float>(r.hp)) / r.max_hp;
        unsigned c = lerp_color(RGBA8(255, 251, 99, 255), RGBA8(255, 0, 58, 255), k);
        if (r.flash > 0) c = RGBA8(148, 148, 148, 255);
        if (tex(data_.reticle_sprite)) {
            sprite(data_.reticle_sprite, x, y, w, h, 0, c);
        } else {
            draw::frame(x - w / 2, y - h / 2, w, h, c, 3);
        }
        if (r.grow < 0.5f || r.hp <= 1) return;
        float px = std::max(16.0f, std::min(72.0f, std::min(h * 0.42f, w * 0.6f)));
        float jx = r.shake > 0 ? (rnd() * 2 - 1) * 3 : 0, jy = r.shake > 0 ? (rnd() * 2 - 1) * 3 : 0;
        std::string n = std::to_string(r.hp);
        float tx = x - w / 2 + jx, ty = y - px * 0.55f + jy;
        if (hud_) {
            hud_->text("ERASBD", px, tx - px * 0.23f, ty + px * 0.05f, w, px * 1.1f, 4, RGBA8(84, 84, 84, 255), n, false,
                       0, false);
            hud_->text("ERASBD", px, tx, ty, w, px * 1.1f, 4, c, n, false, 0, false);
        } else {
            draw::text(x, y + px * 0.35f, c, px / 20.0f, n, 1);
        }
    };
    for (const GroupDef &g : st_->groups) {
        for (const PieceDef &p : g.pieces)
            if (piece_open(g, p)) mark(p.col, pieces_[p.id]);
        if (group_open(g)) mark(g.col, groups_[g.id]);
    }
}

void RailGame::draw_enemies() {
    for (int pass = 0; pass < 2; pass++) {
        for (const EnemyRt &e : enemies_) {
            if (e.state != 2) continue;
            for (size_t u = 0; u < e.units.size(); u++) {
                const UnitRt &r = e.units[u];
                if (!r.alive) continue;
                const UnitDef &d = e.tmpl->units[u];
                float x, y;
                unit_local(e, r, x, y);
                x += d.sx;
                y += d.sy;
                if (pass == 0) {
                    if (d.shadow) sprite(r.sprite, sx(x - 0.09f), sy(y - 0.15f), d.sw * PX, d.sh * PX, 0,
                                         RGBA8(0, 0, 0, 117), d.flip);
                } else {
                    unsigned c = r.flash > 0 ? RGBA8(255, 255, 255, 255) : d.color;
                    sprite(r.sprite, sx(x), sy(y), d.sw * PX, d.sh * PX, 0, c, d.flip);
                    if (r.flash > 0) sprite(r.sprite, sx(x), sy(y), d.sw * PX, d.sh * PX, 0, RGBA8(255, 120, 120, 160), d.flip);
                    if (!tex(r.sprite)) draw::rect(sx(x) - d.col.w * PX / 2, sy(y) - d.col.h * PX / 2, d.col.w * PX, d.col.h * PX, RGBA8(200, 70, 90, 255));
                }
            }
        }
    }
    draw_items();
    // coins
    for (const Coin &c : coins_) {
        float a = c.age > 4 && std::fmod(c.age - 4, 0.333f) < 0.166f ? 0.5f : 1.0f;  // blinks 3 times, then gone
        // MainGame_ScoreCoin: the pink star turns (five pictures, 0.167 s each)
        static const char *kStar[] = {"star_1_3", "star_2_4", "star_3_4", "star_4_4", "star_5_4"};
        const char *f = kStar[static_cast<int>((time_ + c.x) / 0.167f) % 5];
        if (tex(f)) {
            const Texture *t = tex(f);
            float k = 0.7f * PX / 128.0f;
            sprite(f, sx(c.x), sy(c.y), t->w * k, t->h * k, 0, with_alpha(C_WHITE, a), false, false);
            continue;
        }
        sprite(data_.coin_sprite, sx(c.x), sy(c.y), 0.5f * PX, 0.5f * PX, time_ * 180, with_alpha(C_WHITE, a));
        if (!tex(data_.coin_sprite)) draw::rect(sx(c.x) - 6, sy(c.y) - 6, 12, 12, RGBA8(255, 220, 80, 255));
    }
    // "500": the points of a collected star, 0.5 s still, then up and out
    for (const PointText &p : point_texts_) {
        float rise = p.age < 0.5f ? 0 : (p.age - 0.5f) / 2.0f;
        float a = 1 - rise;
        float x = sx(p.x), y = sy(p.y + 2.27f * rise * (2 - rise));
        float px = 0.55f * PX;
        unsigned col = with_alpha(RGBA8(0, 0, 0, 255), a), out = with_alpha(RGBA8(195, 2, 85, 255), a);
        if (hud_) {
            hud_->text("upheavtt", px, x - 100, y - px / 2, 200, px, 4, col, std::to_string(p.value), true, out, false);
        } else {
            draw::text(x, y, out, 1.0f, std::to_string(p.value), 1);
        }
    }
}

// ShootSpriteChanger: four pictures in their own colours, 0.02 s each, with a
// short dark trail
void RailGame::draw_bullets() {
    std::string frame = data_.enemy_bullet_sprite;
    if (!data_.enemy_bullet_frames.empty()) {
        frame = data_.enemy_bullet_frames[static_cast<int>(time_ / 0.02f) % data_.enemy_bullet_frames.size()];
    }
    for (const Bullet &b : bullets_) {
        constexpr float size = 0.228f * PX;
        for (int k = 3; k >= 1; k--) {
            float back = std::min(b.age * b.speed, k * 0.075f);
            float s = size * (1 - 0.2f * k);
            sprite(frame, sx(b.x - b.vx * back), sy(b.y - b.vy * back), s, s, 0, RGBA8(0, 0, 0, 130 - 30 * k));
        }
        sprite(frame, sx(b.x), sy(b.y), size, size, 0, C_WHITE);
        if (!tex(frame)) draw::rect(sx(b.x) - 5, sy(b.y) - 5, 10, 10, b.red ? RGBA8(255, 110, 110, 255) : RGBA8(110, 190, 255, 255));
    }
}

// PlayerSpecial_Ball as in the screenshot of the original: a dark sphere with
// the green-white wires of the Unity sphere mesh (a cube of 8 x 8 squares per
// side, each cut in two), the black drop of its trail over the last 0.5 s of
// the path, and (newest ball) three fading wire copies right behind it.
void RailGame::draw_ball(const Ball &b, bool ghosts) {
    const float r = 1.0f * PX;
    // trail: width 0.47, tapering to a point at the old end
    float total = 0;
    int n = 0;
    for (int k = 0; k + 1 < b.ntrail && b.age - b.trail_t[k + 1] <= 0.5f; k++, n++)
        total += std::hypot(b.trail_x[k + 1] - b.trail_x[k], b.trail_y[k + 1] - b.trail_y[k]);
    if (total > 0.01f) {
        auto half = [&](float f) { return 0.235f * PX * (f < 0.35f ? 1.0f : std::max(0.0f, (1 - f) / 0.65f)); };
        const unsigned c = RGBA8(0, 0, 0, 166);
        float done = 0;
        for (int k = 0; k < n; k++) {
            float x0 = sx(b.trail_x[k]), y0 = sy(b.trail_y[k]), x1 = sx(b.trail_x[k + 1]), y1 = sy(b.trail_y[k + 1]);
            float len = std::hypot(x1 - x0, y1 - y0);
            if (len < 0.01f) continue;
            float w0 = half(done / total);
            done += len / PX;
            float w1 = half(std::min(1.0f, done / total));
            float nx = -(y1 - y0) / len, ny = (x1 - x0) / len;
            mesh.quad(x0 + nx * w0, y0 + ny * w0, c, x1 + nx * w1, y1 + ny * w1, c, x0 - nx * w0, y0 - ny * w0, c, x1 - nx * w1,
                      y1 - ny * w1, c);
        }
        mesh.flush();
    }

    struct Edge {
        float a[3], b[3];
    };
    static const std::vector<Edge> kEdges = [] {
        std::vector<Edge> out;
        constexpr int kN = 8;
        for (int axis = 0; axis < 3; axis++) {
            for (float side : {-1.0f, 1.0f}) {
                auto point = [&](int i, int j, float *p) {
                    p[axis] = side;
                    p[(axis + 1) % 3] = 2.0f * i / kN - 1;
                    p[(axis + 2) % 3] = 2.0f * j / kN - 1;
                    float l = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
                    for (int q = 0; q < 3; q++) p[q] /= l;
                };
                auto edge = [&](int i0, int j0, int i1, int j1) {
                    Edge e;
                    point(i0, j0, e.a);
                    point(i1, j1, e.b);
                    out.push_back(e);
                };
                for (int i = 0; i <= kN; i++) {
                    for (int j = 0; j <= kN; j++) {
                        if (i < kN) edge(i, j, i + 1, j);
                        if (j < kN) edge(i, j, i, j + 1);
                        if (i < kN && j < kN) edge(i, j, i + 1, j + 1);
                    }
                }
            }
        }
        return out;
    }();

    // the object turns with its direction of flight (its "down" points ahead)
    const float dir = std::atan2(b.vy, b.vx) + 90 * DEG;
    const float cz = std::cos(dir), sz = std::sin(dir);
    auto turn = [&](const float *p, float &x, float &y) {
        x = (p[0] * cz - p[1] * sz) * r;
        y = -(p[0] * sz + p[1] * cz) * r;
        return p[2];
    };
    auto wires = [&](float ox, float oy, float width, unsigned c) {
        for (const Edge &e : kEdges) {
            float x0, y0, x1, y1;
            if (turn(e.a, x0, y0) < -0.02f || turn(e.b, x1, y1) < -0.02f) continue;  // front half only
            mesh.line(ox + x0, oy + y0, ox + x1, oy + y1, width, c);
        }
    };
    const float cx = sx(b.x), cy = sy(b.y);
    const float v = std::max(0.01f, std::hypot(b.vx, b.vy));
    if (ghosts) {
        static const int kAlpha[3] = {120, 75, 40};
        for (int g = 2; g >= 0; g--) {
            float d = 0.35f * r * (g + 1);
            wires(cx - b.vx / v * d, cy + b.vy / v * d, 1.2f, RGBA8(105, 100, 55, kAlpha[g]));
        }
        mesh.flush();
    }
    vita2d_draw_fill_circle(cx, cy, r, RGBA8(8, 20, 6, 225));
    wires(cx, cy, 1.5f, RGBA8(150, 215, 140, 255));
    mesh.flush();
}

void RailGame::draw_player() {
    for (const HelperShot &s : helper_shots_) {
        const GameData::Assistant &a = *s.as;
        float x = sx(s.x), y = sy(s.y);
        if (!a.trail_sprite.empty() && tex(a.trail_sprite)) {
            // the smoke trail hangs behind the rocket
            float len = std::sqrt(s.vx * s.vx + s.vy * s.vy);
            float bx = len > 0 ? -s.vx / len : 0, by = len > 0 ? -s.vy / len : -1;
            float back = std::max(a.trail_w, a.trail_h) * 0.5f;
            sprite(a.trail_sprite, sx(s.x + bx * back), sy(s.y + by * back), a.trail_w * PX, a.trail_h * PX,
                   a.trail_rot + s.rot, a.trail_color);
        }
        if (a.name == "Missile" && tex("MISSILE_SHOT_31e93d")) {
            // MISSILE_SHOT_31e93d 0.6 x 0.6, tint 0.84/0.86/0.86 (MISSILE_SHOT is the Nekomimi one)
            sprite("MISSILE_SHOT_31e93d", x, y, 0.6f * PX, 0.6f * PX, a.bullet_rot + s.rot, RGBA8(214, 220, 220, 255));
        } else if (a.name == "Laser" && tex("SHOOT_9")) {
            // SHOOT_9 0.84 x 2.34, turned by 180 degrees, pink
            sprite("SHOOT_9", x, y, 0.84f * PX, 2.34f * PX, 180 + s.rot, RGBA8(255, 0, 185, 255));
        } else if (!a.bullet_sprite.empty() && tex(a.bullet_sprite)) {
            sprite(a.bullet_sprite, x, y, a.bullet_w * PX, a.bullet_h * PX, a.bullet_rot + s.rot, a.bullet_color);
        } else {
            // the machine gun's shot is only its trail: a thin bright line
            draw::rect(x - 1.5f, y - 12, 3, 24, with_alpha(a.text_color, 0.9f));
        }
    }
    const Texture *shot_tex = tex(shot_sprite_);
    // the bonus stage: every beam is a MONEY_Flat note of 0.6 x 0.6
    const bool notes = money_ && tex("MONEY_Flat");
    // left, middle, right; a garment uses up the left one first, then the
    // middle one (screenshot of the original), the right one flies longest
    static const float kBeamX[3] = {-0.307f, -0.017f, 0.302f};
    for (const Shot &s : shots_) {
        float x = sx(s.x), y = sy(s.y);
        if (notes) {
            for (int b = s.kind == 1 ? 2 : 3 - s.beams; b < 3; b++)
                sprite("MONEY_Flat", x + (s.kind == 1 ? 0 : kBeamX[b]) * PX, y, 0.6f * PX, 0.6f * PX, 0, C_WHITE);
            continue;
        }
        if (!shot_tex) {
            draw::rect(x - 2, y - 14, 4, 28, RGBA8(180, 240, 255, 255));
            continue;
        }
        // the tip of the drop points right in the picture and down in flight
        // (rot -90 in the prefab): the wide cyan end is on top
        if (s.kind == 1) {
            float k = std::min(4.0f, 1 + s.age * 7);
            sprite(shot_sprite_, x, y, s.len * k * PX, s.wid * k * PX, s.rot, C_WHITE);
        } else if (s.kind == 2) {
            // three parallel ovals of SHOOT_111, 0.45 wide, the outer ones
            // flatter and a little lower, tilted along the flight
            float rot = std::atan2(s.vy, s.vx) / DEG - 90;
            for (int b = 3 - s.beams; b < 3; b++)
                sprite(shot_sprite_, x + kBeamX[b] * PX, y + (b == 1 ? 0 : 0.082f * PX), 0.45f * PX,
                       (b == 1 ? 0.333f : 0.266f) * PX, rot, C_WHITE);
        } else {
            for (int b = 3 - s.beams; b < 3; b++) {
                float w = (b == 1 ? 1.0f : 0.8f) * PX, h = (b == 1 ? 0.333f : 0.266f) * PX;
                sprite(shot_sprite_, x + kBeamX[b] * PX, y + (b == 1 ? 0 : 5), w, h, -90, C_WHITE);
            }
        }
    }
    for (const Ball &b : balls_) draw_ball(b, &b == &balls_.back());
    for (const Helper &h : helpers_) {
        if (!h.as) continue;
        // the drones of PlayerAssistent (not the picture of the box)
        struct Look {
            const char *type, *sprite;
            float w, h;
        };
        static const Look kLooks[] = {{"Missile", "ASSISTANT_2", 0.92f, 1.0f},
                                      {"Laser", "ASSISTANT_1", 0.909f, 0.79f},
                                      {"MachineGun", "ASSISTANT_3", 0.909f, 0.79f},
                                      {"SaberRay", "ASSISTANT_4", 0.92f, 0.76f}};
        const Look *look = nullptr;
        for (const Look &l : kLooks)
            if (h.as->name == l.type && tex(l.sprite)) look = &l;
        if (look) {
            sprite(look->sprite, sx(h.x), sy(h.y), look->w * PX, look->h * PX, 0, C_WHITE);
            continue;
        }
        sprite(h.sprite, sx(h.x), sy(h.y), 0.7f * PX, 0.7f * PX, 0, C_WHITE);
        if (!tex(h.sprite)) draw::frame(sx(h.x) - 14, sy(h.y) - 14, 28, 28, h.as->text_color, 2);
    }
    if (pickup_timer_ > 0 && !pickup_text_.empty()) {
        float a = std::min(1.0f, pickup_timer_ / 0.4f);
        draw::text(sx(px_), sy(py_ + 1.3f), with_alpha(pickup_color_, a), 1.1f, pickup_text_, 1);
    }
    if (!player_visible_ || dead_timer_ > 0) return;
    const bool safe = shield_ && invuln_ > 0;
    if (safe) draw_shield();
    const std::vector<std::string> *frames = &ship_idle_;
    if (pvx_ < -0.3f && !ship_left_.empty()) frames = &ship_left_;
    if (pvx_ > 0.3f && !ship_right_.empty()) frames = &ship_right_;
    std::string name = frames->empty() ? "" : (*frames)[static_cast<int>(time_ * 10) % frames->size()];
    float w = data_.ship_w * PX, h = data_.ship_h * PX;
    if (tex(name)) {
        sprite(name, sx(px_ - 0.081f), sy(py_ - 0.135f), w, h, 0, RGBA8(0, 0, 0, 117));
        const Texture *shape = safe ? cyan_ship(name) : nullptr;
        sprite(shape ? shape : tex(name), sx(px_), sy(py_), w, h, 0, C_WHITE);
    } else {
        float x = sx(px_), y = sy(py_);
        vita2d_draw_fill_circle(x, y, 18, RGBA8(90, 200, 255, 255));
        vita2d_draw_fill_circle(x, y - 10, 8, C_WHITE);
    }
}

// The ship's picture in cyan: the shape is all one colour, only a trace of the
// picture shows. Made when it is needed for the first time.
const Texture *RailGame::cyan_ship(const std::string &name) {
    auto it = cyan_.find(name);
    if (it != cyan_.end()) return it->second.tex ? &it->second : nullptr;
    Texture &out = cyan_[name];
    const Texture *src = tex(name);
    if (!src || vita2d_texture_get_format(src->tex) != SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR) return nullptr;
    vita2d_texture *t = vita2d_create_empty_texture_format(src->w, src->h, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
    if (!t) return nullptr;
    const unsigned char *from = static_cast<const unsigned char *>(vita2d_texture_get_datap(src->tex));
    unsigned char *to = static_cast<unsigned char *>(vita2d_texture_get_datap(t));
    const unsigned fs = vita2d_texture_get_stride(src->tex), ts = vita2d_texture_get_stride(t);
    for (int y = 0; y < src->h; y++)
        for (int x = 0; x < src->w; x++) {
            const unsigned char *p = from + static_cast<size_t>(y) * fs + x * 4;
            unsigned char *q = to + static_cast<size_t>(y) * ts + x * 4;
            const int grey = (p[0] + p[1] + p[2]) / 3;
            q[0] = static_cast<unsigned char>(70 + grey * 50 / 255);
            q[1] = static_cast<unsigned char>(222 + grey * 33 / 255);
            q[2] = static_cast<unsigned char>(238 + grey * 17 / 255);
            q[3] = p[3];
        }
    vita2d_texture_set_filters(t, SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
    out = *src;  // size and cut border
    out.tex = t;
    return &out;
}

void RailGame::free_cyan() {
    if (cyan_.empty()) return;
    vita2d_wait_rendering_done();
    for (auto &kv : cyan_)
        if (kv.second.tex) vita2d_free_texture(kv.second.tex);
    cyan_.clear();
}

// The ring around the ship while nothing can hit it: 1.22 units, thin, pink,
// with a bright spark running round it.
void RailGame::draw_shield() {
    const float cx = sx(px_), cy = sy(py_ + 0.06f);
    static const float kRing[5][2] = {{0, 0.95f}, {-1, 0.55f}, {1, 0.55f}, {-2.2f, 0.2f}, {2.2f, 0.2f}};
    constexpr int kSeg = 64;
    for (const auto &ring : kRing) {
        const float r = 1.22f * PX + ring[0];
        const unsigned c = with_alpha(RGBA8(255, 96, 150, 255), ring[1]);
        float x0 = cx + r, y0 = cy;
        for (int i = 1; i <= kSeg; i++) {
            const float a = i * 2 * 3.14159265f / kSeg;
            const float x1 = cx + std::cos(a) * r, y1 = cy + std::sin(a) * r;
            vita2d_draw_line(x0, y0, x1, y1, c);
            x0 = x1;
            y0 = y1;
        }
    }
    const float a = std::fmod(time_ * 4.8f, 6.2831853f);
    const float x = cx + std::cos(a) * 1.22f * PX, y = cy + std::sin(a) * 1.22f * PX;
    const float pulse = 1 + 0.2f * std::sin(time_ * 31);
    sprite("sprite_toonGlow_a", x, y, 44 * pulse, 44 * pulse, 0, RGBA8(255, 70, 130, 230), false, false);
    sprite("sprite_toonGlow_a", x, y, 20 * pulse, 20 * pulse, 0, RGBA8(255, 225, 235, 255), false, false);
}

UiNode *RailGame::hud_node(const std::string &path) {
    auto it = hud_nodes_.find(path);
    if (it != hud_nodes_.end()) return it->second;
    UiNode *n = hud_ ? hud_->find("HUD/" + path) : nullptr;
    if (!n && hud_) log_printf("hud.json: HUD/%s missing", path.c_str());
    hud_nodes_[path] = n;
    return n;
}

void RailGame::setup_hud() {
    if (!hud_ || !hud_root_) return;
    for (const char *p : {"TutorialSpecialPause", "EnemyHud", "GameOver", "FinalScore", "ScrollModeHud", "SlowMotion",
                          "SpecialGlitch", "Gui_PlayerHD_Main/Holder_ScoreSpecialSummer",
                          "Gui_PlayerHD_Main/Holder_Score/StarGroup/FiveStarsFeedback",
                          "Gui_PlayerHD_Main/Life/txtLifeBigInMiddle", "EnemyHud/Slider_EnemyLife/Txt_BossHP"})
        if (UiNode *n = hud_node(p)) n->on = false;
    if (UiNode *n = hud_node("Gui_PlayerHD_Main/OneHandMode")) n->on = opts_.one_hand;
    if (UiNode *n = hud_node("Gui_PlayerHD_Main/Special/BigStar/Img_bomb")) {
        n->has_image = true;
        n->sprite = opts_.money ? "MONEY" : bikes::special(opts_.special).sprite;
    }
    // the diamond's prismatic material: every facet with its own rainbow (fx.hpp)
    if (UiNode *n = hud_node("Gui_PlayerHD_Main/TopBar/TopBarMiddle")) {
        n->has_image = tex("FRONT") != nullptr;
        n->sprite = "PRISMFX_FRONT";
        n->uv_x = n->uv_y = 0;  // the menu's scrolling prism, not wanted here
    }
    if (hud_skip_) hud_skip_->on = true;
    ready_voice_ = false;
    if (trans_root_) {
        // back to the black curtain (TransitionREADYAnim)
        for (UiNode &c : trans_root_->children) c.on = false;
        hud_->restart(trans_root_);
    }
    for (UiNode *n : {hud_root_, hud_skip_})
        if (n) hud_->restart(n);
}

void RailGame::draw_original_hud() {
    char buf[32];
    auto text = [&](const std::string &path, const std::string &t) {
        if (UiNode *n = hud_node(path)) n->set_text(t);
    };
    const std::string M = "Gui_PlayerHD_Main/";
    snprintf(buf, sizeof(buf), "%07d", std::min(score_, 9999999));
    text(M + "Holder_Score/StarGroup/SCORE/txtScore", buf);
    float step = std::max(1.0f, total_enemy_score_ * diff_.points / 6.0f);
    int stars = std::min(5, static_cast<int>(score_ / step));
    if (UiNode *g = hud_node(M + "Holder_Score/StarGroup")) {
        const std::string full = tex("STAR_BAR") ? std::string("STAR_BAR") : data_.star_full;
        int k = 0;
        for (UiNode &c : g->children)
            if (c.name == "img_smalStar") c.sprite = k++ < stars ? full : std::string("STAR_BAR_EMPTY");
    }
    if (UiNode *n = hud_node(M + "Special/SpecialBar")) n->fill_x = std::min(1.0f, std::max(0.0f, special_));
    text(M + "Special/BigStar/Txt_SpecialQnt", std::to_string(charges_));
    int pct = cloth_percent();
    if (UiNode *n = hud_node(M + "ClothesScore/Slider_ClothesScore/Fill Area/Fill")) n->fill_x = pct / 100.0f;
    text(M + "ClothesScore/Txt_Clothes%", std::to_string(pct) + "%");
    text(M + "Life/Txt_PlayerLife", std::to_string(std::max(0, lives_)));
    // "special ready" blinks while a charge waits
    if (UiNode *n = hud_node(M + "SpecialReady/Tutorial_Special"))
        n->on = (charges_ > 0 || ready_t_ > 0) && std::fmod(time_, 0.5f) < 0.25f;
    if (UiNode *n = hud_node("SpecialGlitch")) n->on = glitch_on_;

    UiNode *boss = hud_node("EnemyHud");
    if (boss) boss->on = false;
    if (boss && phase_ == Boss && boss_enemy_ >= 0 && warn_t_ < 0) {
        const EnemyRt &b = enemies_[boss_enemy_];
        int hp = 0, max_hp = 0;
        for (size_t u = 0; u < b.units.size(); u++) {
            max_hp += b.tmpl->units[u].hp;
            if (b.units[u].alive) hp += std::max(0, b.units[u].hp);
        }
        boss->on = max_hp > 0;
        if (UiNode *f = hud_node("EnemyHud/Slider_EnemyLife/Fill Area/Fill"))
            f->fill_x = max_hp > 0 ? static_cast<float>(hp) / max_hp : 0;
    }
    // curtain, READY? and GO! lie below the HUD (as in the video)
    if (trans_root_) hud_->draw(trans_root_, 0, 0);
    hud_->draw(hud_root_, 0, 0);
}

void RailGame::draw_hud() {
    if (phase_ == Photo) {
        draw::text(SCREEN_W / 2, SCREEN_H - 14, C_DIM, 0.8f,
                   gallery_ ? "Stick/D-Pad: look around   X: photo   O: back"
                            : "Stick/D-Pad: look around   X: photo   O: continue",
                   1);
        return;
    }
    if (phase_ == Intro) {
        if (hud_ && hud_root_ && trans_root_) {
            // as in the original: HUD over the curtain, the skip balloon below
            draw_original_hud();
            if (hud_skip_) hud_->draw(hud_skip_, 0, 0);
            return;
        }
        if (hud_ && hud_skip_) {
            hud_->draw(hud_skip_, 0, 0);  // "skip intro? R"
        } else {
            draw::text(SCREEN_W - 14, SCREEN_H - 14, C_DIM, 0.8f, "START: skip", 2);
        }
        draw::text(24, 40, C_WHITE, 1.4f, st_->girl_name);
        return;
    }
    if (hud_ && hud_root_) {
        draw_original_hud();
        return;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), "%07d", std::min(score_, 9999999));
    draw::text(14, 30, C_WHITE, 1.2f, buf);
    // lives
    const Texture *icon = tex(diff_.icon);
    for (int i = 0; i < lives_ && i < 10; i++) {
        float x = SCREEN_W - 28 - i * 30;
        if (icon) {
            sprite(diff_.icon, x, 24, 26, 26, 0, C_WHITE);
        } else {
            vita2d_draw_fill_circle(x, 22, 9, RGBA8(255, 120, 170, 255));
        }
    }
    snprintf(buf, sizeof(buf), "Clothes %d%%", cloth_percent());
    draw::text(SCREEN_W - 14, 64, C_ACCENT, 0.85f, buf, 2);
    // special bar
    draw::rect(14, SCREEN_H - 26, 200, 12, RGBA8(30, 20, 50, 200));
    draw::rect(14, SCREEN_H - 26, 200 * std::min(1.0f, special_), 12, RGBA8(255, 120, 220, 255));
    draw::frame(14, SCREEN_H - 26, 200, 12, RGBA8(255, 255, 255, 160), 1);
    snprintf(buf, sizeof(buf), "x%d", charges_);
    draw::text(222, SCREEN_H - 14, charges_ > 0 ? C_ACCENT : C_DIM, 0.9f, buf);
    // boss health
    if (phase_ == Boss && boss_enemy_ >= 0) {
        const EnemyRt &b = enemies_[boss_enemy_];
        int hp = 0, max_hp = 0;
        for (size_t u = 0; u < b.units.size(); u++) {
            max_hp += b.tmpl->units[u].hp;
            if (b.units[u].alive) hp += std::max(0, b.units[u].hp);
        }
        if (max_hp > 0) {
            draw::rect(280, 14, 400, 10, RGBA8(40, 10, 20, 200));
            draw::rect(280, 14, 400.0f * hp / max_hp, 10, RGBA8(255, 60, 90, 255));
        }
    }
}

void RailGame::draw_overlay() {
    auto panel = [](float h) {
        draw::rect(0, SCREEN_H / 2 - h / 2, SCREEN_W, h, RGBA8(10, 5, 25, 200));
    };
    if (phase_ == Warning && !warn_) {
        if (std::fmod(phase_time_, 0.5f) < 0.35f) {
            panel(90);
            draw::text(SCREEN_W / 2, SCREEN_H / 2 + 18, RGBA8(255, 60, 80, 255), 2.4f, "WARNING", 1);
        }
    } else if (phase_ == Results) {
        panel(260);
        draw::text(SCREEN_W / 2, SCREEN_H / 2 - 80, C_WHITE, 1.6f, st_->girl_name, 1);
        char buf[48];
        snprintf(buf, sizeof(buf), "Score  %07d", score_);
        draw::text(SCREEN_W / 2, SCREEN_H / 2 - 30, C_WHITE, 1.2f, buf, 1);
        snprintf(buf, sizeof(buf), "Clothes removed  %d%%", cloth_percent());
        draw::text(SCREEN_W / 2, SCREEN_H / 2 + 5, C_ACCENT, 1.1f, buf, 1);
        int shown = std::min(stars_, static_cast<int>(phase_time_ / 0.6f));
        for (int i = 0; i < 5; i++) {
            float x = SCREEN_W / 2 - 120 + i * 60, y = SCREEN_H / 2 + 55;
            const std::string &s = i < shown ? data_.star_full : data_.star_empty;
            if (tex(s)) {
                sprite(s, x, y, 46, 44, 0, C_WHITE);
            } else {
                vita2d_draw_fill_circle(x, y, 16, i < shown ? RGBA8(255, 220, 60, 255) : RGBA8(80, 80, 100, 255));
            }
        }
        if (phase_time_ > 1.0f) draw::text(SCREEN_W / 2, SCREEN_H / 2 + 115, C_DIM, 0.85f, "X: photo mode", 1);
    } else if (phase_ == GameOver) {
        panel(150);
        draw::text(SCREEN_W / 2, SCREEN_H / 2 - 10, RGBA8(255, 90, 120, 255), 2.2f, "DATE OVER", 1);
        if (phase_time_ > 1.5f) draw::text(SCREEN_W / 2, SCREEN_H / 2 + 40, C_DIM, 0.9f, "X: try again   O: give up", 1);
    } else if (phase_ == Go && phase_time_ < 1.2f && !trans_root_) {
        draw::text(SCREEN_W / 2, SCREEN_H / 2, C_WHITE, 2.2f, "GO!", 1);
    }
    if (paused_) draw_pause();
}

// ------------------------------------------------------------------ pause menu
// Pause_Main of the original: SPEED and DEADZONE sliders, RESUME, Restart and
// QUIT (both ask "Are you sure?"), CONTROLS. The PC-only parts (screenshot
// folder, key config, sounds) stay off.

namespace {
const char *kPauseButtons[] = {"Select_Speed", "Select_Deadzone", "Btn_Resume", "Btn_Restart", "Btn_Controls", "Btn_Quit"};
const char *kPauseGroup = "PauseGroup/Select_Option/";

std::string one_decimal(float v) {
    char b[16];
    snprintf(b, sizeof b, "%.1f", v);
    return b;
}
}  // namespace

RailGame::Result RailGame::update_pause(const Input &in) {
    if (pause_controls_) {
        if (in.cancel() || in.confirm() || in.hit(SCE_CTRL_START)) {
            pause_controls_ = false;
            play("BtnMenuBack");
        }
        return Running;
    }
    if (pause_confirm_ >= 0) {
        if (in.hit(SCE_CTRL_LEFT) || in.hit(SCE_CTRL_RIGHT)) {
            pause_confirm_ ^= 1;
            play("MenuSelected");
        }
        if (in.cancel() || (in.confirm() && pause_confirm_ == 0)) {
            pause_confirm_ = -1;  // "NOP": back to the button
            play("BtnMenuBack");
        } else if (in.confirm()) {
            play("MenuPressed");
            paused_ = false;
            pause_confirm_ = -1;
            if (pause_choice_ == 3) {
                start(st_, diff_index_, gallery_, opts_);
                return Running;
            }
            return Quit;
        }
        return Running;
    }
    int before = pause_choice_;
    if (in.hit(SCE_CTRL_UP)) pause_choice_ = (pause_choice_ + 5) % 6;
    if (in.hit(SCE_CTRL_DOWN)) pause_choice_ = (pause_choice_ + 1) % 6;
    if (pause_choice_ != before) play("MenuSelected");
    int dir = (in.hit(SCE_CTRL_RIGHT) ? 1 : 0) - (in.hit(SCE_CTRL_LEFT) ? 1 : 0);
    if (dir && pause_choice_ == 0) opts_.speed = std::min(15.0f, std::max(5.0f, opts_.speed + dir * 0.5f));
    if (dir && pause_choice_ == 1) opts_.deadzone = std::min(9, std::max(0, opts_.deadzone + dir));
    if (dir && pause_choice_ <= 1) play("MenuSelected");
    if (in.hit(SCE_CTRL_START) || in.cancel()) {
        paused_ = false;
        return Running;
    }
    if (in.confirm()) {
        switch (pause_choice_) {
            case 2: paused_ = false; break;
            case 3:
            case 5:
                pause_confirm_ = 0;
                play("MenuPressed");
                break;
            case 4:
                pause_controls_ = true;
                play("MenuPressed");
                break;
            default: break;
        }
    }
    return Running;
}

void RailGame::draw_pause() {
    if (!pause_root_) {
        draw_pause_fallback();
        return;
    }
    UiNode *group = pause_root_->find("PauseGroup");
    if (!group) {
        draw_pause_fallback();
        return;
    }
    group->on = true;
    UiNode *opt = group->find("Select_Option");
    if (opt) opt->on = !pause_controls_;
    if (UiNode *c = group->find("Controls")) c->on = pause_controls_;
    for (int i = 0; i < 6; i++) {
        UiNode *b = pause_root_->find(std::string("PauseGroup/Select_Option/") +
                                      (i < 2 ? "MoveControllers/" : "") + kPauseButtons[i]);
        if (!b) continue;
        bool sel = i == pause_choice_ && pause_confirm_ < 0;
        if (hud_->has_select_fx(b)) {
            hud_->select(b, sel);
        } else if (i < 2) {
            // the slider is the one that grows and shows the frame
            if (UiNode *s = b->child(i == 0 ? "Slider_Speed" : "Slider_Deadzone")) {
                if (hud_->has_select_fx(s)) hud_->select(s, sel);
                else s->scale = sel ? 1.15f : 1.0f;
            }
        }
        if (UiNode *h = b->child("AreYouSure_Holder")) {
            h->on = pause_confirm_ >= 0 && i == pause_choice_;
            for (int k = 0; k < 2; k++) {
                if (UiNode *yn = h->child(k == 0 ? "Btn_No" : "Btn_Yes")) {
                    bool on = pause_confirm_ == k;
                    yn->scale = on ? 1.1f + 0.05f * std::sin(pause_t_ * 8) : 1.0f;
                    yn->tint = on ? C_WHITE : static_cast<unsigned>(RGBA8(150, 150, 150, 255));
                }
            }
        }
    }
    // slider values: the fill ends and the handle sits at the value
    auto slider = [&](const std::string &base, float v01, const std::string &label) {
        UiNode *area = pause_root_->find(base + "/Fill Area");
        if (UiNode *fill = area ? area->child("Fill") : nullptr) {
            static std::unordered_map<UiNode *, float> extra;  // sizeDelta of the stretched fill
            if (!extra.count(fill)) extra[fill] = fill->w - (fill->amax_x - fill->amin_x) * area->w;
            fill->amax_x = std::max(fill->amin_x, v01);
            fill->w = std::max(0.0f, (fill->amax_x - fill->amin_x) * area->w + extra[fill]);
        }
        if (UiNode *slide = pause_root_->find(base + "/Handle Slide Area")) {
            if (UiNode *hd = slide->child("Handle")) {
                hd->amin_x = hd->amax_x = v01;
                for (UiNode &t : hd->children)
                    if (t.has_text) t.set_text(label);
            }
        }
    };
    std::string mc = std::string(kPauseGroup) + "MoveControllers/";
    std::string sp = opts_.speed == std::floor(opts_.speed) ? std::to_string(static_cast<int>(opts_.speed)) : one_decimal(opts_.speed);
    slider(mc + "Select_Speed/Slider_Speed", (opts_.speed - 5) / 10.0f, sp);
    slider(mc + "Select_Deadzone/Slider_Deadzone", opts_.deadzone / 9.0f, one_decimal(static_cast<float>(opts_.deadzone)));

    UiNode *ctl = group->find("Controls");
    UiNode *img = ctl ? ctl->child("Img_Controls") : nullptr;
    if (img) img->on = false;  // keyboard picture of the PC version
    if (ctl)
        if (UiNode *esc = ctl->find("Btn_BackControls/Img_EscKey")) esc->on = false;
    hud_->draw(pause_root_, 0, 0);

    if (pause_controls_ && img) {
        // the Vita buttons where the PC version shows its keyboard
        float x, y, w, h;
        if (hud_->screen_rect(img, 0, 0, x, y, w, h)) {
            static const char *kLines[] = {"MOVE        LEFT STICK / D-PAD", "SHOOT       SQUARE / CROSS / R",
                                           "SPECIAL     TRIANGLE / CIRCLE / L", "SKIP INTRO  R / CROSS",
                                           "PAUSE       START", "PHOTO MODE  CROSS (STAGE END)"};
            float lh = h / 6.5f;
            for (int i = 0; i < 6; i++)
                hud_->text("upheavtt", lh * 0.75f, x - w / 2, y - h / 2 + lh * (i + 0.25f), w, lh, 3, C_WHITE, kLines[i],
                           true, 0xFF000000, false);
        }
    }
}

void RailGame::draw_pause_fallback() {
    draw::rect(0, SCREEN_H / 2 - 130, SCREEN_W, 260, RGBA8(10, 5, 25, 200));
    std::string sp = one_decimal(opts_.speed);
    std::string items[] = {"Speed < " + sp + " >", "Deadzone < " + std::to_string(opts_.deadzone) + " >", "Resume",
                           "Restart", "Controls", "Quit"};
    draw::text(SCREEN_W / 2, SCREEN_H / 2 - 95, C_WHITE, 1.4f, "Paused", 1);
    for (int i = 0; i < 6; i++)
        draw::text(SCREEN_W / 2, SCREEN_H / 2 - 50 + i * 30, i == pause_choice_ ? C_ACCENT : C_WHITE, 1.0f, items[i], 1);
    if (pause_confirm_ >= 0)
        draw::text(SCREEN_W / 2, SCREEN_H / 2 + 125, C_ACCENT, 1.0f,
                   pause_confirm_ ? "Are you sure?  No  [Yes]" : "Are you sure?  [No]  Yes", 1);
    if (pause_controls_)
        draw::text(SCREEN_W / 2, SCREEN_H / 2 + 125, C_DIM, 0.8f, "Stick: move  Square/Cross/R: shoot  L/Triangle: special", 1);
}

// ------------------------------------------------------------------ bomb

namespace {
constexpr float kBombTime = 1.5f;
constexpr float kBombEnd = 20.0f;  // radius at the end (screen 16 x 9)

// PlayerBomb_Start: scale 0.1 to 20, both ends of the curve flat
float bomb_radius_at(float t) {
    float k = std::max(0.0f, std::min(1.0f, t / kBombTime));
    return 0.1f + (kBombEnd - 0.1f) * k * k * (3 - 2 * k);
}
}  // namespace

float RailGame::bomb_radius() const {
    return bomb_radius_at(bomb_t_);
}

void RailGame::update_bomb(float dt) {
    if (bomb_t_ < 0) return;
    bomb_t_ += dt;
    if (bomb_t_ >= 1.0f && !bomb_second_clear_) {
        bomb_second_clear_ = true;  // a second sweep for bullets fired meanwhile
        bullets_to_coins();
    }
    // the ring is a child of the bike: it moves with it (the waifu's stays
    // in the middle of the screen)
    if (!bomb_hearts_) {
        bomb_x_ = px_;
        bomb_y_ = py_;
    }
    float r = bomb_radius();
    for (EnemyRt &e : enemies_) {
        if (e.state != 2 || e.def->boss || e.def->miniboss || e.def->phase == 1) continue;
        for (size_t u = 0; u < e.units.size(); u++) {
            UnitRt &ur = e.units[u];
            if (!ur.alive) continue;
            float ux, uy;
            if (!unit_local(e, ur, ux, uy)) continue;
            const UnitDef &d = e.tmpl->units[u];
            float dx = ux + d.col.cx - bomb_x_, dy = uy + d.col.cy - bomb_y_;
            float reach = r + std::max(d.col.w, d.col.h) * 0.5f;
            if (dx * dx + dy * dy < reach * reach) kill_unit(e, ur, true);
        }
    }
    if (bomb_t_ > kBombTime) {
        bomb_t_ = -1;
        bomb_hearts_ = false;
    }
}

void RailGame::draw_bomb() {
    if (bomb_t_ < 0) return;
    // white flash over the screen, alpha 0.57, gone after 0.67 s
    float fl = bomb_hearts_ ? 0 : 0.57f * (1 - bomb_t_ / 0.67f);
    if (fl > 0) draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(255, 255, 255, static_cast<int>(fl * 255)));
    float a = std::min(1.0f, bomb_t_ / 0.33f);
    if (bomb_t_ > 1.0f) a *= std::max(0.0f, 1 - (bomb_t_ - 1.0f) / (kBombTime - 1.0f));
    if (a <= 0) return;
    float r = bomb_radius();
    const float size = std::max(0.05f, r / 5) * PX;  // the balls grow with the ring (r / 5)
    if (bomb_hearts_) {
        // the waifu's ring: pink PH hearts (1/0/0.476)
        const Texture *t = tex("PH");
        float aspect = t && t->h > 0 ? static_cast<float>(t->w) / t->h : 1.0f;
        for (int i = 0; i < 24; i++) {
            float ang = i * 15 * DEG;
            sprite(t ? "PH" : "", sx(bomb_x_ + std::cos(ang) * r), sy(bomb_y_ + std::sin(ang) * r), size * aspect, size, 0,
                   RGBA8(255, 0, 121, static_cast<int>(a * 255)), false, false);
        }
        return;
    }
    // Each drop: a round cyan ball outside and behind it, towards the bike, a
    // slim tail down to where the ball was a moment ago, cyan to green, ending
    // in a point. All widths grow with the ring: the balls are 0.26 r apart, so
    // with these numbers there is always a gap between two tails and the ring
    // never closes to a solid disc while it is small.
    const float inner = bomb_radius_at(bomb_t_ - 0.18f);
    const float len = (r - inner) * PX, rb = size / 2;
    const float half = std::min(0.17f, 0.05f * r) * PX;       // at the ball
    const float halo = std::min(0.15f, 0.04f * r) * PX;       // glow beside the tail
    const float ball_halo = std::min(0.26f, 0.07f * r) * PX;  // glow around the ball
    auto alpha = [&](float c) { return static_cast<int>(c * a); };
    const unsigned ball_in = RGBA8(110, 255, 240, alpha(190)), ball_out = RGBA8(110, 255, 240, 0);
    const unsigned shine = RGBA8(255, 40, 60, alpha(120));
    // the tail in five pieces, f = 0 at the ball, 1 at the tip
    constexpr int kTail = 5;
    float tail_w[kTail + 1], tail_g[kTail + 1];
    unsigned tail_c[kTail + 1], glow_in[kTail + 1], glow_out[kTail + 1];
    for (int k = 0; k <= kTail; k++) {
        const float f = static_cast<float>(k) / kTail;
        tail_w[k] = half * (1 - f);
        tail_g[k] = tail_w[k] + halo * (1 - 0.7f * f);
        const int cr = static_cast<int>(125 - 65 * f), cg = static_cast<int>(252 - 7 * f);
        const int cb = static_cast<int>(250 - 140 * std::min(1.0f, 1.5f * f));
        tail_c[k] = RGBA8(cr, cg, cb, alpha(255 * (1 - f * f * f)));
        glow_in[k] = RGBA8(cr, cg, cb, alpha(110 * (1 - f)));
        glow_out[k] = RGBA8(cr, cg, cb, 0);
    }
    struct Drop {
        float x, y, ix, iy, dx, dy, ang;
    };
    Drop drops[24];
    int n = 0;
    for (int i = 0; i < 24; i++) {
        Drop d;
        d.ang = i * 15.0f;
        d.dx = std::cos(d.ang * DEG);
        d.dy = -std::sin(d.ang * DEG);  // screen: y down
        d.x = sx(bomb_x_) + d.dx * r * PX;
        d.y = sy(bomb_y_) + d.dy * r * PX;
        d.ix = d.x - d.dx * len;
        d.iy = d.y - d.dy * len;
        const float m = rb + ball_halo;
        if (std::max(d.x, d.ix) < -m || std::min(d.x, d.ix) > SCREEN_W + m || std::max(d.y, d.iy) < -m ||
            std::min(d.y, d.iy) > SCREEN_H + m)
            continue;
        drops[n++] = d;
    }
    constexpr int kSeg = 20;
    // soft glow behind the drops
    for (int i = 0; i < n; i++) {
        const Drop &d = drops[i];
        for (int k = 0; k < kSeg; k++) {
            float a0 = k * 360.0f / kSeg * DEG, a1 = (k + 1) * 360.0f / kSeg * DEG;
            float c0 = std::cos(a0), s0 = std::sin(a0), c1 = std::cos(a1), s1 = std::sin(a1);
            mesh.quad(d.x + c0 * rb, d.y + s0 * rb, ball_in, d.x + c1 * rb, d.y + s1 * rb, ball_in, d.x + c0 * (rb + ball_halo),
                      d.y + s0 * (rb + ball_halo), ball_out, d.x + c1 * (rb + ball_halo), d.y + s1 * (rb + ball_halo), ball_out);
        }
        for (float side : {-1.0f, 1.0f}) {
            float nx = -d.dy * side, ny = d.dx * side;
            for (int k = 0; k < kTail; k++) {
                float p0 = len * k / kTail, p1 = len * (k + 1) / kTail;
                float x0 = d.x - d.dx * p0, y0 = d.y - d.dy * p0, x1 = d.x - d.dx * p1, y1 = d.y - d.dy * p1;
                mesh.quad(x0 + nx * tail_w[k], y0 + ny * tail_w[k], glow_in[k], x1 + nx * tail_w[k + 1], y1 + ny * tail_w[k + 1],
                          glow_in[k + 1], x0 + nx * tail_g[k], y0 + ny * tail_g[k], glow_out[k], x1 + nx * tail_g[k + 1],
                          y1 + ny * tail_g[k + 1], glow_out[k + 1]);
            }
        }
    }
    vita2d_set_blend_mode_add(1);
    mesh.flush();
    vita2d_set_blend_mode_add(0);
    // the tails, then the balls over them
    const bool ball = tex("SHOOT_3_66e724") != nullptr;
    for (int i = 0; len > 1 && i < n; i++) {
        const Drop &d = drops[i];
        for (int k = 0; k < kTail; k++) {
            float p0 = len * k / kTail, p1 = len * (k + 1) / kTail;
            float x0 = d.x - d.dx * p0, y0 = d.y - d.dy * p0, x1 = d.x - d.dx * p1, y1 = d.y - d.dy * p1;
            float nx = -d.dy, ny = d.dx;
            mesh.quad(x0 + nx * tail_w[k], y0 + ny * tail_w[k], tail_c[k], x1 + nx * tail_w[k + 1], y1 + ny * tail_w[k + 1],
                      tail_c[k + 1], x0 - nx * tail_w[k], y0 - ny * tail_w[k], tail_c[k], x1 - nx * tail_w[k + 1],
                      y1 - ny * tail_w[k + 1], tail_c[k + 1]);
        }
    }
    mesh.flush();
    for (int i = 0; i < n; i++) {
        const Drop &d = drops[i];
        if (ball) {
            sprite("SHOOT_3_66e724", d.x, d.y, size, size, 0, RGBA8(255, 255, 255, alpha(255)), false, false);
        } else {
            vita2d_draw_fill_circle(d.x, d.y, rb, RGBA8(120, 252, 252, alpha(255)));
        }
        // the glow also lifts the balls themselves towards white
        for (int k = 0; k < kSeg; k++) {
            float a0 = k * 360.0f / kSeg * DEG, a1 = (k + 1) * 360.0f / kSeg * DEG;
            mesh.tri(d.x, d.y, shine, d.x + std::cos(a0) * rb, d.y + std::sin(a0) * rb, shine, d.x + std::cos(a1) * rb,
                     d.y + std::sin(a1) * rb, shine);
        }
    }
    vita2d_set_blend_mode_add(1);
    mesh.flush();
    vita2d_set_blend_mode_add(0);
}
