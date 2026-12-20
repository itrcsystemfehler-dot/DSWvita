// The first screen of the original game (scene MainGame_Start): language
// select with the 18+ disclaimer, then the short intro into the main menu.
// Drawn from stages/start.json, made by tools/stages/dsw_menu.py.
#pragma once

#include <map>
#include <string>

#include "assets.hpp"
#include "input.hpp"
#include "stage.hpp"
#include "ui.hpp"

class LanguageScreen {
public:
    LanguageScreen(Assets &assets, const GameData &data);
    bool load(std::string &error);
    // language: LanguageManager index (0 English, 1 Japanese, 2 Russian,
    // 3 Chinese, 4 Portuguese BR, 5 Korean); preselects that flag
    void set_language(int language);
    int language() const;
    // true once the intro has ended (or was skipped)
    bool update(float dt, const Input &in);
    void draw();

private:
    enum Phase { Splash, Choose, Intro, Done };
    Assets &assets_;
    const GameData &data_;
    Ui ui_;
    UiNode *select_ = nullptr, *intro_ = nullptr;
    UiNode *buttons_[6] = {};
    int choice_ = 0;  // index into kButtons (3 x 2 grid, as on screen)
    Phase phase_ = Splash;
    // the intro's 3D room, rendered once on the PC (gfx/extra/intro_room.png)
    const Texture *room_ = nullptr;
    UiNode *bg_black_ = nullptr;
    // the red wave (TRANSITION), drawn at its depth in the original
    UiNode *wave_ = nullptr;
    void place_wave();
    void draw_splash();
    float time_ = 0;
    bool intro_started_ = false;
    std::map<std::string, int> sounds_;
    void play(const std::string &keyword);
    void choose();
};
