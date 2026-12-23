// Stage data of the original game, converted from the scenes by
// tools/stages/dsw_stages.py and copied to ux0:data/DeepSpaceWaifu/stages/.
//
// Everything is in the units of the stage's world-space canvas (y up), the
// same units the PC game uses: the camera sees 16 x 9 of them.
#pragma once

#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "json.hpp"

struct Box {
    float cx = 0, cy = 0, w = 0, h = 0;
    bool valid = false;
    bool contains(float x, float y, float grow = 0.0f) const {
        return valid && x >= cx - w / 2 - grow && x <= cx + w / 2 + grow && y >= cy - h / 2 - grow &&
               y <= cy + h / 2 + grow;
    }
    bool overlaps(const Box &o) const {
        return valid && o.valid && std::fabs(cx - o.cx) * 2 <= w + o.w && std::fabs(cy - o.cy) * 2 <= h + o.h;
    }
};

// One Image of the scene: a sprite (or a solid colour when sprite is empty)
// stretched over a rectangle.
struct DrawItem {
    std::string sprite;
    std::string path;
    float cx = 0, cy = 0, w = 0, h = 0, rot = 0;
    unsigned color = 0xFFFFFFFF;  // RGBA8 (vita2d byte order)
    bool flip = false;
    int group = -1, piece = -1;
};

struct PieceDef {
    int id = 0;
    std::string name;
    int hp = 0;
    Box col;
    std::string skirt_to_disable;  // path of the animated skirt image hidden by this piece
};

struct GroupDef {
    int id = 0;
    std::string name;
    int hp = 0;
    Box col;
    std::vector<int> depends;  // groups that must be gone before this one can be hit
    bool under = false;        // underwear: only in the boss phase
    bool end_game = false;
    bool date_over_on_gentleman = false;
    std::string sprite, flash_sprite;
    std::vector<PieceDef> pieces;
};

struct Waypoint {
    float x = 0, y = 0;
    float speed = 1;  // canvas units per second
    float wait = 0;
    bool active_boss = false;
};

struct AttackDef {
    std::string unit;  // path of the unit that fires it
    float ox = 0, oy = 0;  // offset from that unit
    bool red = true;
    int count = 1;
    float off_angle = 0;  // degrees between bullets
    bool aimed = false;
    bool volley = false;
    int volley_count = 1;
    float interval = 0.1f;
    bool fast = false;
};

struct UnitDef {
    std::string path;
    float ox = 0, oy = 0;  // anchored position relative to the enemy holder
    std::string sprite;
    float sx = 0, sy = 0, sw = 1, sh = 1;  // sprite rect relative to the unit
    unsigned color = 0xFFFFFFFF;
    bool flip = false;
    bool shadow = false;
    Box col;  // relative to the unit
    int hp = 1000;
    int score = 0;
    bool boss = false;
    bool stopped = false;  // stays in the world instead of following the camera
};

struct EnemyTemplate {
    std::string type;
    std::vector<UnitDef> units;
    std::vector<AttackDef> attacks;
    std::vector<std::string> chain;  // clip names, played in order
    bool chain_loops = false;        // last clip loops back
};

struct RailEnemyDef {
    std::string name, type;
    int phase = 0;  // 0 level, 1 boss, 2 summoned (not used yet)
    float cx = 0, cy = 0;
    Box trigger;
    float delay = 0;
    int tmpl = -1;
    bool boss = false, miniboss = false;
    bool stopped = false;
};

struct PowerUpDef {
    std::string type, sprite;
    int phase = 0;  // 0 level, 1 boss
    float cx = 0, cy = 0, w = 0.8f, h = 0.8f;
    float col_w = 1.0f, col_h = 1.38f;
    Box trigger;
};

// MinibossSpawnPoints: one random point of each group summons a miniboss.
struct MinibossSpawnDef {
    std::vector<std::pair<float, float>> points;
};

struct CurveKey {
    float t, v, in, out;
};

struct Curve {
    std::vector<CurveKey> keys;
    bool empty() const { return keys.empty(); }
    float eval(float t) const;
};

struct ClipTrack {
    Curve x, y;
    std::vector<std::pair<float, std::string>> sprites;
};

struct ClipEvent {
    float t;
    std::string fn;
    int ival;
    std::string sval;
};

struct Clip {
    float length = 1;
    bool loop = false;
    std::map<std::string, ClipTrack> tracks;
    std::vector<ClipEvent> events;
};

struct StageDef {
    int index = 0;
    std::string girl_name;
    std::string preview;  // largest image of the girl, for the stage list
    float cam_x = 0, cam_y = 0;
    std::vector<Waypoint> intro, level, boss;
    float free_min_x = 0, free_min_y = 0, free_max_x = 0, free_max_y = 0, free_speed = 10;
    // background colour cycle (BackgroundLerpColor)
    std::vector<std::pair<float, unsigned>> bg_gradient;
    float bg_duration = 5;
    std::vector<DrawItem> girl_draw;
    std::vector<GroupDef> groups;
    int group_count = 0;  // highest group id + 1 (ids of switched-off groups are skipped)
    int piece_count = 0;
    std::vector<EnemyTemplate> templates;
    std::vector<RailEnemyDef> enemies;
    std::vector<PowerUpDef> powerups;
    std::vector<MinibossSpawnDef> miniboss_spawns;
    std::vector<Box> miniboss_away;  // Trigger_DeactiveEnemyMiniboss
    std::string boss_music;

    bool load(const std::string &path, std::string &error);
};

// game.json + anims.json: data shared by all stages.
struct GameData {
    std::vector<std::string> ship_idle, ship_left, ship_right, ship_down;
    float ship_w = 1.035f, ship_h = 1.593f;
    float player_speed = 10;
    float min_x = -7.9f, max_x = 7.9f, min_y = -4.1f, max_y = 3.0f;
    float fire_rate = 0.04f;
    std::string bullet_sprite = "SHOOT_PERSEGUIDOR_PLAYER";
    std::string enemy_bullet_sprite = "SHOOT_3";
    std::vector<std::string> enemy_bullet_frames;
    std::string coin_sprite = "star_1";
    std::string reticle_sprite = "mira";
    std::string star_empty = "STAR_BAR_EMPTY", star_full = "STAR_BAR";
    std::string special_bar = "BAR_FILL_UPLOAD";
    struct Difficulty {
        std::string name, icon;
        int lives = 4;
        float points = 1;
    };
    std::vector<Difficulty> difficulty;
    std::map<std::string, std::string> sound_clips;  // SoundManager keyword -> clip name
    std::map<std::string, std::string> music_clips;  // MenuSound, GameSound0, BossSound, EndBoss0 ...
    int end_boss_tracks = 0;                         // EndBoss0..n-1: SoundManager.arrEndbossClips
    std::map<std::string, Clip> clips;
    // PlayerAssistent: helpers that fly beside the ship after a power-up.
    struct Assistant {
        std::string name;          // Missile, Laser, MachineGun, SaberRay
        std::string text;          // pickup text
        unsigned text_color = 0xFFFFFFFF;
        std::string voice, shoot_sound;
        float fire_rate = 0;
        std::string bullet_sprite;
        float bullet_w = 0.3f, bullet_h = 0.6f, bullet_rot = 0;
        unsigned bullet_color = 0xFFFFFFFF;
        // the rocket's smoke trail (MissileTrailHD), drawn behind the shot
        std::string trail_sprite;
        float trail_w = 0, trail_h = 0, trail_rot = 0;
        unsigned trail_color = 0xFFFFFFFF;
        float bullet_speed = 30;
        float col_w = 0.3f, col_h = 0.4f;
        int damage = 1000;  // DamageManager value of the bullet
        bool hits_cloth = false;
    };
    std::vector<Assistant> assistants;
    const Assistant *assistant(const std::string &type) const;  // matched by name, case-insensitive

    bool load(const std::string &dir, std::string &error);
    const Clip *clip(const std::string &name) const;
};

// Same rule as the extractor uses for file names (safe_name in dsw_extract.py).
std::string safe_name(const std::string &name);
unsigned json_color(const Json &c, unsigned fallback = 0xFFFFFFFF);
