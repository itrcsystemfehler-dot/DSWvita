// Menu canvas of the original game (stages/menu.json, made by
// tools/stages/dsw_menu.py): a tree of uGUI elements with their positions,
// sprites and texts. The menu code switches parts on and off, changes texts
// and moves elements; this file only loads and draws the tree.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "assets.hpp"
#include "json.hpp"

struct UiText {
    std::string text, font;
    float size = 30;
    int align = 4;  // Unity TextAnchor: 0 upper left ... 4 middle center ... 8 lower right
    unsigned color = 0xFFFFFFFF;
    bool outline = false;
    unsigned outline_color = 0xFF000000;
    float line_spacing = 1;
    bool overflow = false;  // no word wrap
};

struct UiNode {
    std::string name;
    UiNode *parent = nullptr;
    std::vector<UiNode> children;

    // layout (canvas units, y up)
    float px = 0, py = 0, w = 0, h = 0;
    float amin_x = 0.5f, amin_y = 0.5f, amax_x = 0.5f, amax_y = 0.5f;
    float pivot_x = 0.5f, pivot_y = 0.5f;
    float kx = 1, ky = 1, rot = 0;
    float alpha = 1;  // CanvasGroup

    bool has_image = false;
    std::string sprite;
    bool explicit_color = false;
    unsigned color = 0xFFFFFFFF;
    float fill = -1;  // filled image amount
    bool mask = false, button = false;
    bool has_text = false;
    UiText text;

    // state, changed by the menu code
    bool on = true;
    float off_x = 0, off_y = 0;  // added to the position
    float scale = 1;             // multiplies kx, ky
    float extra_rot = 0;
    float fade = 1;              // multiplies the alpha
    unsigned tint = 0xFFFFFFFF;  // multiplies image and text colour
    float fill_x = -1;           // 0..1: draw only the left part (slider fill, bars)

    UiNode *child(const std::string &n);
    // "a/b/c" below this node; nullptr when missing.
    UiNode *find(const std::string &path);
    void set_text(const std::string &t) { text.text = t; }
};

class Ui {
public:
    explicit Ui(Assets &assets);
    ~Ui();

    bool load(const std::string &path, std::string &error);
    const Json &girls() const { return girls_; }

    // Root of a top level tree ("MainMenu", "UnlockGirl") or a path below it.
    UiNode *find(const std::string &path);

    // Draws the node (when it and all its parents are on). view_x/view_y is
    // the canvas point in the middle of the screen.
    void draw(UiNode *node, float view_x, float view_y);

    // Text with one of the game's fonts (screen pixels, y = top of the box).
    void text(const std::string &font, float px_size, float x, float y, float w, float h, int align,
              unsigned color, const std::string &s, bool outline = false, unsigned outline_color = 0xFF000000,
              bool wrap = true);

    // Where the node's centre is on screen, and its size in pixels.
    bool screen_rect(UiNode *node, float view_x, float view_y, float &x, float &y, float &w, float &h);

private:
    struct Xf {
        float x, y, sx, sy, rot, alpha;
    };
    struct FontFile {
        std::vector<char> data;
        std::map<int, void *> sizes;  // vita2d_font per size bucket
        bool tried = false;
    };

    Assets &assets_;
    Json girls_;
    std::vector<UiNode> roots_;
    std::map<std::string, std::string> tex_names_;
    std::map<std::string, FontFile> fonts_;

    Xf world(UiNode *n);
    Xf child_xf(const Xf &parent, UiNode *parent_node, UiNode *n);
    void draw_rec(UiNode *n, const Xf &xf, float view_x, float view_y);
    const Texture *tex(const std::string &name);
    void *font(const std::string &name, int px);
};
