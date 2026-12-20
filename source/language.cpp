#include "language.hpp"

#include <algorithm>
#include <cmath>

#include "audio.hpp"
#include "draw.hpp"
#include "common.hpp"

namespace {

// splash before the language select: logo, then "loading" (seconds)
constexpr float kSplashLogo = 2.0f;
constexpr float kSplashLoading = 2.0f;

// Flag buttons in screen order (top row, then bottom row) and the language
// each one selects in the original's LanguageManager.
const char *kButtons[6] = {"Btn_USA", "Btn_Japan", "Btn_China", "Btn_Russia", "Btn_Korean", "Btn_BR"};
// each flag has its own sound when it is selected (the eagle for English)
const char *kFlagSound[6] = {"FlagSelect_USASound", "FlagSelect_JapanSound", "China", "Russia", "Korean", "Brazil"};
const int kLanguage[6] = {0, 1, 3, 2, 5, 4};
const float kSpreadX = 1.33f, kSpreadY = 1.22f, kShiftY = 0.14f;

}  // namespace

LanguageScreen::LanguageScreen(Assets &assets, const GameData &data) : assets_(assets), data_(data), ui_(assets) {}

bool LanguageScreen::load(std::string &error) {
    if (!ui_.load(data_path("stages/start.json"), error)) return false;
    select_ = ui_.find("LanguageSelect");
    intro_ = ui_.find("Menu");
    if (!select_) {
        error = "start.json has no LanguageSelect";
        return false;
    }
    for (int i = 0; i < 6; i++) {
        buttons_[i] = select_->child(kButtons[i]);
        if (!buttons_[i]) log_printf("start.json: %s missing", kButtons[i]);
    }
    // The flags are shown as in the original's screen: full size and colour,
    // subtitles fully visible. The scene's own button clips share their names
    // with other menu clips and cannot be told apart, so the chosen flag
    // simply pulses a little instead.
    ui_.set_auto({"SelectLanguage", "Menu", "WhiteScreen"});
    for (UiNode *b : buttons_) {
        if (!b) continue;
        if (UiNode *pop = b->child("Popup_Beta")) pop->alpha = 1;
        // The flag grid of the original is wider than the scene values give
        // with our flat camera (the game's camera is a perspective one);
        // measured against a screenshot of the original.
        b->px *= kSpreadX;
        b->py = b->py * kSpreadY + kShiftY;
    }
    for (const char *k : {"MenuSelected", "MenuPressed", "DeepSpaceWaifu"}) play(std::string("~") + k);
    for (const char *k : kFlagSound) play(std::string("~") + k);
    // The flags and the intro (its TV film is a long row of pictures) are
    // decoded in the background during the splash and the language choice,
    // so the intro does not stop to load its frames.
    assets_.find_texture("splash_bg");  // shown first, so not in the queue
    assets_.request("intro_room");
    ui_.preload(select_, false);
    ui_.preload(intro_, true);
    return true;
}

void LanguageScreen::set_language(int language) {
    for (int i = 0; i < 6; i++)
        if (kLanguage[i] == language) choice_ = i;
}

int LanguageScreen::language() const { return kLanguage[choice_]; }

void LanguageScreen::play(const std::string &name) {
    // "~name" only loads the sound
    bool load_only = !name.empty() && name[0] == '~';
    std::string keyword = load_only ? name.substr(1) : name;
    auto it = sounds_.find(keyword);
    if (it == sounds_.end()) {
        int handle = -1;
        auto clip = data_.sound_clips.find(keyword);
        if (clip != data_.sound_clips.end() && !clip->second.empty()) {
            std::string path = assets_.sound_path(safe_name(clip->second));
            if (!path.empty()) handle = audio::load_sound(path);
        } else if (!assets_.sound_path(keyword).empty()) {
            handle = audio::load_sound(assets_.sound_path(keyword));  // a sound file by its own name
        }
        it = sounds_.emplace(keyword, handle).first;
    }
    if (!load_only && it->second >= 0) audio::play_sound(it->second, 1.0f);
}

void LanguageScreen::choose() {
    play("MenuPressed");
    log_printf("language %d chosen", language());
    select_->on = false;
    phase_ = intro_ ? Intro : Done;
    intro_started_ = false;
    time_ = 0;
}

bool LanguageScreen::update(float dt, const Input &in) {
    time_ += dt;
    if (phase_ == Splash) {
        // the original's splash: the title logo for 2 s, then "loading" for 2 s
        bool skip = time_ > 0.5f && (in.confirm() || in.cancel() || in.hit(SCE_CTRL_START) || in.touch_started);
        // after the two logos the background stays until the intro's
        // pictures are decoded (as the original waits for its first scene)
        bool ready = time_ > kSplashLogo + kSplashLoading && (!assets_.busy() || time_ > 20.0f);
        if (skip || ready) {
            phase_ = Choose;
            time_ = 0;
        }
        return false;
    }
    if (phase_ == Choose) {
        int col = choice_ % 3, row = choice_ / 3;
        int before = choice_;
        if (in.hit(SCE_CTRL_LEFT)) col = (col + 2) % 3;
        if (in.hit(SCE_CTRL_RIGHT)) col = (col + 1) % 3;
        if (in.hit(SCE_CTRL_UP) || in.hit(SCE_CTRL_DOWN)) row = 1 - row;
        choice_ = row * 3 + col;
        if (in.touch_started) {
            for (int i = 0; i < 6; i++) {
                float x, y, w, h;
                if (!buttons_[i] || !ui_.screen_rect(buttons_[i], 0, 0, x, y, w, h)) continue;
                if (std::fabs(in.touch_x - x) < w / 2 && std::fabs(in.touch_y - y) < h / 2) {
                    choice_ = i;
                    choose();
                    return false;
                }
            }
        }
        if (choice_ != before) play(kFlagSound[choice_]);
        float pulse = 0.7f * (1.0f + 0.07f * (0.5f + 0.5f * std::sin(time_ * 6.0f)));
        for (int i = 0; i < 6; i++) {
            if (!buttons_[i]) continue;
            float k = i == choice_ ? pulse : 0.7f;
            buttons_[i]->kx = buttons_[i]->ky = k;
            buttons_[i]->tint = i == choice_ ? 0xFFFFFFFF : RGBA8(215, 215, 215, 255);
        }
        ui_.update(select_, dt);
        if (in.confirm() || in.hit(SCE_CTRL_START)) choose();
        return false;
    }
    if (phase_ == Intro) {
        if (!intro_started_) {
            ui_.update(intro_, 0);  // starts the Menu animator in its idle state
            intro_started_ = true;
            // The original films the Neko Climax sign on a 3D TV in a room. With
            // the room picture the sign sits on its screen, otherwise it fills
            // the screen.
            room_ = assets_.find_texture("intro_room");
            bg_black_ = intro_->find("TransitionWave/BG_Black");
            wave_ = intro_->find("TransitionWave/TRANSITION");
            // The wave is in the sorting layer "Loading", in front of the TV
            // picture and the white flash ("Default", orders 1 and 4), below
            // the logo band (Loading, 20).
            if (wave_) {
                wave_->sorted = true;
                wave_->sort_order = 10;
            }
            if (UiNode *img = intro_->find("TransitionWave/img_INTRO")) {
                float x, y, w, h;
                if (ui_.screen_rect(img, 0, 0, x, y, w, h) && w > 1 && h > 1) {
                    if (room_) {
                        // the TV screen in the 960 x 544 render: x 352..644, y 142..305
                        float ppu = w / std::max(0.001f, std::fabs(img->w * img->kx));
                        img->scale = 292.0f / w;
                        img->off_x = (498.0f - x) / ppu;
                        img->off_y = -(223.5f - y) / ppu;
                        if (bg_black_) bg_black_->tint = 0x00FFFFFF;  // the room shows through
                    } else {
                        img->scale = std::max(SCREEN_W / w, SCREEN_H / h);
                    }
                }
            }
            if (!ui_.trigger(intro_, "Intro")) {
                phase_ = Done;  // no intro in start.json: straight to the menu
                return true;
            }
        }
        ui_.update(intro_, dt);
        place_wave();
        if (ui_.take_event("SetAudioEffect")) play("DeepSpaceWaifu");
        // the intro clip ends with LoadMenuScene; any button skips it
        bool skip = time_ > 0.3f && (in.confirm() || in.cancel() || in.hit(SCE_CTRL_START) || in.touch_started);
        if (ui_.take_event("LoadMenuScene") || skip || time_ > 8.0f) phase_ = Done;
    }
    return phase_ == Done;
}

// In the original a perspective camera looks at the canvas from 8.661 units
// (30 degrees, canvas scale 1.11). The red wave lies at z -6.3, right in front
// of the camera, so one of its units is 676.6 px on screen instead of our 60:
// position and size both grow by that factor, and the wave covers the screen.
void LanguageScreen::place_wave() {
    if (!wave_) return;
    constexpr float kDepth = 676.6f / 60.0f;
    wave_->off_x = wave_->px * (kDepth - 1);
    wave_->off_y = wave_->py * (kDepth - 1);
    wave_->scale = kDepth;
}

void LanguageScreen::draw_splash() {
    // Unity's start screen: behind the logos the picture 13_the_waifu_loading,
    // blurred and darkened (made on the PC: gfx/extra/splash_bg.png)
    const Texture *bg = assets_.find_texture("splash_bg");
    if (bg) {
        draw::cover(bg, 0, 0, SCREEN_W, SCREEN_H);
    } else {
        draw::rect(0, 0, SCREEN_W, SCREEN_H, RGBA8(13, 13, 13, 255));
    }
    bool logo = time_ < kSplashLogo;
    float t = logo ? time_ : time_ - kSplashLogo, len = logo ? kSplashLogo : kSplashLoading;
    float a = std::min(1.0f, std::min(t / 0.4f, (len - t) / 0.4f));
    const Texture *pic = assets_.find_texture(logo ? "Title_Logo_MainGame" : "loading");
    if (pic && a > 0) {
        // the splash shows them at their own size on a 1920 x 1080 screen
        float w = pic->w * pic->scale * SCREEN_W / 1920.0f * 1.4f, h = pic->h * pic->scale * SCREEN_W / 1920.0f * 1.4f;
        draw::fit(pic, (SCREEN_W - w) / 2, (SCREEN_H - h) / 2, w, h,
                  RGBA8(255, 255, 255, static_cast<int>(255 * std::max(0.0f, a))));
    }
}

void LanguageScreen::draw() {
    if (phase_ == Splash) {
        draw_splash();
        return;
    }
    if (phase_ == Intro && room_ && bg_black_ && bg_black_->on) draw::cover(room_, 0, 0, SCREEN_W, SCREEN_H);
    if (phase_ == Choose) {
        ui_.draw(select_, 0, 0);
    } else if (intro_ && intro_started_) {
        ui_.draw(intro_, 0, 0);
    }
}
