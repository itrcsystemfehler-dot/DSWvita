// Menu canvas of the original game (stages/menu.json, made by
// tools/stages/dsw_menu.py): a tree of uGUI elements with their positions,
// sprites and texts. The menu code switches parts on and off, changes texts
// and moves elements; this file only loads and draws the tree.
#pragma once

#include <map>
#include <unordered_map>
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

// Key frames of one animated value. Hermite when slopes are known, else
// linear; step for sprites and on/off.
struct UiCurve {
    std::vector<float> t, v, in, out;
    bool hermite = false;
    bool empty() const { return t.empty(); }
    float eval(float time) const;
    float step(float time) const;
};

// One animation clip (Unity AnimationClip), tracks addressed by a path
// below the node that has the Animator.
struct UiClip {
    struct Track {
        std::string path;
        UiCurve x, y, sx, sy, rot, r, g, b, a, alpha, fill, w, h, active;
        std::vector<std::pair<float, std::string>> sprites;
    };
    float length = 0;
    bool loop = false;
    std::vector<Track> tracks;
    std::vector<std::pair<float, std::string>> events;
};

// Animator controller: states with one clip, triggered transitions.
struct UiController {
    struct Trans {
        std::string to;
        std::vector<std::string> on;  // empty: after the clip ends
    };
    struct State {
        std::string clip;
        float speed = 1;
        std::vector<Trans> trans;
    };
    std::string name, start;
    std::map<std::string, State> states;
    std::vector<Trans> any;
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
    bool rect = true;  // RectTransform; false: plain Transform (sits at the parent's pivot)
    float alpha = 1;  // CanvasGroup
    // Canvas with override sorting: the subtree is drawn after everything of a
    // lower order, whatever its place in the tree (menu.json "so").
    bool sorted = false;
    int sort_order = 0;
    bool below_inside = false;  // a descendant has a negative order (drawn first)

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

    // effects from menu.json: Animator, ShootSpriteChanger (frames),
    // ImageLerpColor (lerp), button selection (bscale, bsprite, bcolor),
    // scrolling texture (uv) and explicit button neighbours (nav)
    std::string anim;
    std::string skin_trigger;  // SkinCheck_AnimTrigger: fired when the node starts
    const UiController *ctrl = nullptr;
    std::string state;
    float anim_t = 0;
    bool anim_auto = false;
    unsigned seen = 0;  // last update the node was active in
    // triggered after being switched on, before its first update: the
    // first update keeps that state (Unity: SetActive(true), then SetTrigger)
    bool keep_state = false;

    std::vector<std::string> frames;
    float frame_dt = 0.1f, frame_t = 0;
    bool frame_loop = true, frame_hide = false;

    struct ColorKey {
        float t, r, g, b;
    };
    std::vector<ColorKey> lerp_c;
    std::vector<std::pair<float, float>> lerp_a;
    float lerp_d = 0, lerp_t = 0;
    bool lerp_loop = true;

    float bscale_x = 0, bscale_y = 0, base_kx = 1, base_ky = 1;
    std::string bscale_to, bsprite_to, bcolor_to;
    std::vector<std::string> bsprite;
    std::vector<unsigned> bcolor;
    bool selected = false;
    float sel_t = 0;
    int sel_anim = -1;

    float uv_x = 0, uv_y = 0, uv_t = 0;
    std::map<char, std::string> nav;  // 'u', 'd', 'l', 'r' -> path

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

    // Runs the effects of all active nodes below root.
    // new_frame false: another root in the same frame (effects of nodes
    // that stay on must not restart).
    void update(UiNode *root, float dt, bool new_frame = true);
    // Animation events (other than DisableThis) fired since the last call
    // that took them, e.g. "LoadMenuScene" at the end of the intro.
    bool take_event(const std::string &name);
    // Animator controllers that run by themselves (the rest only on trigger).
    void set_auto(const std::vector<std::string> &controllers);
    // Back to the Animator's first state (for a node shown again).
    void restart(UiNode *node) {
        if (node && node->ctrl) set_state(node, node->anim_auto ? node->ctrl->start : std::string());
    }
    // Fires an Animator trigger on the node; false when nothing reacts.
    bool trigger(UiNode *node, const std::string &name);
    // Selected look of a button (scale, sprite, colour, "Highlighted").
    void select(UiNode *button, bool on);
    bool has_select_fx(const UiNode *button) const {
        return button && (button->bscale_x > 0 || !button->bsprite.empty() || !button->bcolor.empty());
    }

    // Requests (Assets::request, background loading) every picture the tree
    // below root can show (its sprites, frame lists, selected looks) and
    // those of all animation clips, so that none is read from the memory card
    // in the middle of a stage. Returns the number of pictures requested.
    // keep: they stay loaded between stages
    int preload(UiNode *root, bool with_clips, bool keep = false);
    // Pictures that are not loaded yet are read in the background and show
    // up a few frames later, instead of stopping the screen (menus).
    void set_async(bool on) { async_ = on; }
    // async: pictures that were still loading when draw() wanted them
    int missing() const { return missing_; }
    void reset_missing() { missing_ = 0; }

    // Canvas position of a node's centre (world units) and the inverse for
    // a parent without rotation.
    void world_pos(UiNode *node, float &x, float &y);
    void to_local(UiNode *parent, float wx, float wy, float &lx, float &ly);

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
    bool async_ = false;
    int missing_ = 0;
    Json girls_;
    std::map<std::string, UiClip> clips_;
    std::map<std::string, UiController> ctrls_;
    std::vector<std::string> auto_;
    std::map<std::string, UiNode *> cache_;
    unsigned frame_ = 0;
    float fx_time_ = 0;  // clock of the prismatic pictures

    struct Clip {
        float x0, y0, x1, y1;
    };
    std::vector<Clip> clips_stack_;
    struct Layer {
        int order, seq;
        UiNode *node;
        Xf xf;
        std::vector<Clip> clips;
    };
    std::vector<Layer> layers_;
    void collect_below(UiNode *n, const Xf &xf);
    std::vector<std::string> events_;
    // word-wrapped lines of a text, keyed by text, font, size and width
    struct TextLayout {
        std::vector<std::string> lines;
        std::vector<float> widths;
    };
    std::unordered_map<std::string, TextLayout> layouts_;
    std::unordered_map<std::string, int> fit_;  // best-fit font size of one-line boxes
    int layer_seq_ = 0;
    void clip_push(float x, float y, float w, float h);
    void clip_pop();
    void apply_clip_rect();

    void update_rec(UiNode *n, float dt);
    void set_state(UiNode *n, const std::string &state);
    void apply_clip(UiNode *n, const UiClip &c, float t);
    UiNode *resolve(const std::string &path);
    std::vector<UiNode> roots_;
    std::map<std::string, FontFile> fonts_;

    Xf world(UiNode *n);
    Xf child_xf(const Xf &parent, UiNode *parent_node, UiNode *n);
    void draw_rec(UiNode *n, const Xf &xf, float view_x, float view_y);
    const Texture *tex(const std::string &name);
    void *font(const std::string &name, int px);
};
