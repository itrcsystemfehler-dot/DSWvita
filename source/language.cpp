#include "language.hpp"

#include <cmath>

#include "audio.hpp"
#include "common.hpp"

namespace {

// Flag buttons in screen order (top row, then bottom row) and the language
// each one selects in the original's LanguageManager.
const char *kButtons[6] = {"Btn_USA", "Btn_Japan", "Btn_China", "Btn_Russia", "Btn_Korean", "Btn_BR"};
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
        if (choice_ != before) play("MenuSelected");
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
            if (!ui_.trigger(intro_, "Intro")) {
                phase_ = Done;  // no intro in start.json: straight to the menu
                return true;
            }
        }
        ui_.update(intro_, dt);
        if (ui_.take_event("SetAudioEffect")) play("DeepSpaceWaifu");
        // the intro clip ends with LoadMenuScene; any button skips it
        bool skip = time_ > 0.3f && (in.confirm() || in.cancel() || in.hit(SCE_CTRL_START) || in.touch_started);
        if (ui_.take_event("LoadMenuScene") || skip || time_ > 8.0f) phase_ = Done;
    }
    return phase_ == Done;
}

void LanguageScreen::draw() {
    if (phase_ == Choose) {
        ui_.draw(select_, 0, 0);
    } else if (intro_ && intro_started_) {
        ui_.draw(intro_, 0, 0);
    }
}
