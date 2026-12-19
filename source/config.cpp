#include "config.hpp"

#include "common.hpp"
#include "json.hpp"

static float fnum(const Json &j, float fallback) {
    return static_cast<float>(j.num(fallback));
}

bool GameConfig::load(std::string &error) {
    std::string text;
    std::string path = data_path("levels.json");
    if (!read_file(path, text)) {
        error = "Missing " + path;
        return false;
    }
    std::string parse_error;
    Json root = Json::parse(text, &parse_error);
    if (!root.is_object()) {
        error = "levels.json is broken: " + parse_error;
        return false;
    }

    const Json &ui = root["ui"];
    title_background = ui["title_background"].str();
    title_logo = ui["title_logo"].str();
    menu_music = ui["menu_music"].str();
    crosshair = ui["crosshair"].str();

    const Json &sfx = root["sounds"];
    sfx_shot = sfx["shot"].str();
    sfx_hit = sfx["hit"].str();
    sfx_break = sfx["break"].str();
    sfx_explode = sfx["explode"].str();
    sfx_hurt = sfx["hurt"].str();
    sfx_clear = sfx["clear"].str();
    sfx_menu = sfx["menu"].str();

    player_hp = root["player"]["hp"].integer(5);
    if (player_hp < 1) player_hp = 1;

    for (const Json &e : root["enemies"].items()) {
        EnemyDef d;
        d.sprite = e["sprite"].str();
        d.shot_sprite = e["shot_sprite"].str();
        d.hp = e["hp"].integer(d.hp);
        d.speed = fnum(e["speed"], d.speed);
        d.fire_every = fnum(e["fire_every"], d.fire_every);
        d.score = e["score"].integer(d.score);
        d.size = fnum(e["size"], d.size);
        enemies.push_back(d);
    }
    if (enemies.empty()) enemies.push_back(EnemyDef());  // placeholder drone

    for (const Json &l : root["levels"].items()) {
        LevelDef d;
        d.name = l["name"].str("Stage " + std::to_string(levels.size() + 1));
        d.background = l["background"].str();
        d.music = l["music"].str();
        d.waifu = l["waifu"].str();
        d.reveal = l["reveal"].str();
        d.waifu_scale = fnum(l["waifu_scale"], d.waifu_scale);
        d.waifu_x = fnum(l["waifu_x"], d.waifu_x);
        for (const Json &layer : l["layers"].items()) {
            LayerDef ld;
            ld.sprite = layer["sprite"].str();
            ld.x = fnum(layer["x"], 0.0f);
            ld.y = fnum(layer["y"], 0.0f);
            ld.hp = layer["hp"].integer(ld.hp);
            if (!ld.sprite.empty()) d.layers.push_back(ld);
        }
        for (const Json &idx : l["enemies"].items()) {
            int i = idx.integer(-1);
            if (i >= 0 && i < static_cast<int>(enemies.size())) d.enemies.push_back(i);
        }
        d.spawn_every = fnum(l["spawn_every"], d.spawn_every);
        d.max_enemies = l["max_enemies"].integer(d.max_enemies);
        d.kill_goal = l["kill_goal"].integer(d.kill_goal);
        if (d.layers.empty() && d.kill_goal <= 0) d.kill_goal = 15;
        levels.push_back(d);
    }
    if (levels.empty()) {
        error = "levels.json has no levels";
        return false;
    }
    log_printf("levels.json: %u levels, %u enemy types", static_cast<unsigned>(levels.size()),
               static_cast<unsigned>(enemies.size()));
    return true;
}
