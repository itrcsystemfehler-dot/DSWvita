// The menus of the original game, drawn from its own layout (menu.json):
// main menu, options, credits, the world map and the phone ("swipe") girl
// selection, the girl's info page and the game mode (difficulty) choice.
#pragma once

#include <functional>
#include <map>
#include <unordered_map>
#include <string>
#include <vector>

#include "assets.hpp"
#include "input.hpp"
#include "stage.hpp"
#include "ui.hpp"

struct MenuProgress {
    std::vector<int> *best = nullptr;   // per stage index
    std::vector<int> *stars = nullptr;  // 0..5
    std::vector<int> *cloth = nullptr;  // percent
    int *difficulty = nullptr;
    float *music_volume = nullptr, *sound_volume = nullptr;
    int *tinder = nullptr;      // 1: phone ("tinder") girl selection, 0: world map (default)
    int *last_stage = nullptr;  // stage played last, -1: none
    int *bike = nullptr;        // 0..2 (bikes.hpp)
    int *special = nullptr;     // bikes::Special
    std::function<void()> save;
    std::function<void()> reset_save;
    std::function<bool(int)> stage_exists;          // stage_N.json is there
    std::function<std::string(int)> stage_preview;  // sprite for girls without a card image
};

class OriginalMenu {
public:
    enum Action { None, Play, Gallery, Quit };

    OriginalMenu(Assets &assets, Ui &ui, const GameData &data, MenuProgress progress);

    void enter_main();
    // Back from a stage: the phone shows that girl again (or the gallery,
    // when the stage was opened there).
    void enter_girls(int stage_index);

    Action update(float dt, const Input &in);
    void draw();

    int chosen_stage() const { return chosen_stage_; }
    int chosen_difficulty() const { return difficulty_; }
    int chosen_bike() const { return bike_; }
    int chosen_special() const { return special_; }
    bool one_hand() const { return one_hand_; }
    bool money() const { return money_; }  // bonus stage: the MONEY special (a bomb)
    // The stage of the girl whose info, bike or special page is open (her
    // stage can load in the background), -1 elsewhere.
    int girl_in_focus() const;
    // Requests the pictures of the start view; preload_girl_pages() those of
    // the girl selection and its pages (when it opens), so that they are
    // ready before they are shown.
    void preload_pages();
    void preload_girl_pages();

private:
    enum Screen { Main, QuitAsk, Options, Sounds, Controls, ResetAsk, Credits, Phone, Map, Info, OneHand, Bike, Special, GameMode, Launch, GalleryGrid };
    struct Girl {
        int stage = 0;
        std::string name, map_name, card_name, logo, card, job, blood, tags, description;
        int stars_needed = 0;
        bool bonus = false, dlc = false;
        std::string avatar;  // selectorSprite (gallery tile)
    };

    Assets &assets_;
    Ui &ui_;
    const GameData &data_;
    MenuProgress prog_;
    std::vector<Girl> girls_;
    std::map<std::string, int> sounds_;

    Screen screen_ = Main;
    float time_ = 0, screen_time_ = 0;
    int main_choice_ = 0, quit_choice_ = 0, option_choice_ = 0, sound_choice_ = 0, reset_choice_ = 0;
    int girl_ = 0;
    bool girl_pages_ = false;  // their pictures were requested
    int difficulty_ = 2;
    int chosen_stage_ = -1;
    // pages between the info page and the game mode
    int bike_ = 0, special_ = 0, onehand_choice_ = 1;
    bool one_hand_ = false, money_ = false;
    bool girl_complete() const;
    void enter_bike();
    void draw_pages();
    // after GO!: back to the city, the bike jumps off over the water and a
    // black curtain sweeps over the screen (Motorbike_MainMenu_Loading)
    float launch_t_ = 0;
    int launch_sounds_ = 0;
    float end_x_ = 0;
    void reset_launch();
    // gallery (Menu_Gallery): page 0 the 13 main girls + ACADEMY, page 1 the
    // 7 Academy girls + back arrow; a complete girl (97 %) opens photo mode
    int gal_page_ = 0, gal_sel_ = 0;
    bool from_gallery_ = false;
    int gallery_girl(int page, int tile) const;  // index into girls_, -1: none
    void update_gallery(int dx, int dy, bool ok, bool back, const Input &in, Action &out);
    void draw_gallery();
    // bike select: the preview ship shoots its pattern (screen pixels)
    struct PreviewShot {
        float x, y, vx, w, h;
        float rot = 0;   // clockwise, radians, on top of "tip down"
        float vy = 0;    // extra speed upwards (the spread group grows)
        float age = 0;
        bool grow = false;
    };
    std::vector<PreviewShot> shots_;
    float shot_cd_ = 0;
    void update_shots(float dt);
    void draw_shots();

    // camera: canvas point in the screen centre
    float view_y_ = 0, view_from_ = 0, view_to_ = 0, view_t_ = 1;
    // card swipe: -1 left (nope), +1 right (go), 0 none
    int swipe_ = 0;
    float swipe_t_ = 0;
    float info_fade_ = 0;
    float nav_cool_ = 0;
    float last_lx_ = 0, last_ly_ = 0;

    // world map (GirlSelect_Map): the bear drives along the map's buttons
    struct World {
        UiNode *node = nullptr, *start = nullptr, *next = nullptr;
        std::vector<UiNode *> buttons;
    };
    World worlds_[2];
    int world_ = 0;
    UiNode *map_ = nullptr, *map_sel_ = nullptr, *bear_at_ = nullptr;
    UiNode *ms_ = nullptr, *bear_ = nullptr, *bear_move_ = nullptr, *bear_stop_ = nullptr, *bear_go_ = nullptr;
    std::vector<UiNode *> bear_path_;
    bool bear_moving_ = false, from_map_ = false;
    float map_scroll_ = 0;
    float toggle_cool_ = 0;
    std::map<UiNode *, int> map_girl_;  // avatar button -> girl index

    void setup_map();
    void enter_map(bool jump);
    void map_select(UiNode *b);
    bool map_valid(UiNode *b) const;
    void map_point(UiNode *b, float &x, float &y);
    std::vector<UiNode *> map_route(UiNode *from, UiNode *to);
    void update_map(float dt, int dx, int dy, bool ok, bool back, bool toggle);
    void show_world(int w);
    void place_map();
    void fade(UiNode *node, bool on);

    UiNode *root_ = nullptr;
    // below MainMenu, cached; a missing required path is logged once
    UiNode *n(const std::string &path, bool required = true);
    std::unordered_map<std::string, UiNode *> nodes_;  // n() results; the tree never changes after load

    void setup_nodes();
    void show(const std::string &path, bool on);
    void set_text(const std::string &path, const std::string &text);
    void set_sprite(const std::string &path, const std::string &sprite);
    void go(Screen s);
    void pan_to(float y);

    int total_stars() const;
    bool unlocked(int girl) const;
    int girls_unlocked() const;
    int next_needed() const;
    static std::string card_picture(const Girl &g) { return g.card.empty() ? g.logo : "CARDFX_" + g.card; }
    void fill_card(const std::string &card_path, int girl);
    void fill_girl();

    int sound(const std::string &keyword);
    void play(const std::string &keyword, float volume = 1.0f);

    // stick and D-pad with repeat: returns -1/0/+1
    int axis_x(const Input &in);
    int axis_y(const Input &in);
};
