// A stage of the original game: a vertical rail shooter. The camera flies
// along fixed waypoints over the giant stage character, the player's ship
// shoots enemies (which fly relative to the camera) and the clothes of the
// character, then fights the boss. Afterwards the stage can be looked at
// freely ("photo mode").
#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "assets.hpp"
#include "input.hpp"
#include "stage.hpp"

class Ui;
struct UiNode;

// Choices of the bike and special select pages.
struct RailOptions {
    int bike = 0;           // bikes.hpp
    int special = 0;        // bikes::Special
    bool one_hand = false;  // auto fire
    bool money = false;     // bonus stage: MONEY (a bomb)
    float speed = 10;       // pause menu SPEED 5..15 (10 = the bike's own speed)
    int deadzone = 1;       // pause menu DEADZONE 0..9 (stick dead zone in tenths)
};

class RailGame {
public:
    enum Result { Running, Cleared, Failed, Quit };

    using Options = RailOptions;

    RailGame(Assets &assets, const GameData &data);
    ~RailGame();

    // gallery: skip the shooting, start in photo mode without clothes.
    void start(const StageDef *stage, int difficulty, bool gallery = false, const Options &opts = Options());
    // the stage's own pictures load while the menu is still shown
    void prefetch(const StageDef *stage);
    Result update(float dt, const Input &in);
    void draw();

    int score() const { return score_; }
    int stars() const { return stars_; }
    int cloth_percent() const;
    // SPEED / DEADZONE as set in the pause menu (saved by the caller)
    const Options &options() const { return opts_; }

private:
    enum Phase { Intro, Go, Level, Warning, Boss, BossDead, Results, Photo, GameOver };

    struct Mover {
        const std::vector<Waypoint> *path = nullptr;
        size_t next = 0;
        float wait = 0;
        bool loop = false;
        bool done = true;
    };
    struct UnitRt {
        bool alive = true;
        int hp = 0;
        float x = 0, y = 0;  // relative to the holder
        float flash = 0;
        std::string sprite;
    };
    struct EnemyRt {
        const RailEnemyDef *def = nullptr;
        const EnemyTemplate *tmpl = nullptr;
        int state = 0;  // 0 waiting for trigger, 1 delay, 2 active, 3 gone
        float delay = 0;
        bool follow = true;  // holder sits on the camera
        size_t chain = 0;
        const Clip *clip = nullptr;
        float t = 0, age = 0;
        size_t next_event = 0;
        float goaway = -1;  // >= 0: a miniboss leaving the screen
        std::vector<UnitRt> units;
    };
    // A power-up box or an ejected helper, both picked up by touching them.
    struct Item {
        const GameData::Assistant *as = nullptr;
        std::string sprite;
        float x = 0, y = 0, vx = 0, vy = 0, w = 0.8f, h = 0.8f, cw = 1, ch = 1.38f;
        float age = 0;
        bool ejected = false;
    };
    struct Helper {
        const GameData::Assistant *as = nullptr;
        std::string sprite;
        float x = 0, y = 0;    // local to the camera
        float fx = 0, fy = 0;  // where it flew in from
        float slide = 0;       // seconds since pickup
        float cd = 0;
        int target = -1;       // enemy index of the laser's target
        float retarget = 0;
    };
    struct HelperShot {
        const GameData::Assistant *as;
        float x, y, vx, vy, rot;
    };
    struct Volley {
        int enemy, attack, left;
        float timer;
    };
    struct Bullet {
        float x, y, vx, vy, speed, min_speed;
        bool red;
        float age;
    };
    // A player shot of the bike's pattern; beams are its "lives".
    struct Shot {
        float x, y, vx, vy;
        int beams;
        int kind;  // bike
        float age;
        const void *last_hit;  // magnetic shots fly on through an enemy
        int last_cloth;        // unused (kept for the brace initialisers)
        // shots pierce the clothes: every garment they cross is hit once
        int cloth_hit[6] = {};
        int ncloth = 0;
        int cone = -1;  // spread shot: the five beams are one BulletPlayer_FJ_Cone
        int beam = 0;   // which of the five (0 left .. 4 right)
        // magnetic shot: enemies that entered its circle, and their pushes
        const void *seen[8] = {};
        int nseen = 0;
        float push_t[4] = {};
        float push_dir[4] = {};
        float len = 0, wid = 0, rot = 0;  // spread shot: size and turn of this beam
    };
    struct Ball {
        float x, y, vx, vy, age, hit_cd;
        int bounces;
        // PlayerSpecial_Ball: hits every enemy part and garment once when it
        // flies into it, and pierces all of them
        const void *seen[48] = {};
        int nseen = 0;
        int cloth_hit[8] = {};
        int ncloth = 0;
        // the last 0.5 s of the path, newest first
        static constexpr int kTrail = 40;
        float trail_x[kTrail] = {}, trail_y[kTrail] = {}, trail_t[kTrail] = {};
        int ntrail = 0;
    };
    // Particles of the specials: the energy ball, the letters' trails, the
    // speed lines of the glitch (camera-local units)
    struct Puff {
        float x, y, vx, vy, life, max_life, size, rot;
        unsigned color;
        float alpha;
        const char *sprite;
    };
    std::vector<Puff> puffs_;
    // BulletPlayer_FJ_Cone: 5 beams (one bit each); every garment its box
    // flies into takes one hit and costs the outermost right beam
    struct Cone {
        unsigned beams = 0;
        int cloth_hit[6] = {};
        int ncloth = 0;
    };
    Cone cones_[64];
    int cone_next_ = 0;
    float glitch_emit_ = 0;
    float glitch_fx_t_ = -1;  // the 0.5 s picture glitch when the speed glitch goes on or off
    void update_puffs(float dt);
    void draw_puffs();
    void update_waifu(float dt);
    void draw_waifu();
    void draw_special_bar();
    bool waifu_cleared_ = false, waifu_ring_ = false;
    bool bomb_hearts_ = false;
    // PlayerSpecialSummerSale: the bomb of the bonus girls 3, 6 and 10 (money
    // rain over the whole screen, 1.5 s)
    bool money_ = false;
    float money_t_ = -1;
    float money_emit_ = 0;
    void update_money(float dt);
    void kill_all_normal();  // the ring of the waifu special: hearts around the screen centre
    struct Coin {
        float x, y, vx, vy, age;
    };
    struct Spark {
        float x, y, vx, vy, life, max_life;
        unsigned color;
        float size;
    };
    struct PartRt {
        int hp = 0, max_hp = 1;
        bool alive = true;
        float flash = 0;
        bool seen = false;  // hit once: the sight and the HP number show
        float grow = 0;     // sight size 0..1 of the collider
        float shake = 0;    // the number jitters after a hit
    };
    // floating "+500" of a collected star
    struct PointText {
        float x, y, age;
        int value;
    };
    std::vector<PointText> point_texts_;
    // ExplosionBurstHD (sheet Explosion2 4 x 2, glow), clothes particles
    struct Boom {
        int kind;  // 0 explosion, 1 glow, 2 clothes particle
        float x, y, vx, vy, delay, age, life, size, rot, spin, gravity;
    };
    std::vector<Boom> booms_;
    // Special bomb: white flash, a ring of 24 drops grows from the bike in
    // 1.5 s and blows up every normal enemy it touches (PlayerBomb)
    float bomb_t_ = -1, bomb_x_ = 0, bomb_y_ = 0;
    bool bomb_second_clear_ = false;
    float bomb_radius() const;
    void update_bomb(float dt);
    void draw_bomb();
    void burst(float x, float y, bool miniboss);
    void cloth_burst(float x, float y, bool big);
    void update_booms(float dt);
    void draw_booms();

    Assets &assets_;
    const GameData &data_;
    const StageDef *st_ = nullptr;
    GameData::Difficulty diff_;
    int diff_index_ = 1;

    Phase phase_ = Intro;
    float phase_time_ = 0;
    float time_ = 0;
    bool paused_ = false;
    bool loading_ = false;  // pictures still decoding in the background (loading screen)
    float loading_t_ = 0;
    void draw_loading();
    // pause menu (Pause_Main of hud.json): 0 speed, 1 deadzone, 2 resume,
    // 3 restart, 4 controls, 5 quit; confirm -1 or 0 no / 1 yes
    int pause_choice_ = 2;
    int pause_confirm_ = -1;
    bool pause_controls_ = false;
    float pause_t_ = 0;
    UiNode *pause_root_ = nullptr;
    // Events/Transition_Main: black curtain, READY? and GO! banners
    UiNode *trans_root_ = nullptr;
    bool ready_voice_ = false;
    Result update_pause(const Input &in);
    void draw_pause();
    void draw_pause_fallback();
    bool gallery_ = false;

    float cam_x_ = 0, cam_y_ = 0;
    Mover mover_;

    float px_ = 0, py_ = -2.5f;
    float pvx_ = 0;
    int lives_ = 3;
    float dead_timer_ = 0;
    float invuln_ = 0;
    bool player_visible_ = false;
    float fire_cd_ = 0;

    int score_ = 0;
    int stars_ = 0;
    int total_enemy_score_ = 0;
    float special_ = 0;
    int charges_ = 0;
    Options opts_;
    bool slow_on_ = false, glitch_on_ = false;
    float glitch_lock_ = 0;
    float waifu_t_ = -1;  // love letter on screen
    float ready_t_ = 0;   // "special ready"
    std::vector<Ball> balls_;
    float flash_screen_ = 0;
    float shake_ = 0;

    std::vector<EnemyRt> enemies_;
    std::vector<Volley> volleys_;
    std::vector<Bullet> bullets_;
    std::vector<Shot> shots_;
    std::vector<Coin> coins_;
    std::vector<Spark> sparks_;
    std::vector<PartRt> groups_, pieces_;
    std::set<std::string> hidden_paths_;
    int boss_enemy_ = -1;
    std::vector<Item> items_;
    std::vector<int> powerup_state_;  // 0 waiting, 1 released
    Helper helpers_[2];
    int socket_ = 0;
    float pickup_lock_ = 0;
    std::vector<HelperShot> helper_shots_;
    std::string pickup_text_;
    unsigned pickup_color_ = 0xFFFFFFFF;
    float pickup_timer_ = 0;
    std::vector<int> spawn_point_;  // chosen point per MinibossSpawnPoints group, -1 used
    std::vector<bool> away_done_;
    unsigned rng_ = 0x2545F491u;

    std::map<std::string, int> sounds_;

    // The original HUD (stages/hud.json), drawn by a Ui of its own.
    std::unique_ptr<Ui> hud_;
    UiNode *hud_root_ = nullptr, *hud_skip_ = nullptr;
    UiNode *hud_node(const std::string &path);
    std::map<std::string, UiNode *> hud_nodes_;
    void setup_hud();

    // The boss warning of the original (stages/warning.json, WarningBoss_Main):
    // 5 s at the last waypoint, over the start of the boss fight.
    std::unique_ptr<Ui> warn_ui_;
    UiNode *warn_root_ = nullptr, *warn_ = nullptr, *warn_city_ = nullptr;
    float warn_t_ = -1, warn_x_ = 0, warn_y_ = 0;
    std::string warn_music_;  // boss music, starts when the warning ends
    void start_warning();
    void update_warning(float dt, const Input &in);
    void draw_original_hud();

    // helpers
    float rnd();
    int sound(const std::string &keyword);
    void play(const std::string &keyword, float volume = 1.0f);
    std::string music_path(const std::string &keyword);
    void play_random_music(const std::string &prefix, int count);  // one of prefix0..count-1
    const Texture *tex(const std::string &name);
    void preload();
    std::vector<std::string> stage_pictures(const StageDef *st) const;
    void sprite(const std::string &name, float sx, float sy, float w, float h, float rot_deg, unsigned color,
                bool flip = false, bool whole = true);
    // whole: w x h is Unity's rectangle, the cut border included; false: the
    // size of the picture itself (particles, sizes taken from the texture)
    void sprite(const Texture *t, float sx, float sy, float w, float h, float rot_deg, unsigned color, bool flip = false,
                bool whole = true);
    // After a hit: the ship as a cyan shape in a pink ring with a spark.
    const Texture *cyan_ship(const std::string &name);
    std::map<std::string, Texture> cyan_;
    void free_cyan();
    void draw_shield();
    bool shield_ = false;  // back after a hit (not the short time after GO!)
    // SPEED GLITCH: the scene goes into a texture first and then to the
    // screen with its colours apart, and torn while the effect starts or ends.
    vita2d_texture *scene_ = nullptr;
    bool scene_failed_ = false;
    bool scene_begin();
    void scene_end();
    void draw_bullets();

    void set_path(const std::vector<Waypoint> &path, bool loop);
    void move_camera(float dt, float speed_mult);
    void enter(Phase p);

    void update_player(float dt, const Input &in);
    void update_shots(float dt);
    void update_enemies(float dt);
    void update_bullets(float dt);
    void update_coins(float dt);
    void update_sparks(float dt);
    void start_enemy(EnemyRt &e);
    void play_clip(EnemyRt &e, const std::string &name);
    void enemy_event(int index, const ClipEvent &ev);
    void fire(int enemy, int attack);
    void kill_unit(EnemyRt &e, UnitRt &u, bool give_coins);
    void bullets_to_coins();
    void explode(float x, float y, float size, unsigned color);
    bool unit_local(const EnemyRt &e, const UnitRt &u, float &x, float &y) const;
    void hurt_player();
    void use_special();
    void special_gained();
    void update_specials(float dt);
    void update_balls(float dt);
    float damage_mult() const { return glitch_on_ ? 2.0f : 1.0f; }
    // the bike's ship sprites (game.json's when the bike's are missing) and shot
    std::vector<std::string> ship_idle_, ship_left_, ship_right_;
    std::string shot_sprite_;
    void update_items(float dt);
    void update_helpers(float dt, bool shooting);
    void update_helper_shots(float dt);
    void add_helper(const GameData::Assistant *as, const std::string &sprite);
    void eject_helper(Helper &h);
    void spawn_minibosses();
    bool hit_enemy(float x, float y, float hw, float hh, int damage);

    bool group_open(const GroupDef &g) const;   // its own collider is active
    bool piece_open(const GroupDef &g, const PieceDef &p) const;
    bool deps_done(const GroupDef &g) const;
    // Damages the open garment part at (wx, wy); returns its key (piece id, or
    // 100000 + group id) or -1. A part with the key skip is not hit again.
    // Damages the first open garment at the point; returns its id (pieces
    // 0.., groups 100000+) or -1. Ids in skip[0..nskip) are passed over.
    int hit_clothes(float wx, float wy, int skip = -1, int damage = 0);
    // hw, hh: half size of the shot's box around wx, wy (0: only the point)
    int hit_clothes(float wx, float wy, const int *skip, int nskip, int damage, float hw = 0, float hh = 0);
    void draw_ball(const Ball &b, bool ghosts);
    void finish_results();

    float sx(float local_x) const;
    float sy(float local_y) const;
    float wx(float world_x) const { return sx(world_x - cam_x_); }
    float wy(float world_y) const { return sy(world_y - cam_y_); }

    void draw_background();
    void draw_girl();
    void draw_reticles();
    void draw_enemies();
    void draw_player();
    void draw_items();
    void draw_hud();
    void draw_overlay();
};
