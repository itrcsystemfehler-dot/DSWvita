// One stage of the shooting gallery: aim with the stick or the touch screen,
// shoot the armour layers off the stage character, shoot down the drones and
// their incoming shots before they reach you.
#pragma once

#include <vector>

#include "assets.hpp"
#include "config.hpp"
#include "input.hpp"

struct Sfx {
    int shot = -1, hit = -1, brk = -1, explode = -1, hurt = -1, clear = -1, menu = -1;
};

class Game {
public:
    enum Result { Running, Cleared, Failed, Quit };

    Game(Assets &assets, const GameConfig &cfg, const Sfx &sfx);

    void start(int level);
    Result update(float dt, const Input &in);
    void draw();

    int score() const { return score_; }
    int level() const { return level_; }

private:
    struct Layer {
        const LayerDef *def;
        int hp;
        float flash;
        bool alive;
    };
    struct Enemy {
        const EnemyDef *def;
        float x, y, tx, ty;
        int hp;
        float fire_timer;
        float flash;
    };
    struct Shot {  // incoming enemy shot, grows until it hits the player
        float x, y;
        float age, life;
        std::string sprite;
    };
    struct Spark {
        float x, y, vx, vy, life;
        unsigned color;
    };

    Assets &assets_;
    const GameConfig &cfg_;
    Sfx sfx_;
    const LevelDef *def_ = nullptr;
    int level_ = 0;

    std::vector<Layer> layers_;
    std::vector<Enemy> enemies_;
    std::vector<Shot> shots_;
    std::vector<Spark> sparks_;

    float aim_x_ = 0, aim_y_ = 0;
    float fire_cooldown_ = 0;
    float muzzle_ = 0;
    float spawn_timer_ = 0;
    float time_ = 0;
    float hurt_flash_ = 0;
    float shake_ = 0;
    float end_timer_ = 0;
    int hp_ = 0;
    int kills_ = 0;
    int score_ = 0;
    bool paused_ = false;
    int pause_choice_ = 0;
    Result ending_ = Running;
    unsigned rng_ = 0x1234567;

    // Waifu placement on screen.
    float wx_ = 0, wy_ = 0, wscale_ = 1;

    float rnd();
    void layout_waifu();
    void fire();
    void spawn_enemy();
    void burst(float x, float y, unsigned color, int count);
    bool layers_done() const;
    bool goal_reached() const;
    void draw_hud();
    void draw_crosshair();
};
