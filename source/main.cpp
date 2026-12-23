// Deep Space Waifu Vita - entry point and menus.
//
// The VPK contains only this engine. All artwork, sound and music are
// extracted from the player's own copy of the game by tools/extractor and
// copied to ux0:data/DeepSpaceWaifu/ on the memory card.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <psp2/display.h>
#include <psp2/kernel/cpu.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <psp2/rtc.h>
#include <vita2d.h>

#include "assets.hpp"
#include "audio.hpp"
#include "common.hpp"
#include "config.hpp"
#include "draw.hpp"
#include "game.hpp"
#include "input.hpp"
#include "json.hpp"
#include "language.hpp"
#include "menu.hpp"
#include "rail.hpp"
#include "stage.hpp"
#include "ui.hpp"

// newlib heap for decoding. Textures themselves live in separate GPU memory
// blocks allocated by vita2d, so this must not take all of the RAM.
int _newlib_heap_size_user = 96 * 1024 * 1024;

namespace {

constexpr unsigned C_WHITE = RGBA8(255, 255, 255, 255);
constexpr unsigned C_DIM = RGBA8(150, 160, 190, 255);
constexpr unsigned C_ACCENT = RGBA8(120, 200, 255, 255);
constexpr unsigned C_LOCKED = RGBA8(90, 95, 115, 255);
constexpr unsigned C_ERROR = RGBA8(255, 120, 120, 255);

struct SaveData {
    int unlocked = 1;          // number of playable stages
    std::vector<int> best;     // best score per stage
    std::vector<bool> cleared;
    float music_volume = 0.8f;
    float sound_volume = 1.0f;
    // original stages (rail shooter), indexed by stage number
    static constexpr int kRailStages = 40;
    std::vector<int> rail_best = std::vector<int>(kRailStages, 0);
    std::vector<int> rail_stars = std::vector<int>(kRailStages, 0);
    std::vector<int> rail_cloth = std::vector<int>(kRailStages, 0);
    std::vector<bool> rail_cleared = std::vector<bool>(kRailStages, false);
    int difficulty = 2;
    int tinder = 0;       // 1: phone girl selection, 0: world map
    int last_stage = -1;  // stage played last (the bear waits there)
    int language = 0;     // LanguageManager index chosen on the first screen
    int bike = 0;         // bike chosen last (0..2)
    int special = 0;      // special chosen last (bikes::Special)
    float speed = 10;     // pause menu SPEED
    int deadzone = 1;     // pause menu DEADZONE

    void load(size_t levels) {
        best.assign(levels, 0);
        cleared.assign(levels, false);
        std::string text;
        if (!read_file(data_path("save.json"), text)) return;
        Json j = Json::parse(text);
        unlocked = std::max(1, j["unlocked"].integer(1));
        music_volume = static_cast<float>(j["music_volume"].num(music_volume));
        sound_volume = static_cast<float>(j["sound_volume"].num(sound_volume));
        for (size_t i = 0; i < levels; i++) {
            best[i] = j["best"][i].integer(0);
            cleared[i] = j["cleared"][i].boolean(false);
        }
        difficulty = j["difficulty"].integer(difficulty);
        tinder = j["is_tinder"].integer(0);
        last_stage = j["last_stage"].integer(-1);
        language = j["language"].integer(0);
        bike = j["bike"].integer(0);
        special = j["special"].integer(0);
        speed = std::min(15.0f, std::max(5.0f, static_cast<float>(j["speed"].num(10))));
        deadzone = std::min(9, std::max(0, j["deadzone"].integer(1)));
        for (int i = 0; i < kRailStages; i++) {
            rail_best[i] = j["rail_best"][i].integer(0);
            rail_stars[i] = j["rail_stars"][i].integer(0);
            rail_cloth[i] = j["rail_cloth"][i].integer(0);
            rail_cleared[i] = j["rail_cleared"][i].boolean(false);
        }
    }

    void save() const {
        Json j = Json::make_object();
        j.set("unlocked", Json::from(static_cast<double>(unlocked)));
        j.set("music_volume", Json::from(static_cast<double>(music_volume)));
        j.set("sound_volume", Json::from(static_cast<double>(sound_volume)));
        Json b = Json::make_array(), c = Json::make_array();
        for (int v : best) b.push(Json::from(static_cast<double>(v)));
        for (bool v : cleared) c.push(Json::from(v));
        j.set("best", b);
        j.set("cleared", c);
        j.set("difficulty", Json::from(static_cast<double>(difficulty)));
        j.set("is_tinder", Json::from(static_cast<double>(tinder)));
        j.set("last_stage", Json::from(static_cast<double>(last_stage)));
        j.set("language", Json::from(static_cast<double>(language)));
        j.set("bike", Json::from(static_cast<double>(bike)));
        j.set("special", Json::from(static_cast<double>(special)));
        j.set("speed", Json::from(static_cast<double>(speed)));
        j.set("deadzone", Json::from(static_cast<double>(deadzone)));
        Json rb = Json::make_array(), rs = Json::make_array(), rc = Json::make_array(), rl = Json::make_array();
        for (int i = 0; i < kRailStages; i++) {
            rb.push(Json::from(static_cast<double>(rail_best[i])));
            rs.push(Json::from(static_cast<double>(rail_stars[i])));
            rc.push(Json::from(static_cast<double>(rail_cloth[i])));
            rl.push(Json::from(static_cast<bool>(rail_cleared[i])));
        }
        j.set("rail_best", rb);
        j.set("rail_stars", rs);
        j.set("rail_cloth", rc);
        j.set("rail_cleared", rl);
        if (!write_file(data_path("save.json"), j.dump())) log_printf("could not write save.json");
    }
};

enum class Screen { Error, Language, Title, Stages, Playing, Gallery, Options };

class App {
public:
    void run();

private:
    Assets assets_;
    GameConfig cfg_;
    SaveData save_;
    Sfx sfx_;
    Input in_;
    Game *game_ = nullptr;

    // Original stages converted by tools/stages (stages/ next to manifest.json).
    bool rail_ = false;
    GameData gdata_;
    struct RailStage {
        int index;
        std::string file, name;
    };
    std::vector<RailStage> rail_stages_;
    StageDef *stage_ = nullptr;
    int stage_loaded_ = -1;
    RailGame *rail_game_ = nullptr;
    bool playing_rail_ = false;
    Screen return_screen_ = Screen::Stages;
    std::string stage_error_;
    // Menus of the original game (stages/menu.json), when converted.
    Ui *ui_ = nullptr;
    OriginalMenu *menu_ = nullptr;
    LanguageScreen *lang_ = nullptr;  // first screen (stages/start.json)
    void load_original_menu();
    void update_original_menu(float dt);
    // The menu is drawn into a picture first. A frame in which pictures were
    // still loading is not shown: the last complete one stays on the screen
    // and the new one is blended in once everything is there.
    vita2d_texture *hold_[3] = {nullptr, nullptr, nullptr};
    bool hold_failed_ = false;
    int hold_good_ = -1;     // last complete frame
    int hold_from_ = -1;     // the frame faded out (-1: from black)
    float hold_fade_ = 1;    // 0..1
    float hold_wait_ = 0;    // seconds without a complete frame
    float hold_clock_ = -1;  // time_ at the last menu frame
    bool menu_stats_ = false;  // the menu's load line is in the log
    void draw_menu();
    void reset_menu_hold(bool free_pictures);
    int prefetched_ = -1;  // stage whose pictures load in the menu
    int rail_list_index(int stage_index) const;

    Screen screen_ = Screen::Title;
    std::string error_;
    std::string found_;  // what is actually in the data folder (error screen)
    float time_ = 0;
    int title_choice_ = 0;
    int stage_choice_ = 0;
    int gallery_index_ = 0;
    int option_choice_ = 0;
    bool quit_ = false;

    bool load_data();
    bool load_rail_data();
    StageDef *rail_stage(int list_index);
    bool rail_unlocked(int list_index) const;
    void update_rail_stages();
    void draw_rail_stages();
    void update_rail_gallery();
    void draw_rail_gallery();
    std::string menu_music() const;
    void menu_sound() { audio::play_sound(sfx_.menu, 0.6f); }

    void update(float dt);
    void perf(SceUInt64 start, SceUInt64 t_update, SceUInt64 t_draw);
    void pace();
    void watch_pace(SceUInt64 start, SceUInt64 end);
    bool pace30_ = true;
    int last_vcount_ = 0, pace_frames_ = 0, pace_slow_ = 0, pace_skip_ = 0;
    SceUInt64 pace_prev_ = 0;
    Screen pace_screen_ = Screen::Title;
    SceUInt64 perf_start_ = 0, perf_last_ = 0, perf_max_ = 0, perf_update_ = 0, perf_draw_ = 0;
    int perf_frames_ = 0, perf_slow_ = 0;
    void draw();

    void update_title();
    void update_stages();
    void update_playing(float dt);
    void update_gallery();
    void update_options();

    void draw_error();
    void draw_title();
    void draw_stages();
    void draw_gallery();
    void draw_options();
    void draw_menu_background();

    std::vector<int> gallery_entries() const;
};

bool App::load_data() {
    if (!locate_data_root()) {
        error_ = "No manifest.json found. Contents of " DSW_DATA_DIR ":";
        found_ = list_dir(DSW_DATA_DIR, 6);
        return false;
    }
    if (!assets_.load_manifest(error_)) return false;
    rail_ = load_rail_data();
    std::string cfg_error;
    if (!cfg_.load(cfg_error)) {
        if (!rail_) {
            error_ = cfg_error;
            return false;
        }
        log_printf("%s (not needed: the original stages are used)", cfg_error.c_str());
    }

    sfx_.shot = audio::load_sound(assets_.sound_path(cfg_.sfx_shot));
    sfx_.hit = audio::load_sound(assets_.sound_path(cfg_.sfx_hit));
    sfx_.brk = audio::load_sound(assets_.sound_path(cfg_.sfx_break));
    sfx_.explode = audio::load_sound(assets_.sound_path(cfg_.sfx_explode));
    sfx_.hurt = audio::load_sound(assets_.sound_path(cfg_.sfx_hurt));
    sfx_.clear = audio::load_sound(assets_.sound_path(cfg_.sfx_clear));
    sfx_.menu = audio::load_sound(assets_.sound_path(cfg_.sfx_menu));

    assets_.mark_persistent(cfg_.crosshair);
    assets_.mark_persistent(cfg_.title_background);
    assets_.mark_persistent(cfg_.title_logo);

    save_.load(cfg_.levels.size());
    save_.unlocked = std::max(1, std::min(save_.unlocked, static_cast<int>(cfg_.levels.size())));
    audio::set_music_volume(save_.music_volume);
    audio::set_sound_volume(save_.sound_volume);
    return true;
}

void App::run() {
    in_.init();
    draw::init();
    audio::init();

    if (load_data()) {
        game_ = new Game(assets_, cfg_, sfx_);
        if (rail_) rail_game_ = new RailGame(assets_, gdata_);
        if (rail_) load_original_menu();
        if (menu_ && file_exists(data_path("stages/start.json"))) {
            lang_ = new LanguageScreen(assets_, gdata_);
            std::string err;
            if (lang_->load(err)) {
                lang_->set_language(save_.language);
                screen_ = Screen::Language;
            } else {
                log_printf("start: %s", err.c_str());
                delete lang_;
                lang_ = nullptr;
            }
        }
        // after the language screen's pictures: those are needed first
        if (menu_) menu_->preload_pages();
        audio::play_music(menu_music());
    } else {
        log_printf("data error: %s", error_.c_str());
        screen_ = Screen::Error;
    }

    SceUInt64 last = sceKernelGetProcessTimeWide();
    while (!quit_) {
        pace();
        SceUInt64 now = sceKernelGetProcessTimeWide();
        float dt = std::min((now - last) / 1000000.0f, 1.0f / 20.0f);
        last = now;
        time_ += dt;

        in_.update();
        assets_.poll();  // pictures decoded in the background become textures
        update(dt);
        SceUInt64 t_update = sceKernelGetProcessTimeWide();

        vita2d_start_drawing();
        vita2d_clear_screen();
        draw();
        vita2d_end_drawing();
        SceUInt64 t_draw = sceKernelGetProcessTimeWide();
        vita2d_swap_buffers();
        perf(now, t_update, t_draw);
        watch_pace(now, t_draw);
    }

    audio::shutdown();
    draw::shutdown();
    reset_menu_hold(true);
    delete lang_;
    delete menu_;
    delete ui_;
    delete game_;
    delete rail_game_;
    delete stage_;
}

// Every 10 seconds the log gets a line about the frame rate: frames per
// second, the slowest frame, frames that missed 60 fps, and how long the game
// logic (update) and building the frame for the GPU (draw) took on average.
void App::perf(SceUInt64 start, SceUInt64 t_update, SceUInt64 t_draw) {
    if (perf_start_ == 0) perf_start_ = start;
    if (perf_last_ != 0) {
        SceUInt64 frame = start - perf_last_;
        perf_max_ = std::max(perf_max_, frame);
        if (frame > 18000) perf_slow_++;
    }
    perf_last_ = start;
    perf_frames_++;
    perf_update_ += t_update - start;
    perf_draw_ += t_draw - t_update;
    SceUInt64 span = start - perf_start_;
    if (span < 10000000) return;
    double n = static_cast<double>(perf_frames_);
    log_printf("perf: %.1f fps, slowest frame %.1f ms, %d frames over 18 ms, update %.2f ms, draw %.2f ms",
               n * 1e6 / static_cast<double>(span), perf_max_ / 1000.0, perf_slow_, perf_update_ / n / 1000.0,
               perf_draw_ / n / 1000.0);
    perf_start_ = start;
    perf_frames_ = 0;
    perf_slow_ = 0;
    perf_max_ = perf_update_ = perf_draw_ = 0;
}

// Frame pacing. A frame that takes a little longer than 16.7 ms waits for
// the next screen refresh, so a game that is almost fast enough jumps
// between 60 and 30 frames per second, and that looks jerky. When that
// happens often, frames are shown at an even 30 per second (every second
// refresh) until the screen changes (menu, stage).
constexpr bool kAlways30 = true;

void App::pace() {
    if (pace30_) {
        int target = last_vcount_ + 2;
        int now = sceDisplayGetVcount();
        if (now - target < 0) sceDisplayWaitVblankStartMulti(static_cast<unsigned>(target - now));
    }
    last_vcount_ = sceDisplayGetVcount();
}

void App::watch_pace(SceUInt64 start, SceUInt64 end) {
    if (kAlways30) {
        // the target is an even 30 frames per second everywhere
        pace30_ = true;
        (void)start;
        (void)end;
        return;
    }
    if (screen_ != pace_screen_) {
        pace_screen_ = screen_;
        if (pace30_) log_printf("pace: back to 60 fps");
        pace30_ = false;
        pace_frames_ = pace_slow_ = 0;
        pace_skip_ = 30;  // loading a stage or screen is not a slow frame
        return;
    }
    if (pace_skip_ > 0) {
        pace_skip_--;
        pace_prev_ = start;
        return;
    }
    if (pace30_ || pace_prev_ == 0) {
        pace_prev_ = start;
        return;
    }
    // a frame counts as slow when the refresh after it was missed
    SceUInt64 frame = start - pace_prev_;
    pace_prev_ = start;
    (void)end;
    pace_frames_++;
    if (frame > 20000) pace_slow_++;
    if (pace_frames_ >= 120) {
        if (pace_slow_ >= 12) {
            pace30_ = true;
            log_printf("pace: %d of %d frames missed 60 fps, now an even 30 fps", pace_slow_, pace_frames_);
        }
        pace_frames_ = pace_slow_ = 0;
    }
}

void App::update(float dt) {
    if (menu_ && (screen_ == Screen::Title || screen_ == Screen::Stages)) {
        update_original_menu(dt);
        return;
    }
    switch (screen_) {
        case Screen::Error:
            if (in_.hit(SCE_CTRL_START) || in_.confirm() || in_.cancel()) quit_ = true;
            break;
        case Screen::Language:
            if (lang_ && lang_->update(dt, in_)) {
                save_.language = lang_->language();
                save_.save();
                delete lang_;  // its menu tree and fonts are not needed again
                lang_ = nullptr;
                screen_ = Screen::Title;
            }
            break;
        case Screen::Title: update_title(); break;
        case Screen::Stages:
            if (rail_) {
                update_rail_stages();
            } else {
                update_stages();
            }
            break;
        case Screen::Playing: update_playing(dt); break;
        case Screen::Gallery:
            if (rail_) {
                update_rail_gallery();
            } else {
                update_gallery();
            }
            break;
        case Screen::Options: update_options(); break;
    }
}

void App::draw() {
    if (menu_ && (screen_ == Screen::Title || screen_ == Screen::Stages)) {
        draw_menu();
        return;
    }
    switch (screen_) {
        case Screen::Error: draw_error(); break;
        case Screen::Language:
            if (lang_) lang_->draw();
            break;
        case Screen::Title: draw_title(); break;
        case Screen::Stages:
            if (rail_) {
                draw_rail_stages();
            } else {
                draw_stages();
            }
            break;
        case Screen::Playing:
            if (playing_rail_) {
                rail_game_->draw();
            } else {
                game_->draw();
            }
            break;
        case Screen::Gallery:
            if (rail_) {
                draw_rail_gallery();
            } else {
                draw_gallery();
            }
            break;
        case Screen::Options: draw_options(); break;
    }
}

// ---------------------------------------------------------------- title

static const char *kTitleItems[] = {"Play", "Gallery", "Options", "Exit"};

void App::update_title() {
    if (in_.hit(SCE_CTRL_UP)) {
        title_choice_ = (title_choice_ + 3) % 4;
        menu_sound();
    }
    if (in_.hit(SCE_CTRL_DOWN)) {
        title_choice_ = (title_choice_ + 1) % 4;
        menu_sound();
    }
    bool touched_item = false;
    if (in_.touch_started) {
        for (int i = 0; i < 4; i++) {
            if (std::fabs(in_.touch_y - (330 + i * 44 - 10)) < 20) {
                title_choice_ = i;
                touched_item = true;
            }
        }
    }
    if (in_.confirm() || touched_item) {
        menu_sound();
        switch (title_choice_) {
            case 0:
                if (!rail_) stage_choice_ = std::min(stage_choice_, save_.unlocked - 1);
                screen_ = Screen::Stages;
                break;
            case 1:
                gallery_index_ = 0;
                screen_ = Screen::Gallery;
                break;
            case 2:
                option_choice_ = 0;
                screen_ = Screen::Options;
                break;
            case 3: quit_ = true; break;
        }
    }
}

void App::draw_menu_background() {
    const Texture *bg = assets_.texture(cfg_.title_background);
    if (bg) {
        draw::cover(bg, 0, 0, SCREEN_W, SCREEN_H);
        draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 110));
    } else {
        draw::starfield(time_, 0.4f);
    }
}

void App::draw_title() {
    draw_menu_background();
    const Texture *logo = assets_.texture(cfg_.title_logo);
    if (logo) {
        draw::fit(logo, 180, 40, 600, 220);
    } else {
        draw::text(SCREEN_W / 2, 170, C_WHITE, 2.6f, "DEEP SPACE WAIFU", 1);
        draw::text(SCREEN_W / 2, 215, C_ACCENT, 1.1f, "PS Vita", 1);
    }
    for (int i = 0; i < 4; i++) {
        bool sel = i == title_choice_;
        draw::text(SCREEN_W / 2, 330 + i * 44, sel ? C_ACCENT : C_WHITE, sel ? 1.5f : 1.3f,
                   kTitleItems[i], 1);
    }
    draw::text(SCREEN_W - 12, SCREEN_H - 10, C_DIM, 0.7f, "Vita port " VITA_VERSION_STRING, 2);
}

// --------------------------------------------------------------- stages

void App::update_stages() {
    int count = static_cast<int>(cfg_.levels.size());
    if (in_.hit(SCE_CTRL_UP) && stage_choice_ > 0) {
        stage_choice_--;
        menu_sound();
    }
    if (in_.hit(SCE_CTRL_DOWN) && stage_choice_ < count - 1) {
        stage_choice_++;
        menu_sound();
    }
    if (in_.cancel()) {
        menu_sound();
        screen_ = Screen::Title;
        return;
    }
    if (in_.confirm() && stage_choice_ < save_.unlocked) {
        menu_sound();
        assets_.unload_level_textures();
        game_->start(stage_choice_);
        screen_ = Screen::Playing;
    }
}

void App::draw_stages() {
    draw_menu_background();
    draw::text(40, 56, C_WHITE, 1.6f, "Select stage");
    int count = static_cast<int>(cfg_.levels.size());
    int first = std::max(0, std::min(stage_choice_ - 4, count - 9));
    for (int i = first; i < std::min(count, first + 9); i++) {
        bool locked = i >= save_.unlocked;
        bool sel = i == stage_choice_;
        float y = 110 + (i - first) * 44;
        if (sel) draw::rect(30, y - 30, 520, 40, RGBA8(40, 70, 120, 170));
        std::string label = locked ? "???" : cfg_.levels[i].name;
        if (!locked && save_.cleared[i]) label += "  *";
        draw::text(46, y, locked ? C_LOCKED : (sel ? C_ACCENT : C_WHITE), 1.2f, label);
        if (!locked && save_.best[i] > 0) {
            draw::text(540, y, C_DIM, 0.9f, std::to_string(save_.best[i]), 2);
        }
    }
    // Preview of the selected stage's character, only once unlocked.
    if (stage_choice_ < save_.unlocked) {
        const Texture *t = assets_.texture(cfg_.levels[stage_choice_].waifu);
        if (t) draw::fit(t, 580, 20, 360, SCREEN_H - 40);
    }
    draw::text(40, SCREEN_H - 16, C_DIM, 0.8f, "X: start   O: back");
}

// -------------------------------------------------------------- playing

void App::update_playing(float dt) {
    if (playing_rail_) {
        RailGame::Result rr = rail_game_->update(dt, in_);
        if (rr == RailGame::Running) return;
        if (rail_game_->options().speed != save_.speed || rail_game_->options().deadzone != save_.deadzone) {
            save_.speed = rail_game_->options().speed;
            save_.deadzone = rail_game_->options().deadzone;
            save_.save();
        }
        if (rr == RailGame::Cleared && stage_) {
            int i = stage_->index;
            if (i >= 0 && i < SaveData::kRailStages) {
                save_.rail_cleared[i] = true;
                save_.rail_best[i] = std::max(save_.rail_best[i], rail_game_->score());
                save_.rail_stars[i] = std::max(save_.rail_stars[i], rail_game_->stars());
                save_.rail_cloth[i] = std::max(save_.rail_cloth[i], rail_game_->cloth_percent());
                save_.save();
            }
            if (stage_choice_ + 1 < static_cast<int>(rail_stages_.size())) stage_choice_++;
        }
        playing_rail_ = false;
        assets_.unload_level_textures();
        reset_menu_hold(false);  // the menu comes back from black, complete
        audio::play_music(menu_music());
        screen_ = return_screen_;
        if (menu_ && screen_ == Screen::Stages && stage_) menu_->enter_girls(stage_->index);
        return;
    }
    Game::Result r = game_->update(dt, in_);
    if (r == Game::Running) return;
    int lvl = game_->level();
    if (r == Game::Cleared) {
        save_.cleared[lvl] = true;
        save_.best[lvl] = std::max(save_.best[lvl], game_->score());
        save_.unlocked = std::min(static_cast<int>(cfg_.levels.size()), std::max(save_.unlocked, lvl + 2));
        save_.save();
        stage_choice_ = std::min(lvl + 1, static_cast<int>(cfg_.levels.size()) - 1);
    }
    assets_.unload_level_textures();
    audio::play_music(menu_music());
    screen_ = Screen::Stages;
}

// -------------------------------------------------------------- gallery

std::vector<int> App::gallery_entries() const {
    std::vector<int> out;
    for (size_t i = 0; i < cfg_.levels.size(); i++) {
        if (save_.cleared[i]) out.push_back(static_cast<int>(i));
    }
    return out;
}

void App::update_gallery() {
    std::vector<int> entries = gallery_entries();
    int n = static_cast<int>(entries.size());
    if (in_.cancel()) {
        assets_.unload_level_textures();
        screen_ = Screen::Title;
        return;
    }
    if (n == 0) return;
    int before = gallery_index_;
    if (in_.hit(SCE_CTRL_RIGHT) || in_.hit(SCE_CTRL_RTRIGGER)) gallery_index_ = (gallery_index_ + 1) % n;
    if (in_.hit(SCE_CTRL_LEFT) || in_.hit(SCE_CTRL_LTRIGGER)) gallery_index_ = (gallery_index_ + n - 1) % n;
    if (before != gallery_index_) {
        menu_sound();
        assets_.unload_level_textures();  // one full-screen image at a time
    }
}

void App::draw_gallery() {
    draw::starfield(time_, 0.2f);
    std::vector<int> entries = gallery_entries();
    if (entries.empty()) {
        draw::text(SCREEN_W / 2, SCREEN_H / 2, C_WHITE, 1.2f, "Clear a stage to unlock it here.", 1);
        draw::text(SCREEN_W / 2, SCREEN_H - 16, C_DIM, 0.8f, "O: back", 1);
        return;
    }
    gallery_index_ = std::min(gallery_index_, static_cast<int>(entries.size()) - 1);
    const LevelDef &l = cfg_.levels[entries[gallery_index_]];
    const Texture *t = assets_.texture(l.reveal.empty() ? l.waifu : l.reveal);
    if (t) draw::fit(t, 0, 0, SCREEN_W, SCREEN_H);
    draw::text(16, 30, C_WHITE, 1.0f, l.name);
    draw::text(SCREEN_W / 2, SCREEN_H - 12, C_DIM, 0.8f,
               "L/R: browse  O: back   (" + std::to_string(gallery_index_ + 1) + "/" +
                   std::to_string(entries.size()) + ")", 1);
}

// -------------------------------------------------------------- options

void App::update_options() {
    if (in_.hit(SCE_CTRL_UP) || in_.hit(SCE_CTRL_DOWN)) {
        option_choice_ ^= 1;
        menu_sound();
    }
    float delta = 0;
    if (in_.hit(SCE_CTRL_LEFT)) delta = -0.1f;
    if (in_.hit(SCE_CTRL_RIGHT)) delta = 0.1f;
    if (delta != 0) {
        float &v = option_choice_ == 0 ? save_.music_volume : save_.sound_volume;
        v = std::min(1.0f, std::max(0.0f, std::round((v + delta) * 10.0f) / 10.0f));
        audio::set_music_volume(save_.music_volume);
        audio::set_sound_volume(save_.sound_volume);
        menu_sound();
    }
    if (in_.cancel() || in_.confirm()) {
        save_.save();
        screen_ = Screen::Title;
    }
}

void App::draw_options() {
    draw_menu_background();
    draw::text(40, 56, C_WHITE, 1.6f, "Options");
    const char *names[2] = {"Music", "Sound effects"};
    float values[2] = {save_.music_volume, save_.sound_volume};
    for (int i = 0; i < 2; i++) {
        float y = 160 + i * 70;
        bool sel = i == option_choice_;
        draw::text(80, y, sel ? C_ACCENT : C_WHITE, 1.3f, names[i]);
        draw::rect(400, y - 18, 400, 14, RGBA8(40, 45, 70, 220));
        draw::rect(400, y - 18, 400 * values[i], 14, sel ? C_ACCENT : C_DIM);
    }
    draw::text(40, SCREEN_H - 16, C_DIM, 0.8f, "Left/Right: change   O: back");
}


// --------------------------------------------------------- original stages

std::string App::menu_music() const {
    if (rail_) {
        auto it = gdata_.music_clips.find("MenuSound");
        if (it != gdata_.music_clips.end()) {
            std::string key = safe_name(it->second);
            std::string p = assets_.music_path(key);
            if (!p.empty()) return p;
        }
    }
    return assets_.music_path(cfg_.menu_music);
}

bool App::load_rail_data() {
    std::string dir = data_path("stages/");
    if (!file_exists(dir + "game.json")) {
        log_printf("no %sgame.json: using levels.json", dir.c_str());
        return false;
    }
    std::string err;
    if (!gdata_.load(dir, err)) {
        log_printf("original stages not usable: %s", err.c_str());
        return false;
    }
    for (int i = 0; i < SaveData::kRailStages; i++) {
        std::string file = dir + "stage_" + std::to_string(i) + ".json";
        std::string text;
        if (!read_file(file, text)) continue;
        // Only the name is needed for the list; the stage is parsed when chosen.
        std::string name = "Stage " + std::to_string(i + 1);
        size_t at = text.rfind("\"girl_name\":\"");
        if (at != std::string::npos) {
            at += 13;
            size_t end = text.find('"', at);
            if (end != std::string::npos) name = text.substr(at, end - at);
        }
        rail_stages_.push_back({i, file, name});
    }
    log_printf("%u original stages found", static_cast<unsigned>(rail_stages_.size()));
    return !rail_stages_.empty();
}

int App::rail_list_index(int stage_index) const {
    for (size_t i = 0; i < rail_stages_.size(); i++)
        if (rail_stages_[i].index == stage_index) return static_cast<int>(i);
    return -1;
}

void App::load_original_menu() {
    std::string path = data_path("stages/menu.json");
    if (!file_exists(path)) {
        log_printf("no stages/menu.json: simple menus are used");
        return;
    }
    ui_ = new Ui(assets_);
    ui_->set_async(true);  // menu pictures load in the background: no stops
    std::string err;
    if (!ui_->load(path, err)) {
        log_printf("menu: %s", err.c_str());
        delete ui_;
        ui_ = nullptr;
        return;
    }
    MenuProgress p;
    p.best = &save_.rail_best;
    p.stars = &save_.rail_stars;
    p.cloth = &save_.rail_cloth;
    p.difficulty = &save_.difficulty;
    p.tinder = &save_.tinder;
    p.last_stage = &save_.last_stage;
    p.bike = &save_.bike;
    p.special = &save_.special;
    p.music_volume = &save_.music_volume;
    p.sound_volume = &save_.sound_volume;
    p.save = [this]() { save_.save(); };
    p.reset_save = [this]() {
        std::fill(save_.rail_best.begin(), save_.rail_best.end(), 0);
        std::fill(save_.rail_stars.begin(), save_.rail_stars.end(), 0);
        std::fill(save_.rail_cloth.begin(), save_.rail_cloth.end(), 0);
        std::fill(save_.rail_cleared.begin(), save_.rail_cleared.end(), false);
        save_.save();
        log_printf("save reset");
    };
    p.stage_exists = [this](int stage) { return rail_list_index(stage) >= 0; };
    p.stage_preview = [this](int stage) -> std::string {
        StageDef *st = rail_stage(rail_list_index(stage));
        return st ? st->preview : std::string();
    };
    menu_ = new OriginalMenu(assets_, *ui_, gdata_, p);
}

void App::reset_menu_hold(bool free_pictures) {
    hold_good_ = hold_from_ = -1;
    hold_fade_ = 1;
    hold_wait_ = 0;
    menu_stats_ = false;
    if (!free_pictures || !(hold_[0] || hold_[1] || hold_[2])) return;
    vita2d_wait_rendering_done();
    for (vita2d_texture *&t : hold_) {
        if (t) vita2d_free_texture(t);
        t = nullptr;
    }
}

void App::draw_menu() {
    float dt = hold_clock_ < 0 ? 0 : std::min(0.1f, time_ - hold_clock_);
    hold_clock_ = time_;
    if (!hold_failed_ && !hold_[0]) {
        for (vita2d_texture *&t : hold_) {
            t = vita2d_create_empty_texture_rendertarget(SCREEN_W, SCREEN_H, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
            if (!t) hold_failed_ = true;
        }
        if (hold_failed_) {
            log_printf("menu: no memory for the frame pictures, drawn directly");
            reset_menu_hold(true);
        }
    }
    if (hold_failed_) {
        menu_->draw();
        return;
    }
    int cur = 0;
    while (cur == hold_good_ || cur == hold_from_) cur++;
    // the frame into a picture (not vita2d_start_drawing: that would empty
    // the vertex pool in mid-frame)
    ui_->reset_missing();
    vita2d_end_drawing();
    vita2d_start_drawing_advanced(hold_[cur], 0);
    draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 255));
    menu_->draw();
    // blending left holes in the alpha channel: fill it (adds black, alpha 1)
    vita2d_set_blend_mode_add(1);
    draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 255));
    vita2d_set_blend_mode_add(0);
    vita2d_end_drawing();
    vita2d_start_drawing_advanced(nullptr, 0);

    // A frame with missing pictures is shown only when the wait gets long
    // (a picture that never comes must not freeze the menu).
    const bool complete = ui_->missing() == 0;
    const float limit = hold_good_ < 0 ? 8.0f : 2.0f;
    if (complete || hold_wait_ >= limit) {
        if (hold_good_ < 0) {
            hold_from_ = -1;  // first frame: in from black
            hold_fade_ = 0;
            if (complete && !menu_stats_) {
                assets_.log_load_stats("menu pages");
                menu_stats_ = true;
            }
        } else if (hold_wait_ >= 0.1f) {
            hold_from_ = hold_good_;  // after a visible stop: blend over
            hold_fade_ = 0;
        }
        hold_good_ = cur;
        hold_wait_ = 0;
    } else {
        hold_wait_ += dt;
    }
    if (hold_fade_ < 1) hold_fade_ = std::min(1.0f, hold_fade_ + dt / 0.25f);
    if (hold_fade_ >= 1) hold_from_ = -1;

    draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(0, 0, 0, 255));
    if (hold_good_ < 0) {
        // nothing complete yet: black, after a moment three quiet dots
        if (hold_wait_ > 0.6f)
            for (int i = 0; i < 3; i++) {
                float a = 0.35f + 0.35f * std::sin(time_ * 5.0f - i * 0.8f);
                draw::rect(SCREEN_W - 70 + i * 16, SCREEN_H - 30, 8, 8, RGBA8(255, 255, 255, static_cast<int>(a * 255)));
            }
        return;
    }
    auto blit = [](vita2d_texture *t, float alpha) {
        vita2d_draw_texture_tint(t, 0, 0, RGBA8(255, 255, 255, static_cast<int>(alpha * 255 + 0.5f)));
    };
    if (hold_from_ >= 0) {
        blit(hold_[hold_from_], 1);
        blit(hold_[hold_good_], hold_fade_);
    } else {
        blit(hold_[hold_good_], hold_fade_);
    }
}

void App::update_original_menu(float dt) {
    OriginalMenu::Action a = menu_->update(dt, in_);
    // once the start view is complete and the loaders are idle, the girl
    // selection loads in the background (before Start is pressed)
    if (menu_stats_ && !assets_.busy()) menu_->preload_girl_pages();
    // a girl's info, bike or special page is open: her stage loads already
    int want = a == OriginalMenu::None ? menu_->girl_in_focus() : prefetched_;
    if (want != prefetched_) {
        if (prefetched_ >= 0) assets_.drop_prefetch();
        prefetched_ = -1;
        if (StageDef *st = want >= 0 ? rail_stage(rail_list_index(want)) : nullptr) {
            rail_game_->prefetch(st);
            prefetched_ = want;
        }
    }
    if (a == OriginalMenu::Play || a == OriginalMenu::Gallery) {
        if (a == OriginalMenu::Gallery || prefetched_ != menu_->chosen_stage()) assets_.drop_prefetch();
        assets_.log_load_stats("menu");
        reset_menu_hold(true);  // its pictures are not needed in the stage
    }
    switch (a) {
        case OriginalMenu::None: break;
        case OriginalMenu::Quit: quit_ = true; break;
        case OriginalMenu::Gallery: {
            // a complete girl from the gallery grid: photo mode without clothes
            int k = rail_list_index(menu_->chosen_stage());
            StageDef *st = rail_stage(k);
            if (!st) break;
            assets_.unload_level_textures();
            prefetched_ = -1;
            rail_game_->start(st, save_.difficulty, true);
            playing_rail_ = true;
            return_screen_ = Screen::Stages;  // the menu shows the gallery again
            screen_ = Screen::Playing;
            break;
        }
        case OriginalMenu::Play: {
            int k = rail_list_index(menu_->chosen_stage());
            StageDef *st = rail_stage(k);
            if (!st) break;
            stage_choice_ = k;
            assets_.unload_level_textures();  // the menu's pictures, not the prefetched ones
            assets_.end_prefetch();
            prefetched_ = -1;
            RailGame::Options o;
            o.bike = menu_->chosen_bike();
            o.special = menu_->chosen_special();
            o.one_hand = menu_->one_hand();
            o.money = menu_->money();
            o.speed = save_.speed;
            o.deadzone = save_.deadzone;
            rail_game_->start(st, menu_->chosen_difficulty(), false, o);
            playing_rail_ = true;
            return_screen_ = Screen::Stages;
            screen_ = Screen::Playing;
            break;
        }
    }
}

StageDef *App::rail_stage(int list_index) {
    if (list_index < 0 || list_index >= static_cast<int>(rail_stages_.size())) return nullptr;
    if (stage_loaded_ == list_index) return stage_;
    delete stage_;
    stage_ = new StageDef();
    stage_loaded_ = list_index;
    stage_error_.clear();
    if (!stage_->load(rail_stages_[list_index].file, stage_error_)) {
        log_printf("%s", stage_error_.c_str());
        delete stage_;
        stage_ = nullptr;
    }
    return stage_;
}

bool App::rail_unlocked(int i) const {
    // The first three girls are open, every cleared stage opens the next one.
    if (i < 3) return true;
    int prev = rail_stages_[i - 1].index;
    return prev < SaveData::kRailStages && save_.rail_cleared[prev];
}

void App::update_rail_stages() {
    int count = static_cast<int>(rail_stages_.size());
    stage_choice_ = std::min(std::max(0, stage_choice_), count - 1);
    int before = stage_choice_;
    if (in_.hit(SCE_CTRL_UP) && stage_choice_ > 0) stage_choice_--;
    if (in_.hit(SCE_CTRL_DOWN) && stage_choice_ < count - 1) stage_choice_++;
    if (before != stage_choice_) {
        menu_sound();
        assets_.unload_level_textures();
    }
    int nd = static_cast<int>(gdata_.difficulty.size());
    if (in_.hit(SCE_CTRL_LEFT) || in_.hit(SCE_CTRL_LTRIGGER)) {
        save_.difficulty = (save_.difficulty + nd - 1) % nd;
        menu_sound();
    }
    if (in_.hit(SCE_CTRL_RIGHT) || in_.hit(SCE_CTRL_RTRIGGER)) {
        save_.difficulty = (save_.difficulty + 1) % nd;
        menu_sound();
    }
    save_.difficulty = std::min(std::max(0, save_.difficulty), nd - 1);
    if (in_.cancel()) {
        menu_sound();
        save_.save();
        screen_ = Screen::Title;
        return;
    }
    if (in_.confirm() && rail_unlocked(stage_choice_)) {
        StageDef *st = rail_stage(stage_choice_);
        if (!st) return;
        menu_sound();
        save_.save();
        assets_.unload_level_textures();
        RailGame::Options o;
        o.bike = save_.bike;
        o.special = save_.special;
        o.speed = save_.speed;
        o.deadzone = save_.deadzone;
        rail_game_->start(st, save_.difficulty, false, o);
        playing_rail_ = true;
        return_screen_ = Screen::Stages;
        screen_ = Screen::Playing;
    }
}

void App::draw_rail_stages() {
    draw_menu_background();
    draw::text(40, 50, C_WHITE, 1.5f, "Select girl");
    const GameData::Difficulty &d = gdata_.difficulty[std::min(save_.difficulty, static_cast<int>(gdata_.difficulty.size()) - 1)];
    std::string dl = "< " + d.name + " >   lives " + std::to_string(d.lives);
    draw::text(560, 50, C_ACCENT, 1.0f, dl, 2);
    int count = static_cast<int>(rail_stages_.size());
    int first = std::max(0, std::min(stage_choice_ - 4, count - 10));
    for (int i = first; i < std::min(count, first + 10); i++) {
        bool locked = !rail_unlocked(i);
        bool sel = i == stage_choice_;
        float y = 96 + (i - first) * 40;
        if (sel) draw::rect(30, y - 28, 530, 38, RGBA8(70, 40, 110, 170));
        int idx = rail_stages_[i].index;
        std::string label = locked ? "???" : rail_stages_[i].name;
        draw::text(46, y, locked ? C_LOCKED : (sel ? C_ACCENT : C_WHITE), 1.1f, label);
        if (!locked && save_.rail_cleared[idx]) {
            std::string stars(save_.rail_stars[idx], '*');
            draw::text(400, y, RGBA8(255, 220, 90, 255), 1.0f, stars);
            draw::text(550, y, C_DIM, 0.8f, std::to_string(save_.rail_best[idx]), 2);
        }
    }
    if (rail_unlocked(stage_choice_)) {
        StageDef *st = rail_stage(stage_choice_);
        if (st) {
            const Texture *t = assets_.texture(st->preview);
            if (t) draw::fit(t, 590, 20, 350, SCREEN_H - 50);
        } else {
            draw::text(590, 200, C_ERROR, 0.8f, stage_error_);
        }
    }
    draw::text(40, SCREEN_H - 14, C_DIM, 0.8f, "X: start   L/R: difficulty   O: back");
}

void App::update_rail_gallery() {
    std::vector<int> cleared;
    for (int i = 0; i < static_cast<int>(rail_stages_.size()); i++)
        if (save_.rail_cleared[rail_stages_[i].index]) cleared.push_back(i);
    if (in_.cancel()) {
        assets_.unload_level_textures();
        screen_ = Screen::Title;
        return;
    }
    int n = static_cast<int>(cleared.size());
    if (n == 0) return;
    int before = gallery_index_;
    if (in_.hit(SCE_CTRL_RIGHT) || in_.hit(SCE_CTRL_RTRIGGER) || in_.hit(SCE_CTRL_DOWN)) gallery_index_ = (gallery_index_ + 1) % n;
    if (in_.hit(SCE_CTRL_LEFT) || in_.hit(SCE_CTRL_LTRIGGER) || in_.hit(SCE_CTRL_UP)) gallery_index_ = (gallery_index_ + n - 1) % n;
    gallery_index_ = std::min(std::max(0, gallery_index_), n - 1);
    if (before != gallery_index_) {
        menu_sound();
        assets_.unload_level_textures();
    }
    if (in_.confirm()) {
        StageDef *st = rail_stage(cleared[gallery_index_]);
        if (!st) return;
        menu_sound();
        assets_.unload_level_textures();
        rail_game_->start(st, save_.difficulty, true);
        playing_rail_ = true;
        return_screen_ = Screen::Gallery;
        screen_ = Screen::Playing;
    }
}

void App::draw_rail_gallery() {
    draw_menu_background();
    draw::text(40, 50, C_WHITE, 1.5f, "Gallery");
    std::vector<int> cleared;
    for (int i = 0; i < static_cast<int>(rail_stages_.size()); i++)
        if (save_.rail_cleared[rail_stages_[i].index]) cleared.push_back(i);
    if (cleared.empty()) {
        draw::text(SCREEN_W / 2, SCREEN_H / 2, C_WHITE, 1.1f, "Clear a stage to unlock it here.", 1);
        draw::text(40, SCREEN_H - 14, C_DIM, 0.8f, "O: back");
        return;
    }
    int n = static_cast<int>(cleared.size());
    for (int k = 0; k < n && k < 10; k++) {
        int i = cleared[(std::max(0, gallery_index_ - 4) + k) % n];
        bool sel = i == cleared[gallery_index_];
        float y = 96 + k * 40;
        if (sel) draw::rect(30, y - 28, 530, 38, RGBA8(70, 40, 110, 170));
        draw::text(46, y, sel ? C_ACCENT : C_WHITE, 1.1f, rail_stages_[i].name);
        draw::text(550, y, C_DIM, 0.8f, std::to_string(save_.rail_cloth[rail_stages_[i].index]) + "%", 2);
        if (k + 1 >= n) break;
    }
    StageDef *st = rail_stage(cleared[gallery_index_]);
    if (st) {
        const Texture *t = assets_.texture(st->preview);
        if (t) draw::fit(t, 590, 20, 350, SCREEN_H - 50);
    }
    draw::text(40, SCREEN_H - 14, C_DIM, 0.8f, "X: view   Up/Down: browse   O: back");
}

// ---------------------------------------------------------------- error

void App::draw_error() {
    draw::starfield(time_, 0.3f);
    draw::rect(40, 40, SCREEN_W - 80, SCREEN_H - 80, RGBA8(10, 14, 30, 235));
    draw::frame(40, 40, SCREEN_W - 80, SCREEN_H - 80, C_ERROR);
    draw::text(SCREEN_W / 2, 92, C_ERROR, 1.5f, "Game data not found", 1);
    const char *lines[] = {
        "This VPK contains only the Vita engine, no game content.",
        "Run the extractor on your PC, then copy its result so that",
        "this file exists:",
        "    " DSW_DATA_DIR "manifest.json",
        "(gfx/, sfx/, music/ and levels.json sit next to it)",
    };
    float y = 140;
    for (const char *line : lines) {
        draw::text(70, y, C_WHITE, 0.95f, line);
        y += 30;
    }
    // Show what is really there: usually a folder nested one level too deep.
    y += 14;
    draw::text(70, y, C_ERROR, 0.85f, error_);
    y += 26;
    std::string rest = found_;
    for (int line = 0; line < 3 && !rest.empty(); line++) {
        size_t cut = rest.size();
        while (cut > 0 && draw::text_width(0.85f, rest.substr(0, cut)) > SCREEN_W - 170) {
            size_t comma = rest.rfind(", ", cut - 1);
            cut = (comma == std::string::npos || comma == 0) ? cut - 1 : comma + 1;
        }
        draw::text(90, y, C_ACCENT, 0.85f, rest.substr(0, cut));
        rest = rest.substr(cut);
        while (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
        y += 24;
    }
    draw::text(70, SCREEN_H - 92, C_DIM, 0.8f, "Searched paths are listed in " DSW_DATA_DIR "vita-log.txt");
    draw::text(SCREEN_W / 2, SCREEN_H - 60, C_DIM, 0.9f, "Press any button to exit", 1);
}

}  // namespace

int main() {
    // the game on core 0, the audio mixer has core 1 for itself
    sceKernelChangeThreadCpuAffinityMask(sceKernelGetThreadId(), SCE_KERNEL_CPU_MASK_USER_0);
    // Overclock: decoding PNGs and Vorbis is noticeably faster at full speed.
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);

    // The default 1 MB vertex pool overflows (GPU crash) with a few hundred
    // sprites and particles in one frame.
    vita2d_init_advanced(8 * 1024 * 1024);
    vita2d_set_clear_color(RGBA8(0, 0, 0, 255));
    log_open();
    log_printf("Deep Space Waifu Vita %s starting", VITA_VERSION_STRING);

    App *app = new App();
    app->run();
    delete app;

    log_close();
    vita2d_fini();
    sceKernelExitProcess(0);
    return 0;
}
