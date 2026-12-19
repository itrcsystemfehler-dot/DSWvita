// levels.json: maps the extracted assets onto the port's gameplay.
// The extractor writes a first draft; it is plain text and can be edited
// by hand on the memory card (ux0:data/DeepSpaceWaifu/levels.json).
#pragma once

#include <string>
#include <vector>

struct LayerDef {
    std::string sprite;
    float x = 0.0f, y = 0.0f;  // top-left, in pixels of the waifu base image
    int hp = 30;
};

struct EnemyDef {
    std::string sprite;
    std::string shot_sprite;
    int hp = 3;
    float speed = 120.0f;     // pixels per second
    float fire_every = 2.5f;  // seconds between shots
    int score = 100;
    float size = 96.0f;       // drawn size of the longer side, screen pixels
};

struct LevelDef {
    std::string name;
    std::string background;
    std::string music;
    std::string waifu;        // base image, drawn behind the layers
    std::string reveal;       // optional image shown in the gallery / on clear
    float waifu_scale = 1.0f; // 1.0 = full screen height
    float waifu_x = 0.62f;    // horizontal centre, 0..1 of the screen
    std::vector<LayerDef> layers;
    std::vector<int> enemies; // indices into GameConfig::enemies; empty = all
    float spawn_every = 2.0f;
    int max_enemies = 4;
    int kill_goal = 0;        // 0 = only the layers count
};

struct GameConfig {
    std::string title_background;
    std::string title_logo;
    std::string menu_music;
    std::string crosshair;
    std::string sfx_shot;
    std::string sfx_hit;
    std::string sfx_break;
    std::string sfx_explode;
    std::string sfx_hurt;
    std::string sfx_clear;
    std::string sfx_menu;
    int player_hp = 5;
    std::vector<EnemyDef> enemies;
    std::vector<LevelDef> levels;

    bool load(std::string &error);
};
