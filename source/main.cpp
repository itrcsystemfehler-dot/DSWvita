// Deep Space Waifu Vita - entry point and menus.
//
// The VPK contains only this engine. All artwork, sound and music are
// extracted from the player's own copy of the game by tools/extractor and
// copied to ux0:data/DeepSpaceWaifu/ on the memory card.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <psp2/kernel/processmgr.h>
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
        if (!write_file(data_path("save.json"), j.dump())) log_printf("could not write save.json");
    }
};

enum class Screen { Error, Title, Stages, Playing, Gallery, Options };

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
    void menu_sound() { audio::play_sound(sfx_.menu, 0.6f); }

    void update(float dt);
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
    if (!cfg_.load(error_)) return false;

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
    save_.unlocked = std::min(save_.unlocked, static_cast<int>(cfg_.levels.size()));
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
        audio::play_music(assets_.music_path(cfg_.menu_music));
    } else {
        log_printf("data error: %s", error_.c_str());
        screen_ = Screen::Error;
    }

    SceUInt64 last = sceKernelGetProcessTimeWide();
    while (!quit_) {
        SceUInt64 now = sceKernelGetProcessTimeWide();
        float dt = std::min((now - last) / 1000000.0f, 1.0f / 20.0f);
        last = now;
        time_ += dt;

        in_.update();
        update(dt);

        vita2d_start_drawing();
        vita2d_clear_screen();
        draw();
        vita2d_end_drawing();
        vita2d_swap_buffers();
    }

    audio::shutdown();
    draw::shutdown();
    delete game_;
}

void App::update(float dt) {
    switch (screen_) {
        case Screen::Error:
            if (in_.hit(SCE_CTRL_START) || in_.confirm() || in_.cancel()) quit_ = true;
            break;
        case Screen::Title: update_title(); break;
        case Screen::Stages: update_stages(); break;
        case Screen::Playing: update_playing(dt); break;
        case Screen::Gallery: update_gallery(); break;
        case Screen::Options: update_options(); break;
    }
}

void App::draw() {
    switch (screen_) {
        case Screen::Error: draw_error(); break;
        case Screen::Title: draw_title(); break;
        case Screen::Stages: draw_stages(); break;
        case Screen::Playing: game_->draw(); break;
        case Screen::Gallery: draw_gallery(); break;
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
                stage_choice_ = std::min(stage_choice_, save_.unlocked - 1);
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
    audio::play_music(assets_.music_path(cfg_.menu_music));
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
    // Overclock: decoding PNGs and Vorbis is noticeably faster at full speed.
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);

    vita2d_init();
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
