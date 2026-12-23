#include "stage.hpp"

#include <cstring>

#include <algorithm>
#include <set>
#include <cmath>

#include "common.hpp"

namespace {

float f(const Json &j, float fallback = 0.0f) { return static_cast<float>(j.num(fallback)); }

Box box_of(const Json &c) {
    Box b;
    if (!c.is_object()) return b;
    const Json &size = c["size"];
    if (size.is_array()) {
        b.w = f(size[0]);
        b.h = f(size[1]);
    } else if (c.has("radius")) {
        b.w = b.h = f(c["radius"]) * 2;
    } else {
        return b;
    }
    b.cx = f(c["center"][0]);
    b.cy = f(c["center"][1]);
    b.valid = b.w > 0 && b.h > 0;
    return b;
}

DrawItem draw_item(const Json &j) {
    DrawItem d;
    d.sprite = j["sprite"].str();
    d.path = j["path"].str();
    d.cx = f(j["center"][0]);
    d.cy = f(j["center"][1]);
    d.w = f(j["size"][0]);
    d.h = f(j["size"][1]);
    d.rot = f(j["rot"]);
    d.color = json_color(j["color"]);
    d.flip = j["flip"].boolean(false);
    d.group = j["group"].integer(-1);
    d.piece = j["piece"].integer(-1);
    return d;
}

bool starts_with(const std::string &s, const std::string &prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

void read_waypoints(const Json &list, std::vector<Waypoint> &out) {
    for (const Json &w : list.items()) {
        Waypoint p;
        p.x = f(w["pos"][0]);
        p.y = f(w["pos"][1]);
        p.speed = f(w["speed_canvas"], f(w["speed"], 1.0f));
        if (p.speed <= 0) p.speed = 1;
        p.wait = f(w["wait"]);
        p.active_boss = w["activeBoss"].boolean(false);
        out.push_back(p);
    }
}

Curve curve_from_keys(const Json &keys) {
    Curve c;
    for (const Json &k : keys.items()) {
        if (k[1].is_null()) continue;
        c.keys.push_back({f(k[0]), f(k[1]), f(k[2]), f(k[3])});
    }
    return c;
}

// pos is [[t, x, y], ...] with null for an axis that is not animated.
Curve linear_curve(const Json &pos, int axis) {
    Curve c;
    for (const Json &k : pos.items()) {
        if (k[axis].is_null()) continue;
        c.keys.push_back({f(k[0]), f(k[axis]), 0, 0});
    }
    for (size_t i = 0; i + 1 < c.keys.size(); i++) {
        float dt = c.keys[i + 1].t - c.keys[i].t;
        float slope = dt > 0 ? (c.keys[i + 1].v - c.keys[i].v) / dt : 0;
        c.keys[i].out = slope;
        c.keys[i + 1].in = slope;
    }
    return c;
}

Clip read_clip(const Json &j) {
    Clip c;
    c.length = std::max(0.01f, f(j["length"], 1.0f));
    c.loop = j["loop"].boolean(false);
    for (const auto &kv : j["tracks"].members()) {
        const Json &t = kv.second;
        ClipTrack tr;
        if (t.has("pos")) {
            const Json &curves = t["curves"];
            tr.x = curves.has("x") ? curve_from_keys(curves["x"]) : linear_curve(t["pos"], 1);
            tr.y = curves.has("y") ? curve_from_keys(curves["y"]) : linear_curve(t["pos"], 2);
        }
        for (const Json &s : t["sprites"].items()) tr.sprites.push_back({f(s[0]), s[1].str()});
        if (tr.x.empty() && tr.y.empty() && tr.sprites.empty()) continue;
        c.tracks[kv.first] = tr;
    }
    for (const Json &e : j["events"].items()) {
        c.events.push_back({f(e[0]), e[1].str(), e[3].integer(0), e[4].str()});
    }
    std::sort(c.events.begin(), c.events.end(),
              [](const ClipEvent &a, const ClipEvent &b) { return a.t < b.t; });
    return c;
}

EnemyTemplate read_template(const Json &t) {
    EnemyTemplate tp;
    tp.type = t["type"].str();
    const Json &draw = t["draw"];
    for (const Json &u : t["units"].items()) {
        UnitDef d;
        d.path = u["path"].str();
        d.ox = f(u["center"][0]);
        d.oy = f(u["center"][1]);
        d.hp = u["hp"].integer(1000);
        d.score = u["score"].integer(0);
        d.boss = u["boss"].boolean(false);
        d.shadow = u["shadow"].boolean(false);
        d.stopped = u["stoppedInStage"].boolean(false);
        d.sprite = u["sprite"].str();
        Box c = box_of(u["collider"]);
        if (c.valid) {
            c.cx -= d.ox;
            c.cy -= d.oy;
        } else {
            c = {0, 0, 1, 1, true};
        }
        d.col = c;
        d.sw = d.sh = 1;
        // The unit's own image: first non-shadow image under it.
        for (const Json &it : draw.items()) {
            std::string p = it["path"].str();
            if (p != d.path && !starts_with(p, d.path + "/")) continue;
            std::string name = it["name"].str();
            std::string lname = name;
            std::transform(lname.begin(), lname.end(), lname.begin(), ::tolower);
            if (lname.find("shadow") != std::string::npos) continue;
            if (it["sprite"].str().empty() || !it["active"].boolean(true)) continue;
            d.sprite = it["sprite"].str();
            d.sx = f(it["center"][0]) - d.ox;
            d.sy = f(it["center"][1]) - d.oy;
            d.sw = f(it["size"][0], 1);
            d.sh = f(it["size"][1], 1);
            d.color = json_color(it["color"]);
            d.flip = it["flip"].boolean(false);
            break;
        }
        tp.units.push_back(d);
    }
    for (const Json &a : t["attack"].items()) {
        AttackDef d;
        std::string path = a["path"].str();
        const UnitDef *owner = nullptr;
        for (const UnitDef &u : tp.units) {
            if ((path == u.path || starts_with(path, u.path + "/")) &&
                (!owner || u.path.size() > owner->path.size()))
                owner = &u;
        }
        if (!owner && !tp.units.empty()) owner = &tp.units[0];
        d.unit = owner ? owner->path : "";
        d.ox = f(a["center"][0]) - (owner ? owner->ox : 0);
        d.oy = f(a["center"][1]) - (owner ? owner->oy : 0);
        d.red = a["color"].str("red") != "blue";
        d.count = std::max(1, static_cast<int>(std::lround(a["count"].num(1))));
        d.off_angle = f(a["offAngle"], 15);
        d.aimed = a["aimed"].boolean(false);
        d.volley = a["volley"].boolean(false);
        d.volley_count = std::max(1, a["volley_count"].integer(1));
        d.interval = std::max(0.02f, f(a["intervalShot"], 0.1f));
        d.fast = a["fast"].boolean(false);
        tp.attacks.push_back(d);
    }
    for (const Json &s : t["anim_chain"]["states"].items()) {
        if (s.has("loop_to")) {
            tp.chain_loops = true;
            continue;
        }
        std::string clip = s["clips"][0].str();
        if (!clip.empty()) tp.chain.push_back(clip);
    }
    return tp;
}

}  // namespace

std::string safe_name(const std::string &name) {
    std::string out;
    bool in_bad = false;
    for (char ch : name) {
        unsigned char c = static_cast<unsigned char>(ch);
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
                  c == '.' || c == '-';
        if (ok) {
            out += ch;
            in_bad = false;
        } else if (!in_bad) {
            out += '_';
            in_bad = true;
        }
    }
    size_t a = out.find_first_not_of("._");
    if (a == std::string::npos) return "unnamed";
    size_t b = out.find_last_not_of("._");
    out = out.substr(a, b - a + 1);
    if (out.size() > 80) out.resize(80);
    return out;
}

unsigned json_color(const Json &c, unsigned fallback) {
    if (!c.is_array() || c.size() < 3) return fallback;
    auto ch = [&](size_t i, float def) {
        float v = static_cast<float>(c[i].num(def));
        v = std::min(1.0f, std::max(0.0f, v));
        return static_cast<unsigned>(std::lround(v * 255.0f));
    };
    return ch(0, 1) | (ch(1, 1) << 8) | (ch(2, 1) << 16) | (ch(3, 1) << 24);
}

float Curve::eval(float t) const {
    if (keys.empty()) return 0;
    if (t <= keys.front().t) return keys.front().v;
    if (t >= keys.back().t) return keys.back().v;
    for (size_t i = 0; i + 1 < keys.size(); i++) {
        const CurveKey &a = keys[i], &b = keys[i + 1];
        if (t > b.t) continue;
        float dt = b.t - a.t;
        if (dt <= 0) return b.v;
        // Unity writes an infinite tangent for stepped keys.
        if (std::fabs(a.out) > 1e8f || std::fabs(b.in) > 1e8f) return a.v;
        float s = (t - a.t) / dt;
        float s2 = s * s, s3 = s2 * s;
        return (2 * s3 - 3 * s2 + 1) * a.v + (s3 - 2 * s2 + s) * a.out * dt + (-2 * s3 + 3 * s2) * b.v +
               (s3 - s2) * b.in * dt;
    }
    return keys.back().v;
}

bool StageDef::load(const std::string &path, std::string &error) {
    std::string text;
    if (!read_file(path, text)) {
        error = "Missing " + path;
        return false;
    }
    std::string perr;
    Json j = Json::parse(text, &perr);
    text.clear();
    if (!j.is_object()) {
        error = path + " is broken: " + perr;
        return false;
    }
    index = j["index"].integer(0);
    girl_name = j["girl_name"].str("Stage " + std::to_string(index + 1));
    cam_x = f(j["camera"]["start"][0]);
    cam_y = f(j["camera"]["start"][1]);
    read_waypoints(j["waypoints"]["intro"], intro);
    read_waypoints(j["waypoints"]["level"], level);
    read_waypoints(j["waypoints"]["boss"], boss);

    const Json &fs = j["free_scroll"];
    free_min_x = f(fs["min"][0], cam_x - 5);
    free_min_y = f(fs["min"][1], cam_y - 20);
    free_max_x = f(fs["max"][0], cam_x + 5);
    free_max_y = f(fs["max"][1], cam_y + 5);
    free_speed = f(fs["speed"], 10);
    if (free_min_x > free_max_x) std::swap(free_min_x, free_max_x);
    if (free_min_y > free_max_y) std::swap(free_min_y, free_max_y);

    for (const Json &b : j["background"].items()) {
        const Json &g = b["lerp_color"]["gradient"]["color_keys"];
        if (!g.is_array()) continue;
        for (const Json &k : g.items()) {
            Json c = Json::make_array();
            for (int i = 1; i <= 3; i++) c.push(k[i]);
            c.push(Json::from(1.0));
            bg_gradient.push_back({f(k[0]), json_color(c)});
        }
        bg_duration = std::max(0.1f, f(b["lerp_color"]["duration"], 5));
        break;
    }

    const Json &girl = j["girl"];
    float best_area = 0;
    // Nude patch: the original hides the censor overlays (child "Patch" of the
    // girl, GirlCheckNude) when its patch file is there, and swaps a few
    // variants (GirlCheckNudeGameObject). Stage files that already had this
    // done carry girl.nude_patch.applied.
    bool nude = !girl["nude_patch"]["applied"].boolean(false);
    auto censored = [&](const std::string &p) {
        if (p == "Patch" || starts_with(p, "Patch/")) return true;
        switch (index) {
            case 6: return starts_with(p, "girlBoobs/Boobs/BoobsPatch");  // Shannon
            case 10: return starts_with(p, "BoobsAnim/BoobsNormal");      // Arouse-chan
            case 16: return starts_with(p, "BoobsPatchNipples");          // Rocketo Sisters
            default: return false;
        }
    };
    int uncensored = 0;
    for (const Json &it : girl["draw"].items()) {
        std::string p = it["path"].str();
        if (nude && censored(p)) {
            uncensored++;
            continue;
        }
        if (nude && index == 10 && starts_with(p, "BoobsAnim/BoobsPatch")) {
            // shown only with the patch: it may have been stored switched off
        } else if (!it["active"].boolean(true) || !it["enabled"].boolean(true)) {
            continue;
        }
        if (it["sight"].boolean(false)) continue;
        // Gallery frame, photo overlay and the tint layers used by cut-scenes.
        if (starts_with(p, "Photo") || starts_with(p, "GalleryMode") || starts_with(p, "MasterAlpha")) continue;
        DrawItem d = draw_item(it);
        if (d.w <= 0 || d.h <= 0) continue;
        if (!d.sprite.empty() && d.group < 0 && d.w * d.h > best_area) {
            best_area = d.w * d.h;
            preview = d.sprite;
        }
        girl_draw.push_back(d);
    }
    for (const Json &g : girl["groups"].items()) {
        GroupDef d;
        d.id = g["id"].integer(static_cast<int>(groups.size()));
        d.name = g["name"].str();
        d.hp = g["hp"].integer(240);
        d.col = box_of(g["collider"]);
        for (const Json &x : g["depends"].items()) d.depends.push_back(x.integer(-1));
        d.under = g["under"].boolean(false);
        d.end_game = g["endGameOnDestroyThis"].boolean(false);
        d.date_over_on_gentleman = g["dateOverOnGentleman"].boolean(false);
        d.sprite = g["sprite"].str();
        d.flash_sprite = g["flash_sprite"].str();
        if (!g["active"].boolean(true)) continue;
        if (d.id < 0) continue;
        group_count = std::max(group_count, d.id + 1);
        for (const Json &p : g["pieces"].items()) {
            if (!p["active"].boolean(true)) continue;
            PieceDef pd;
            pd.id = p["id"].integer(0);
            pd.name = p["name"].str();
            pd.hp = p["hp"].integer(240);
            pd.col = box_of(p["collider"]);
            pd.skirt_to_disable = p["skirtToDisable"].str();
            piece_count = std::max(piece_count, pd.id + 1);
            d.pieces.push_back(pd);
        }
        groups.push_back(d);
    }

    for (const Json &t : j["enemy_templates"].items()) templates.push_back(read_template(t));
    bool main_game = index <= 12;
    for (const Json &e : j["enemies"].items()) {
        RailEnemyDef d;
        d.name = e["name"].str();
        d.type = e["type"].str();
        std::string ph = e["phase"].str("level");
        d.phase = ph == "boss" ? 1 : (ph == "summon" ? 2 : 0);
        d.cx = f(e["center"][0]);
        d.cy = f(e["center"][1]);
        d.trigger = box_of(e["trigger"]);
        d.delay = f(e["trigger"]["delay"]);
        d.stopped = e["trigger"]["isStopped"].boolean(false);
        d.tmpl = e["template"].integer(-1);
        d.boss = e["boss"].boolean(false);
        d.miniboss = e["miniboss"].boolean(false);
        if (d.tmpl < 0 || d.tmpl >= static_cast<int>(templates.size())) continue;
        if (!e["active"].boolean(true) && d.phase != 1) continue;
        // DLC enemies inside the main stages are switched on by the DLC only.
        if (main_game && d.type.find("DLC") != std::string::npos) continue;
        enemies.push_back(d);
    }
    for (const Json &p : j["powerups"].items()) {
        PowerUpDef d;
        d.type = p["type"].str();
        d.sprite = p["sprite"].str();
        d.cx = f(p["center"][0]);
        d.cy = f(p["center"][1]);
        d.w = f(p["size"][0], 0.8f);
        d.h = f(p["size"][1], 0.8f);
        d.trigger = box_of(p["trigger"]);
        d.col_w = f(p["collider"]["size"][0], 1.0f);
        d.col_h = f(p["collider"]["size"][1], 1.38f);
        d.phase = p["phase"].str() == "boss" ? 1 : 0;
        // Items without a trigger belong to DLC enemy groups that are not placed.
        if (!d.trigger.valid) continue;
        if (main_game && d.type.find("DLC") != std::string::npos) continue;
        powerups.push_back(d);
    }
    // Only the spawn groups that sit in the level (not the templates under Refs).
    std::set<std::string> live;
    for (const Json &m : j["triggers_misc"].items()) {
        const std::string &n = m["name"].str();
        live.insert(n);
        if (n.find("DeactiveEnemyMiniboss") != std::string::npos) {
            Box b = box_of(m["collider"]);
            if (b.valid) miniboss_away.push_back(b);
        }
    }
    for (const Json &m : j["miniboss_spawn_points"].items()) {
        if (!live.count(m["name"].str())) continue;
        MinibossSpawnDef sp;
        for (const Json &pt : m["points"].items()) sp.points.push_back({f(pt[0]), f(pt[1])});
        if (!sp.points.empty()) miniboss_spawns.push_back(sp);
    }
    for (const Json &m : j["music"].items()) {
        if (m["when"].str() == "boss") boss_music = m["key"].str();
    }
    log_printf("stage %d (%s): %u images, %u clothes groups, %u enemies, %u waypoints, %d censor overlays off", index,
               girl_name.c_str(), static_cast<unsigned>(girl_draw.size()), static_cast<unsigned>(groups.size()),
               static_cast<unsigned>(enemies.size()), static_cast<unsigned>(level.size()), uncensored);
    return true;
}

bool GameData::load(const std::string &dir, std::string &error) {
    std::string text, perr;
    if (!read_file(dir + "game.json", text)) {
        error = "Missing " + dir + "game.json";
        return false;
    }
    Json g = Json::parse(text, &perr);
    if (!g.is_object()) {
        error = "game.json is broken: " + perr;
        return false;
    }
    const Json &bike = g["player_bikes"]["PlayerBike_MainGame_1"];
    auto list = [](const Json &a, std::vector<std::string> &out) {
        for (const Json &s : a.items())
            if (!s.str().empty()) out.push_back(s.str());
    };
    list(bike["stagePlayerIdle"], ship_idle);
    list(bike["stagePlayerLeft"], ship_left);
    list(bike["stagePlayerRight"], ship_right);
    list(bike["stagePlayerDown"], ship_down);
    for (const Json &d : g["player_draw"].items()) {
        if (d["name"].str() == "shadow_sprite") {
            ship_w = f(d["size"][0], ship_w);
            ship_h = f(d["size"][1], ship_h);
            break;
        }
    }
    const Json &pm = g["PlayerMovement"];
    player_speed = f(pm["playerSpeed"], player_speed);
    min_x = f(pm["playerMinMaxX"][0], min_x);
    max_x = f(pm["playerMinMaxX"][1], max_x);
    min_y = f(pm["playerMinMaxY"][0], min_y);
    max_y = f(pm["playerMinMaxY"][1], max_y);
    fire_rate = std::max(0.02f, f(g["PlayerShoot"]["fireRate"], fire_rate));

    const Json &red = g["enemy_bullet_pools"]["Red_Bullet"];
    if (!red["draw"][0]["sprite"].str().empty()) enemy_bullet_sprite = red["draw"][0]["sprite"].str();
    list(red["movement"]["ShootSpriteChanger"]["shootSprite"], enemy_bullet_frames);
    std::string coin = g["coins"]["ScoreCoin"]["draw"][0]["sprite"].str();
    if (!coin.empty()) coin_sprite = coin;
    std::string ret = g["reticle"]["draw"][0]["sprite"].str();
    if (!ret.empty()) reticle_sprite = ret;
    std::string se = g["ScoreManager"]["spriteStarEmpty"]["sprite"].str();
    std::string sf = g["ScoreManager"]["spriteStarCompleted"]["sprite"].str();
    if (!se.empty()) star_empty = se;
    if (!sf.empty()) star_full = sf;
    std::string bar = g["PlayerSpecial"]["sprSpecialBar"][0]["sprite"].str();
    if (!bar.empty()) special_bar = bar;

    for (const Json &d : g["difficulty"].items()) {
        Difficulty x;
        x.name = d["name"].str();
        x.icon = d["hpPlayer"].str();
        x.lives = std::max(1, d["playerLife"].integer(4));
        x.points = f(d["pointMultiplier"], 1);
        difficulty.push_back(x);
    }
    if (difficulty.empty()) {
        difficulty = {{"Easy", "", 10, 0.5f}, {"Medium", "", 4, 1.0f}, {"Hard", "", 2, 2.0f}};
    }
    // DamageManager values (from the scene; the bullets look them up by name).
    static const std::map<std::string, int> kDamage = {
        {"Missile", 10000}, {"Laser", 2000}, {"MachineGun", 200}, {"SaberRay", 1000}};
    for (const Json &a : g["PlayerAssistent"]["arrAssistents"].items()) {
        Assistant x;
        x.name = a["achievName"].str();
        if (x.name.empty()) continue;
        std::string txt = a["pickupTxt"].str(x.name);
        for (size_t p; (p = txt.find("\\n")) != std::string::npos;) txt.replace(p, 2, " ");
        for (size_t p; (p = txt.find('\n')) != std::string::npos;) txt[p] = ' ';
        x.text = txt;
        x.text_color = json_color(a["pickupTxtColor"]);
        x.voice = a["audioEffectOnPickUp"].str();
        x.shoot_sound = a["audioEffectOnShoot"].str();
        x.fire_rate = f(a["fireRate"], 0);
        auto dm = kDamage.find(x.name);
        if (dm != kDamage.end()) x.damage = dm->second;
        std::string prefab = a["assistentBulletPrefab"]["asset"].str();
        const Json &pb = g["player_bullet_prefabs"][prefab];
        if (!prefab.empty() && pb.is_object()) {
            x.bullet_speed = f(pb["fields"]["bulletspeed"], x.bullet_speed);
            x.hits_cloth = pb["fields"]["collideOnGirlCloth"].integer(0) != 0;
            x.col_w = f(pb["collider"]["size"][0], x.col_w);
            x.col_h = f(pb["collider"]["size"][1], x.col_h);
            // The shots carry one picture per game mode (Default, Fantasy,
            // Nekomimi, World); the others switch themselves off in the main
            // game (OnEnableCheckIfRightGame). The machine gun has no picture
            // of its own there, only its trail line.
            auto ends = [](const std::string &n, const char *tail) {
                size_t k = std::strlen(tail);
                return n.size() >= k && n.compare(n.size() - k, k, tail) == 0;
            };
            const Json *pick = nullptr;
            for (const Json &d : pb["draw"].items()) {
                const std::string &n = d["name"].str();
                if (d["sprite"].str().empty()) continue;
                if (n.find("Trail") != std::string::npos) {
                    x.trail_sprite = d["sprite"].str();
                    x.trail_w = f(d["size"][0], 0);
                    x.trail_h = f(d["size"][1], 0);
                    x.trail_rot = f(d["rot"], 0);
                    x.trail_color = json_color(d["color"]);
                    continue;
                }
                if (ends(n, "_Fantasy") || ends(n, "_Nekomimi") || ends(n, "_World")) continue;
                if (!pick || ends(n, "_Default")) pick = &d;
            }
            if (pick) {
                x.bullet_sprite = (*pick)["sprite"].str();
                x.bullet_w = f((*pick)["size"][0], x.bullet_w);
                x.bullet_h = f((*pick)["size"][1], x.bullet_h);
                x.bullet_rot = f((*pick)["rot"], 0);
                x.bullet_color = json_color((*pick)["color"]);
            }
        }
        assistants.push_back(x);
    }
    for (const auto &kv : g["sounds"]["effects"].members()) sound_clips[kv.first] = kv.second["clip"].str();
    for (const auto &kv : g["sounds"]["tracks"].members()) music_clips[kv.first] = kv.second["clip"].str();
    end_boss_tracks = 0;
    for (const Json &clip : g["sounds"]["end_boss"].items())
        music_clips["EndBoss" + std::to_string(end_boss_tracks++)] = clip.str();

    text.clear();
    if (!read_file(dir + "anims.json", text)) {
        error = "Missing " + dir + "anims.json";
        return false;
    }
    Json a = Json::parse(text, &perr);
    if (!a.is_object()) {
        error = "anims.json is broken: " + perr;
        return false;
    }
    for (const auto &kv : a["clips"].members()) clips[kv.first] = read_clip(kv.second);
    log_printf("game data: %u clips, %u sounds, %u difficulties", static_cast<unsigned>(clips.size()),
               static_cast<unsigned>(sound_clips.size()), static_cast<unsigned>(difficulty.size()));
    return true;
}

const GameData::Assistant *GameData::assistant(const std::string &type) const {
    std::string t = type;
    std::transform(t.begin(), t.end(), t.begin(), ::tolower);
    for (const Assistant &a : assistants) {
        std::string n = a.name;
        std::transform(n.begin(), n.end(), n.begin(), ::tolower);
        if (!n.empty() && t.find(n) != std::string::npos) return &a;
    }
    return nullptr;
}

const Clip *GameData::clip(const std::string &name) const {
    auto it = clips.find(name);
    return it == clips.end() ? nullptr : &it->second;
}
