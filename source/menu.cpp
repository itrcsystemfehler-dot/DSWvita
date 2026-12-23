#include "menu.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "audio.hpp"
#include "bikes.hpp"
#include "common.hpp"
#include "draw.hpp"

namespace {

// Paths below the menu tree "MainMenu" of MainGame_Menu.
const std::string S = "Menu_Start";
const std::string SO = S + "/Select_Options";
const std::string OPT = SO + "/Select_Option";
const std::string MO = SO + "/MenuOptions";
const std::string BO = MO + "/Buttons_Options";
const std::string CR = SO + "/Credits";
const std::string L = "Menu_LevelSelect";
const std::string GC = L + "/GirlChoices";
const std::string PH = GC + "/cellphone";
const std::string CARD = PH + "/LevelImg/LevelsMask/Level";
const std::string BEHIND = PH + "/LevelImg/LevelsMask/BehindLevel";
const std::string GI = GC + "/GirlInformation";
const std::string GM = GI + "/Gameplay";
const std::string BC = L + "/btnChoice";
const std::string OH = GI + "/OneHandModeScreen";
const std::string BS = GI + "/BikeSelect";
const std::string SS = GI + "/SpecialSelect";
const std::string NS = SS + "/NormalSpecials/GirlSpecialCheck";
const std::string SUM = SS + "/SummerSpecial/GirlSpecialCheck";
const std::string MAP = GC + "/GirlSelect_Map";
const std::string MS = MAP + "/MapSelector";
const std::string MCARD = MAP + "/GirlCard/LevelImg/LevelsMask/Level";
const std::string MINFO = MAP + "/Girl_UnlockInfos";

// Animator controllers that play by themselves; the others are the original's
// script driven ones (camera, menu panels, card swipe) that the code does.
const std::vector<std::string> kAutoAnimators = {
    "Title_Letters", "TextStart", "Star",  "Topbar_Points",       "CityMapBG",        "Tower",
    "MenuGirls",     "SelectLanguage",     "DlcLogoChangeSprite", "BtnGirl_MapSelector", "TinderMenuDisable",
    "Motorbike_MainMenu", "MultipleGallery"};

constexpr float BEAR_SPEED = 800;  // MapSelector pixels per second (NavMesh agent speed 10)
constexpr float MAP_ZOOM = 0.86f;  // size of the map at its start zoom, measured on the PC version

const char *kMainButtons[] = {"Btn_StartHD", "Btn_GalleryMode", "Btn_Options", "Btn_Credits", "Btn_Quit"};
const char *kOptionButtons[] = {"Btn_Controls", "Btn_Sounds", "Btn_ResetSave", "Btn_BackOptions"};
const char *kDiffButtons[] = {"Btn_Mouse", "Btn_SuperCasual", "Btn_Casual", "Btn_Faster", "Btn_Gentleman"};
const char *kDiffHp[] = {"Txt_HpMouse", "Txt_HpSuperCasual", "Txt_HpCasual", "Txt_HpFaster", "Txt_HpGentleman"};

constexpr unsigned C_WHITE = RGBA8(255, 255, 255, 255);
constexpr unsigned C_DIM = RGBA8(165, 165, 175, 255);
constexpr unsigned C_YELLOW = RGBA8(255, 236, 80, 255);

std::string upper(std::string s) {
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

// "Tomoko Aoi, 18" -> "Tomoko, 18" (the card shows the first name and the age).
std::string card_name(const std::string &a, const std::string &b) {
    const std::string &src = a.find(',') != std::string::npos ? a : b;
    size_t comma = src.find(',');
    std::string name = src.substr(0, comma);
    size_t sp = name.find(' ');
    std::string first = sp == std::string::npos ? name : name.substr(0, sp);
    if (comma == std::string::npos) return first;
    return first + src.substr(comma);
}

std::string thousands(int v) {
    std::string s = std::to_string(std::max(0, v));
    for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<size_t>(i), ".");
    return s;
}

// The descriptions keep "\n" as two characters.
std::string unescape(std::string s) {
    for (size_t p = s.find("\\n"); p != std::string::npos; p = s.find("\\n", p)) s.replace(p, 2, "\n");
    return s;
}

float ease(float t) {
    t = std::min(1.0f, std::max(0.0f, t));
    return t * t * (3 - 2 * t);
}

void hide_pc_hints(UiNode &n) {
    // Keyboard hints ("ESC" key, space bar): the controller icons stay.
    if (n.name == "Img_EscKey" || n.name == "Img_Space") n.on = false;
    if (n.has_text && (n.text.text == "ESC" || n.text.text == "ENTER")) n.on = false;
    for (UiNode &c : n.children) hide_pc_hints(c);
}

}  // namespace

OriginalMenu::OriginalMenu(Assets &assets, Ui &ui, const GameData &data, MenuProgress progress)
    : assets_(assets), ui_(ui), data_(data), prog_(std::move(progress)) {
    root_ = ui_.find("MainMenu");
    const Json &gs = ui_.girls();
    for (size_t i = 0; i < gs.size(); i++) {
        const Json &g = gs[i];
        Girl x;
        x.stage = g["index"].integer(static_cast<int>(i));  // girl i plays stage_i.json
        if (prog_.stage_exists && !prog_.stage_exists(x.stage)) continue;
        x.name = g["achievKey"].str(g["girlName"].str());
        x.map_name = g["girlName"].str();  // DLC girls: "Voula Hirose, 25"
        if (x.map_name.find(',') != std::string::npos) x.map_name = x.map_name.substr(0, x.map_name.find(','));
        x.card_name = card_name(g["achievKey"].str(), g["girlName"].str());
        x.logo = g["logo"].str();
        // the phone shows the girl's card (arrCardsHDMat, always dressed),
        // never the logo or a stage picture. Four cards are missing from the
        // manifest or have a name taken by another picture: CARD_GIRL_N in
        // gfx/extra (v14 update).
        x.card = g["cardTexture"].str();
        for (char &c : x.card)
            if (c == ' ') c = '_';
        if (x.card == "GIRL_10" || x.card == "GIRL_11" || x.card == "GIRL_12" || x.card == "GIRL_21") x.card = "CARD_" + x.card;
        x.job = upper(g["job_en"].str());
        x.blood = g["bloodType_en"].str();
        x.tags = unescape(g["tag_en"].str());
        x.description = unescape(g["description_en"].str());
        x.stars_needed = g["unlockByStars"].integer(1) ? g["qntStarsToUnlock"].integer(0) : 0;
        x.bonus = g["isBonusStage"].integer(0) != 0;
        x.dlc = g["dlcType"].integer(0) != 0;
        x.avatar = g["selectorSprite"].str();
        girls_.push_back(x);
    }
    if (prog_.difficulty) difficulty_ = *prog_.difficulty;
    if (prog_.bike) bike_ = std::min(bikes::kCount - 1, std::max(0, *prog_.bike));
    if (prog_.special) special_ = std::min(bikes::kSpecials - 1, std::max(0, *prog_.special));
    ui_.set_auto(kAutoAnimators);
    setup_nodes();
    for (const char *k : {"MenuSelected", "MenuPressed", "BtnMenuBack", "CardFlip", "OnYesClick"}) sound(k);
    log_printf("original menu: %u girls", static_cast<unsigned>(girls_.size()));
}

int OriginalMenu::girl_in_focus() const {
    bool page = screen_ == Info || screen_ == OneHand || screen_ == Bike || screen_ == Special || screen_ == GameMode ||
                screen_ == Launch;
    if (!page || girls_.empty() || girl_ < 0 || girl_ >= static_cast<int>(girls_.size())) return -1;
    return girls_[girl_].stage;
}

void OriginalMenu::preload_pages() {
    // only the start view: the rest comes when the girl selection opens
    // (loading everything at once made the start slow, v19 log)
    int n = ui_.preload(this->n(S, false), false);
    girl_pages_ = false;
    log_printf("menu: %d start pictures requested", n);
}

void OriginalMenu::preload_girl_pages() {
    // the world map, phone, info, bike and special pages; the gallery is left
    // out (every girl, rarely opened)
    if (girl_pages_) return;
    girl_pages_ = true;
    int n = ui_.preload(this->n(L, false), false);
    for (int i = 0; i < bikes::kCount; i++) {
        const bikes::Bike &bk = bikes::get(i);
        for (const auto *list : {&bk.idle, &bk.menu})
            for (const char *f : *list) assets_.request(f);
        assets_.request(bk.shot);
    }
    for (int i = 0; i < bikes::kSpecials; i++) assets_.request(bikes::special(i).preview);
    for (const char *f : {"money_selected", "CORN_1", "CORN_2"}) assets_.request(f);
    log_printf("menu: %d girl selection pictures requested", n);
}

UiNode *OriginalMenu::n(const std::string &path, bool required) {
    auto it = nodes_.find(path);
    if (it != nodes_.end()) return it->second;
    UiNode *x = root_ ? root_->find(path) : nullptr;
    if (!x && required) log_printf("menu.json: %s missing", path.c_str());
    nodes_[path] = x;
    return x;
}

void OriginalMenu::show(const std::string &path, bool on) {
    if (UiNode *x = n(path)) x->on = on;
}

void OriginalMenu::set_text(const std::string &path, const std::string &text) {
    if (UiNode *x = n(path)) x->set_text(text);
}

void OriginalMenu::set_sprite(const std::string &path, const std::string &sprite) {
    if (UiNode *x = n(path)) {
        x->has_image = true;
        x->sprite = sprite;
    }
}

void OriginalMenu::setup_nodes() {
    if (!root_) return;
    hide_pc_hints(*root_);
    // The phone's two cards have a white picture without a sprite; the front
    // one covers the card behind it and its name (both names sit at the same
    // place), as in the original.
    for (const std::string &c : {CARD, BEHIND})
        if (UiNode *x = n(c, false))
            if (x->has_image && x->sprite.empty()) x->explicit_color = true;
    for (const char *p : {"Social", "Select_Options/TextStart", "Select_Options/Select_Option/BtnDummy_StartTinder",
                          "Select_Options/Select_Option/BtnDummy_StartMap"})
        show(S + "/" + p, false);
    show(BO + "/Btn_OpenSSFolder", false);
    show(BO + "/Btn_Graphics", false);
    show(MO + "/Controls/Btn_InputChanger", false);
    show(MO + "/Controls/Img_Controls", false);
    for (const char *p : {"Btn_Facebook", "Btn_Youtube", "Btn_Twitter", "Btn_Discord", "Txt_VisitUs", "Btn_Feedback"})
        show(CR + "/Social/" + p, false);
    // R shows / hides the world map: the R picture stays, the PC pad icon goes
    for (const std::string &b : {PH + "/Btn_BackToMapSelector", MAP + "/Btn_BackToTinder"})
        show(b + "/Img_EscController", false);
    for (const char *p : {"OneHandModeScreen", "BikeSelect", "SpecialSelect", "Gameplay", "BlockBtn_Back",
                          "Description/ElizaBeth", "Description/Normal/TextMeshPro Text"})
        show(GI + "/" + p, false);
    for (const char *p : {"Select_Speed", "Select_Deadzone", "Img_BreakLine", "Popup_Mouse", "Popup_Gentle"})
        show(GM + "/" + p, false);
    show(BC + "/Btn_OneHandMode", false);
    show(CARD + "/TinderLockedGirl/DlcAcademy", false);
    show(CARD + "/UnlockGirl_Animation", false);
    setup_map();
    // Lives per difficulty, as OnStartDificultyHPText writes them.
    for (int i = 0; i < 5 && i < static_cast<int>(data_.difficulty.size()); i++)
        set_text(GM + "/Dificulty/" + kDiffButtons[i] + "/" + kDiffHp[i], "x" + std::to_string(data_.difficulty[i].lives));
    go(Main);
}

// ----------------------------------------------------------------- state

void OriginalMenu::enter_main() {
    reset_launch();
    preload_pages();
    go(Main);
}

// The bike and the curtain back where they were before GO!.
void OriginalMenu::reset_launch() {
    UiNode *bg = n(S + "/BG_Other", false);
    if (!bg) return;
    ui_.restart(bg);
    show(S + "/BG_Other/Motorcicle", true);
    show(S + "/BG_Other/Motorcicle 2", false);
    if (UiNode *e = n(S + "/BG_Other/MOUNTAINS END", false)) {
        if (end_x_ == 0) end_x_ = e->px;
        e->px = end_x_;
    }
    if (UiNode *b = n(S + "/BG_Other/Balloon_LetsGo", false)) b->alpha = 0;
}

void OriginalMenu::enter_girls(int stage_index) {
    reset_launch();
    preload_pages();  // the stage freed the menu's pictures
    preload_girl_pages();
    if (from_gallery_) {
        from_gallery_ = false;
        go(GalleryGrid);
        return;
    }
    for (size_t i = 0; i < girls_.size(); i++)
        if (girls_[i].stage == stage_index) girl_ = static_cast<int>(i);
    bool tinder = !map_ || (prog_.tinder && *prog_.tinder == 1);
    if (!tinder) enter_map(true);
    go(tinder ? Phone : Map);
    view_y_ = view_to_;
    view_t_ = 1;
}

// Shows a part, or lets its Animator fade it out (TinderMenuDisable: 0.5 s).
void OriginalMenu::fade(UiNode *x, bool on) {
    if (!x) return;
    if (on) {
        if (!x->on || x->state != (x->ctrl ? x->ctrl->start : std::string())) ui_.restart(x);
        x->on = true;
        x->alpha = 1;
    } else if (x->on && !ui_.trigger(x, "Disable")) {
        x->on = false;
    }
}

void OriginalMenu::pan_to(float y) {
    view_from_ = view_y_;
    view_to_ = y;
    view_t_ = 0;
}

void OriginalMenu::go(Screen s) {
    screen_ = s;
    screen_time_ = 0;
    show("Menu_Gallery", s == GalleryGrid);
    show(S, s != GalleryGrid);
    if (s == GalleryGrid) {
        // the gallery covers the start view
        if (UiNode *g = n("Menu_Gallery", false)) g->kx = g->ky = 1;
        show("Menu_Gallery/BigGirl_UI", false);
        view_y_ = view_to_ = 0;
        view_t_ = 1;
        return;
    }
    bool start = s == Main || s == QuitAsk || s == Options || s == Sounds || s == Controls || s == ResetAsk ||
                 s == Credits || s == Launch;
    if (start) {
        if (s == Launch) {
            show(GI, false);
            fade(n(PH), false);
            if (map_) fade(map_, false);
        }
        bool opts = s == Options || s == Sounds || s == Controls || s == ResetAsk;
        show(OPT, s == Main || s == QuitAsk);
        show(SO + "/TextStart", false);
        show(OPT + "/Btn_Quit/AreYouSure_Holder", s == QuitAsk);
        show(MO, opts);
        show(BO, s == Options || s == ResetAsk);
        show(BO + "/Btn_ResetSave/AreYouSure_Holder", s == ResetAsk);
        show(MO + "/Sounds", s == Sounds);
        show(MO + "/Controls", s == Controls);
        show(CR, s == Credits);
        show(SO + "/WaifuScreen", s == Main || s == QuitAsk);
        show(SO + "/Title_Letters", s != Credits && s != Launch);
        show(SO + "/ShadowTitle_Letters", s != Credits && s != Launch);
        if (view_to_ != 0) pan_to(0);
        return;
    }
    // girl selection
    preload_girl_pages();
    if (UiNode *l = n(L)) {
        // the camera looks a bit above the panel's origin (phone and texts)
        float y = l->py + 2.0f;
        if (std::fabs(view_to_ - y) > 0.01f) pan_to(y);
    }
    fade(n(PH), s == Phone);
    if (map_) fade(map_, s == Map);
    show(GI, s == Info || s == OneHand || s == Bike || s == Special || s == GameMode);
    show(BC, s == Info);
    show(GM, s == GameMode);
    show(OH, s == OneHand);
    show(BS, s == Bike);
    show(SS, s == Special);
    if (s == Special) {
        show(SS + "/NormalSpecials", !money_);
        show(SS + "/SummerSpecial", money_);
    }
    for (const char *p : {"HighScore", "Description", "Hashtags"}) show(GI + "/" + p, s == Info);
    swipe_ = 0;
    swipe_t_ = 0;
    if (s == Info && info_fade_ <= 0) info_fade_ = 0.001f;
    if (s == Phone) info_fade_ = 0;
    fill_girl();
}

// --------------------------------------------------------------- world map

void OriginalMenu::setup_map() {
    map_ = root_ ? root_->find(MAP) : nullptr;
    if (!map_) return;
    ms_ = root_->find(MS);
    bear_ = root_->find(MS + "/Map_PlayerBear");
    UiNode *w0 = root_->find(MS + "/World_MainGame"), *w1 = root_->find(MS + "/World_MainGame_Academy");
    if (!ms_ || !bear_ || !w0) {
        log_printf("menu.json: world map incomplete, the phone selection is used");
        map_ = nullptr;
        return;
    }
    bear_move_ = bear_->child("Map_PlayerBear_BikeMoving");
    bear_stop_ = bear_->child("Map_PlayerBear_BearStopped");
    bear_go_ = bear_->child("Btn_Yes_Map");
    show(MAP + "/KoboldUnlock_Anim", false);
    show(MAP + "/EmpyBtn_FixTarget", false);
    show(MINFO + "/GirlInfo_Items", false);
    show(MINFO + "/Slider_Zoom", false);
    show(MCARD + "/GirlStatus_FlatJustice", false);
    show(CARD + "/GirlStatus_FlatJustice", false);  // Flat Justice mode only (phone swipe card)
    show(MCARD + "/TinderLockedGirl/DlcAcademy", false);
    show(MCARD + "/PixelGirls", false);
    UiNode *worlds[2] = {w0, w1};
    for (int w = 0; w < 2; w++) {
        World &wd = worlds_[w];
        wd.node = worlds[w];
        if (!wd.node) continue;
        if (UiNode *cw = wd.node->child("ChangeWorld")) {
            if (UiNode *dlc = cw->child("DlcAcademy")) dlc->on = false;  // the DLC is on the Vita
            wd.next = cw->child("NextWorld");
        }
        if (UiNode *paths = wd.node->child("Paths")) {
            wd.start = paths->child("Start");
            for (UiNode &p : paths->children) wd.buttons.push_back(&p);
        }
        if (wd.next) wd.buttons.push_back(wd.next);
        for (UiNode &c : wd.node->children) {
            if (!c.button) continue;
            int gi = -1;
            for (size_t i = 0; i < girls_.size(); i++)
                if (girls_[i].map_name == c.name) gi = static_cast<int>(i);
            if (gi < 0) {
                c.on = false;  // a girl without stage file
                continue;
            }
            map_girl_[&c] = gi;
            wd.buttons.push_back(&c);
        }
    }
    // the second world needs girls on it
    bool academy = false;
    for (auto &kv : map_girl_)
        if (worlds_[1].node && kv.first->parent == worlds_[1].node) academy = true;
    if (!academy && worlds_[0].next) worlds_[0].next->on = false;
    show_world(0);
}

// The map lies 1.15 behind the canvas (Map_MapMovement zoom): the perspective
// camera shows it smaller, about the middle of the screen.
void OriginalMenu::place_map() {
    float cx, cy;
    ui_.to_local(map_, 0, view_to_, cx, cy);
    ms_->scale = MAP_ZOOM;
    ms_->off_x = MAP_ZOOM * map_scroll_ + (1 - MAP_ZOOM) * (cx - ms_->px);
    ms_->off_y = (1 - MAP_ZOOM) * (cy - ms_->py);
}

void OriginalMenu::show_world(int w) {
    world_ = w;
    for (int i = 0; i < 2; i++)
        if (worlds_[i].node) worlds_[i].node->on = i == w;
}

bool OriginalMenu::map_valid(UiNode *b) const {
    if (!b) return false;
    for (UiNode *p = b; p && p != map_; p = p->parent)
        if (!p->on) return false;
    auto it = map_girl_.find(b);
    return it == map_girl_.end() || unlocked(it->second);
}

void OriginalMenu::map_point(UiNode *b, float &x, float &y) {
    float wx, wy;
    ui_.world_pos(b, wx, wy);
    ui_.to_local(ms_, wx, wy, x, y);
}

// Shortest way over the buttons' neighbours (the roads of the map).
std::vector<UiNode *> OriginalMenu::map_route(UiNode *from, UiNode *to) {
    std::vector<UiNode *> out;
    if (!to) return out;
    if (!from || from == to) {
        out.push_back(to);
        return out;
    }
    const World &wd = worlds_[world_];
    std::map<UiNode *, UiNode *> prev;
    std::vector<UiNode *> queue{from};
    prev[from] = nullptr;
    for (size_t qi = 0; qi < queue.size() && !prev.count(to); qi++) {
        UiNode *c = queue[qi];
        std::vector<UiNode *> next;
        for (const auto &kv : c->nav)
            if (UiNode *x = ui_.find(kv.second)) next.push_back(x);
        for (UiNode *o : wd.buttons)  // roads go both ways
            for (const auto &kv : o->nav)
                if (ui_.find(kv.second) == c) next.push_back(o);
        for (UiNode *x : next)
            if (!prev.count(x) && x->on) {
                prev[x] = c;
                queue.push_back(x);
            }
    }
    if (!prev.count(to)) {
        out.push_back(to);
        return out;
    }
    for (UiNode *x = to; x && x != from; x = prev[x]) out.insert(out.begin(), x);
    return out;
}

void OriginalMenu::map_select(UiNode *b) {
    if (!b || b == map_sel_) return;
    if (map_sel_) ui_.select(map_sel_, false);
    map_sel_ = b;
    ui_.select(b, true);
    UiNode *from = bear_moving_ && !bear_path_.empty() ? bear_path_.front() : bear_at_;
    std::vector<UiNode *> route = map_route(from, b);
    if (bear_moving_ && !bear_path_.empty()) route.insert(route.begin(), bear_path_.front());
    bear_path_ = route;
    play("CardFlip");
    auto it = map_girl_.find(b);
    if (it != map_girl_.end()) {
        girl_ = it->second;
        fill_girl();
    }
}

// Opens the map: the bear stands at the girl played last (or at Start).
void OriginalMenu::enter_map(bool jump) {
    if (!map_) return;
    UiNode *at = nullptr;
    // first visit without a stage played: the bear starts at "Start"
    bool known = bear_at_ != nullptr || (prog_.last_stage && *prog_.last_stage >= 0);
    if (!bear_at_ && prog_.last_stage)
        for (size_t i = 0; i < girls_.size(); i++)
            if (girls_[i].stage == *prog_.last_stage) girl_ = static_cast<int>(i);
    for (auto &kv : map_girl_)
        if (kv.second == girl_ && known && map_valid(kv.first)) at = kv.first;
    int w = at && worlds_[1].node && at->parent == worlds_[1].node ? 1 : 0;
    show_world(w);
    if (!at) at = worlds_[w].start;
    if (!at) return;
    if (map_sel_) ui_.select(map_sel_, false);
    map_sel_ = at;
    ui_.select(at, true);
    bear_at_ = at;
    bear_path_.clear();
    bear_moving_ = false;
    float x, y;
    map_point(at, x, y);
    bear_->px = x;
    bear_->py = y;
    if (jump) map_scroll_ = -5.44f * bear_->px / 1100.0f;  // else it scrolls there
    place_map();
}

void OriginalMenu::update_map(float dt, int dx, int dy, bool ok, bool back, bool toggle) {
    // the bear drives from button to button
    if (!bear_path_.empty()) {
        float tx, ty;
        map_point(bear_path_.front(), tx, ty);
        float ddx = tx - bear_->px, ddy = ty - bear_->py, d = std::sqrt(ddx * ddx + ddy * ddy);
        float stepd = BEAR_SPEED * dt;
        if (bear_move_ && std::fabs(ddx) > 1) bear_move_->kx = std::fabs(bear_move_->base_kx) * (ddx < 0 ? -1 : 1);
        if (d <= stepd) {
            bear_->px = tx;
            bear_->py = ty;
            bear_at_ = bear_path_.front();
            bear_path_.erase(bear_path_.begin());
        } else {
            bear_->px += ddx / d * stepd;
            bear_->py += ddy / d * stepd;
        }
    }
    bear_moving_ = !bear_path_.empty();
    if (bear_move_) {
        bear_move_->alpha = bear_moving_ ? 1.0f : 0.0f;
        bear_move_->off_y = bear_moving_ && std::fmod(time_, 0.333f) < 0.167f ? 0.03f : 0.0f;
    }
    if (bear_stop_) bear_stop_->alpha = bear_moving_ ? 0.0f : 1.0f;
    bool at_girl = !bear_moving_ && bear_at_ == map_sel_ && map_girl_.count(map_sel_);
    if (bear_go_) bear_go_->on = at_girl;
    // the map follows the bear once it stands (Map_MapMovement)
    if (!bear_moving_) {
        float target = -5.44f * bear_->px / 1100.0f, d = target - map_scroll_, st = 8 * dt;
        map_scroll_ = std::fabs(d) <= st ? target : map_scroll_ + (d > 0 ? st : -st);
    }
    place_map();
    for (auto &kv : map_girl_) {
        bool locked = !unlocked(kv.second);
        if (UiNode *lk = kv.first->child("GirlMap_Locked")) {
            lk->alpha = locked ? 1.0f : 0.0f;
            if (UiNode *t = lk->child("GirlMap_TxtQntStarsToUnlock"))
                t->set_text(std::to_string(girls_[kv.second].stars_needed));
            if (UiNode *it = lk->child("GirlMap_ItemNeeded_BG")) it->on = false;
        }
    }

    if (back) {
        play("BtnMenuBack");
        go(Main);
        return;
    }
    if (toggle && toggle_cool_ <= 0) {
        toggle_cool_ = 0.5f;
        play("MenuPressed");
        if (prog_.tinder) *prog_.tinder = 1;
        if (prog_.save) prog_.save();
        go(Phone);
        return;
    }
    if (dx || dy) {
        char c = dy < 0 ? 'u' : dy > 0 ? 'd' : dx < 0 ? 'l' : 'r';
        UiNode *cur = map_sel_;
        // locked girls are skipped like disabled buttons: follow the same direction
        for (int hop = 0; cur && hop < 4; hop++) {
            auto it = cur->nav.find(c);
            UiNode *nx = it == cur->nav.end() ? nullptr : ui_.find(it->second);
            if (!nx || !nx->on) break;
            if (map_valid(nx)) {
                map_select(nx);
                break;
            }
            cur = nx;
        }
    }
    if (ok && map_sel_ && !bear_moving_ && bear_at_ == map_sel_) {
        if (map_sel_ == worlds_[world_].next) {
            int w = 1 - world_;
            if (worlds_[w].node) {
                play("MenuPressed");
                show_world(w);
                UiNode *arrive = worlds_[w].next ? worlds_[w].next : worlds_[w].start;
                ui_.select(map_sel_, false);
                map_sel_ = bear_at_ = arrive;
                ui_.select(arrive, true);
                float x, y;
                map_point(arrive, x, y);
                bear_->px = x;
                bear_->py = y;
                map_scroll_ = -5.44f * x / 1100.0f;
            }
        } else if (map_girl_.count(map_sel_)) {
            if (unlocked(girl_)) {
                play("RandomMenuSelect" + std::to_string(1 + static_cast<int>(time_ * 1000) % 7));
                from_map_ = true;
                info_fade_ = 0.001f;
                go(Info);
            } else {
                play("BtnMenuBack");
            }
        }
    }
}

// -------------------------------------------------------------- progress

int OriginalMenu::total_stars() const {
    int t = 0;
    if (!prog_.stars) return 0;
    for (const Girl &g : girls_)
        if (g.stage >= 0 && g.stage < static_cast<int>(prog_.stars->size())) t += std::min(5, (*prog_.stars)[g.stage]);
    return t;
}

bool OriginalMenu::unlocked(int girl) const {
    if (girl < 0 || girl >= static_cast<int>(girls_.size())) return false;
    return total_stars() >= girls_[girl].stars_needed;
}

int OriginalMenu::girls_unlocked() const {
    int n = 0;
    for (size_t i = 0; i < girls_.size(); i++) n += unlocked(static_cast<int>(i)) ? 1 : 0;
    return n;
}

int OriginalMenu::next_needed() const {
    int stars = total_stars(), best = -1;
    for (const Girl &g : girls_)
        if (g.stars_needed > stars && (best < 0 || g.stars_needed < best)) best = g.stars_needed;
    return best;
}

void OriginalMenu::fill_card(const std::string &card, int girl) {
    if (girl < 0 || girl >= static_cast<int>(girls_.size())) return;
    Girl &g = girls_[girl];
    set_text(card + "/Txt_GirlName", g.card_name);
    set_sprite(card + "/Img_Girl", card_picture(g));
    if (card == CARD) {
        bool locked = !unlocked(girl);
        show(card + "/TinderLockedGirl", locked);
        set_text(card + "/TinderLockedGirl/NormalBlock/Txt_GirlsUnlocked", std::to_string(g.stars_needed));
    }
}

void OriginalMenu::fill_girl() {
    if (girls_.empty()) return;
    girl_ = (girl_ % static_cast<int>(girls_.size()) + static_cast<int>(girls_.size())) % static_cast<int>(girls_.size());
    const Girl &g = girls_[girl_];
    fill_card(CARD, girl_);
    fill_card(BEHIND, (girl_ + 1) % static_cast<int>(girls_.size()));
    // the cards one or two swipes away are loaded before they are shown
    const int count = static_cast<int>(girls_.size());
    for (int d : {1, -1, 2, -2}) assets_.request(card_picture(girls_[((girl_ + d) % count + count) % count]));
    if (UiNode *c = n(CARD)) {
        c->off_x = c->off_y = 0;
        c->extra_rot = 0;
        c->fade = 1;
    }
    int best = prog_.best && g.stage < static_cast<int>(prog_.best->size()) ? (*prog_.best)[g.stage] : 0;
    int stars = prog_.stars && g.stage < static_cast<int>(prog_.stars->size()) ? (*prog_.stars)[g.stage] : 0;
    int cloth = prog_.cloth && g.stage < static_cast<int>(prog_.cloth->size()) ? (*prog_.cloth)[g.stage] : 0;
    bool complete = cloth >= 97;  // counts as 100 %

    // progress block, on the phone and on the info page
    for (const std::string &base : {PH + "/PointsAndCloth/txt_cloth", GI + "/PointsAndCloth/txt_cloth"}) {
        if (UiNode *bar = n(base + "/BarFill_Cloth/BarFill")) bar->fill_x = complete ? 1.0f : cloth / 100.0f;
        for (const char *pct : {"/Txt_Percent", "/txt_Percent"}) {
            UiNode *t = n(base + pct, false);
            if (!t) continue;
            t->set_text(complete ? "COMPLETE" : std::to_string(cloth) + "%");
            t->tint = complete ? C_YELLOW : C_WHITE;
        }
        for (int k = 0; k < 5; k++) show(base + "/Stars/Star" + std::to_string(k) + "_Unlock", k < stars);
        show(base + "/Txt_BonusStage", g.bonus);
    }
    // world map: the phone in the hand and the bar below the map
    if (map_) {
        const std::string st = MCARD + "/GirlStatus_MainGame";
        Girl &gm = girls_[girl_];
        set_text(st + "/Txt_GirlName", upper(gm.map_name));
        if (UiNode *nm = n(st + "/Txt_GirlName", false)) {
            // Best Fit up to 80: the name is about 1.6 times as tall as age and job
            nm->text.size = 80;
        }
        if (UiNode *mask = n(MAP + "/GirlCard/LevelImg/LevelsMask", false)) {
            // The name's box reaches above the phone mask. In the original the
            // name is not cut there, it stays whole up to the white card, so the
            // mask only cuts sideways (swipes) and at the card's top edge.
            mask->h = 6.4f;
        }
        set_text(st + "/Txt_GirlBloodType", upper(gm.blood));
        show(st + "/Txt_GirlBloodType", !gm.dlc);
        show(st + "/DlcAcademy_Img", gm.dlc);
        set_text(st + "/Txt_GirlJob", gm.job);
        set_sprite(MCARD + "/Img_Girl", card_picture(gm));
        show(MCARD + "/TinderLockedGirl", !unlocked(girl_));
        set_text(MCARD + "/TinderLockedGirl/NormalBlock/Txt_GirlsUnlocked", std::to_string(gm.stars_needed));
        const std::string pc = MINFO + "/GirlInfo_PointsAndCloth";
        if (UiNode *bar = n(pc + "/BarFill_Cloth/BarFill")) bar->fill_x = complete ? 1.0f : cloth / 100.0f;
        if (UiNode *t = n(pc + "/Txt_Percent")) {
            t->set_text(complete ? "COMPLETE" : std::to_string(cloth) + "%");
            t->tint = complete ? C_YELLOW : C_WHITE;
        }
        for (int k = 0; k < 5; k++) show(pc + "/Stars/Star" + std::to_string(k) + "_Unlock", k < stars);
        show(pc + "/BG_BonusStage", gm.bonus);
        set_text(MINFO + "/GirlInfo_QntAtual/Txt_QntStarAtmNumber", std::to_string(total_stars()));
        set_text(MINFO + "/GirlInfo_GirlsUnlocked/Txt_QntGirlsUnlocked", std::to_string(girls_unlocked()));
    }

    // star counters
    const std::string ui = PH + "/Girl_UnlockInfos";
    set_text(ui + "/QntAtual/Txt_QntStarAtmNumber", std::to_string(total_stars()));
    int next = next_needed();
    show(ui + "/QntNext", next >= 0);
    if (next >= 0) set_text(ui + "/QntNext/Txt_QntToNextGirlNumber", std::to_string(next));
    set_text(ui + "/GirlsUnlocked/Txt_QntGirlsUnlocked",
             std::to_string(girls_unlocked()) + "/" + std::to_string(girls_.size()));

    // info page
    set_text(GI + "/HighScore/txt_Score", thousands(best));
    set_text(GI + "/Description/Normal/OtherLanguages/txtDescription", g.description);
    set_text(GI + "/Hashtags/txtHashtag", g.tags);
    set_text(GI + "/Name/txtNameGirl", g.name);
    set_text(GI + "/BloodType/txtBloodType", g.blood);
    show(GI + "/BloodType/DlcAcademy_Img", g.dlc);
    show(GI + "/BloodType/txtBloodType", !g.dlc);
    set_text(GI + "/Job/txtJobGirl", g.job);
    set_sprite(GI + "/Picture/imgGirl", card_picture(g));
    show(GI + "/Picture/BonusDate", g.stage == 3);
    show(GI + "/Picture/DoubleDate", g.stage == 6);
}

// Best clothes rate of the girl is 100 % (97 and more count): one-hand mode.
bool OriginalMenu::girl_complete() const {
    if (girls_.empty() || !prog_.cloth) return false;
    int st = girls_[girl_].stage;
    return st >= 0 && st < static_cast<int>(prog_.cloth->size()) && (*prog_.cloth)[st] >= 97;
}

void OriginalMenu::enter_bike() {
    go(Bike);
    shots_.clear();
    shot_cd_ = 0;
}

void OriginalMenu::update_shots(float dt) {
    float px, py, pw, ph;
    UiNode *pl = n(BS + "/Player_BikeSelect/Player/spritePlayer");
    if (!pl || !ui_.screen_rect(pl, 0, view_y_, px, py, pw, ph)) return;
    float top = py - ph * 5;  // WallDeadBulletY+
    float wx, wy, ww, wh;
    if (UiNode *wall = n(BS + "/WallDeadBulletY+", false))
        if (ui_.screen_rect(wall, 0, view_y_, wx, wy, ww, wh)) top = wy;
    float unit = ph / 1.77f;  // the ship is 1.77 units high
    float speed = unit * 18 * (bike_ == 2 ? 15.0f / 18.0f : 1.0f);
    float sx = 0, sy = 0, sw = 0, shh = 0;
    UiNode *spike = n(BS + "/EnemySpike_BikeSelect/EnemySpike/SpriteSpike", false);
    bool aim = spike && ui_.screen_rect(spike, 0, view_y_, sx, sy, sw, shh);
    for (size_t i = 0; i < shots_.size();) {
        PreviewShot &s = shots_[i];
        if (bike_ == 2 && aim && std::fabs(s.y - sy) < unit * 3) s.x += (sx > s.x ? 1 : -1) * unit * 1.8f * dt;
        s.age += dt;
        s.x += s.vx * dt;
        s.y -= (speed + s.vy) * dt;
        if (s.y < top) {
            shots_[i] = shots_.back();
            shots_.pop_back();
        } else {
            i++;
        }
    }
    shot_cd_ -= dt;
    if (shot_cd_ > 0) return;
    shot_cd_ = 0.12f;
    float y = py - unit * 0.2f;
    if (bike_ == 1) {
        // one group that grows by 7 per second around its middle
        for (int k = 0; k < bikes::kSpread; k++) {
            const bikes::SpreadBeam &b = bikes::spread(k);
            PreviewShot s{px + b.x * unit, y - b.y * unit, b.x * 7 * unit, b.wid * unit, b.len * unit};
            s.rot = -(b.rot + 90) * 3.14159f / 180;
            s.vy = b.y * 7 * unit;
            s.grow = true;
            shots_.push_back(s);
        }
    } else {
        for (int k = 0; k < 3; k++) {
            static const float kOff[3] = {0.0f, -0.31f, 0.3f};
            float w = bike_ == 0 ? (k ? 0.266f : 0.333f) : 0.45f, l = bike_ == 0 ? (k ? 0.8f : 1.0f) : (k ? 0.266f : 0.333f);
            shots_.push_back({px + kOff[k] * unit, y + (k ? 0.082f * unit : 0), 0, w * unit, l * unit});
        }
    }
}

void OriginalMenu::draw_shots() {
    const Texture *t = assets_.find_texture(bikes::get(bike_).shot);
    for (const PreviewShot &s : shots_) {
        if (t && t->w > 0 && t->h > 0) {
            // the tip of the drop points right in the texture and down in flight
            float k = s.grow ? std::min(4.0f, 1 + s.age * 7) : 1.0f;
            vita2d_draw_texture_tint_scale_rotate(t->tex, s.x, s.y, s.h * k / t->w, s.w * k / t->h, 3.14159f / 2 + s.rot,
                                                  RGBA8(255, 255, 255, 255));
        } else {
            draw::rect(s.x - s.w / 2, s.y - s.h / 2, s.w, s.h, RGBA8(180, 240, 255, 255));
        }
    }
}

// Selection look, texts and previews of the one-hand, bike and special pages.
void OriginalMenu::draw_pages() {
    auto pick = [&](const std::string &path, bool sel) {
        UiNode *b = n(path, false);
        if (!b) return;
        if (ui_.has_select_fx(b)) ui_.select(b, sel);
        else b->scale = sel ? 1.1f : 1.0f;
        b->alpha = sel ? 1.0f : 0.5f;
    };
    if (screen_ == OneHand) {
        pick(OH + "/Btn_No", onehand_choice_ == 0);
        pick(OH + "/Btn_Yes", onehand_choice_ == 1);
        if (UiNode *b = n(OH + "/Btn_No", false)) b->alpha = 1;
        if (UiNode *b = n(OH + "/Btn_Yes", false)) b->alpha = 1;
    }
    if (screen_ == Bike) {
        const bikes::Bike &bk = bikes::get(bike_);
        for (int i = 0; i < bikes::kCount; i++)
            pick(BS + "/BtnBikes/Btn_Bike" + std::to_string(i + 1), i == bike_);
        set_text(BS + "/Txt_BigTextBlock_Descript", bk.description);
        int f = static_cast<int>(time_ / 0.1f);
        set_sprite(BS + "/Player_BikeSelect/Player/spritePlayer", bk.idle[f % bk.idle.size()]);
        set_sprite(BS + "/Bike/Motorcicle/img_motorcylce", bk.menu[f % bk.menu.size()]);
        static const char *kSpike[] = {"CORN_1", "CORN_2"};
        if (UiNode *sp = n(BS + "/EnemySpike_BikeSelect/EnemySpike/SpriteSpike", false))
            if (sp->has_image) sp->sprite = kSpike[static_cast<int>(time_ / 0.05f) % 2];
    }
    if (screen_ == Special) {
        if (money_) {
            pick(SUM + "/Btn_Summer", true);
            set_sprite(SS + "/Img_SpecialExemple", "money_selected");
            set_text(SS + "/Txt_BigTextBlock_Descript", "THE BEST SUPER POWER");
        } else {
            for (int i = 0; i < bikes::kSpecials; i++) pick(NS + "/" + bikes::special(i).button, i == special_);
            set_sprite(SS + "/Img_SpecialExemple", bikes::special(special_).preview);
            set_text(SS + "/Txt_BigTextBlock_Descript", bikes::special(special_).text);
        }
    }
}

// ----------------------------------------------------------------- sound

int OriginalMenu::sound(const std::string &keyword) {
    auto it = sounds_.find(keyword);
    if (it != sounds_.end()) return it->second;
    int handle = -1;
    auto clip = data_.sound_clips.find(keyword);
    if (clip != data_.sound_clips.end() && !clip->second.empty()) {
        std::string key = safe_name(clip->second);
        std::string path = assets_.sound_path(key);
        if (!path.empty()) handle = audio::load_sound(path);
    }
    sounds_[keyword] = handle;
    return handle;
}

void OriginalMenu::play(const std::string &keyword, float volume) {
    int h = sound(keyword);
    if (h >= 0) audio::play_sound(h, volume);
}

// ----------------------------------------------------------------- input

int OriginalMenu::axis_x(const Input &in) {
    if (in.hit(SCE_CTRL_LEFT)) return -1;
    if (in.hit(SCE_CTRL_RIGHT)) return 1;
    int dir = in.lx < -0.6f ? -1 : (in.lx > 0.6f ? 1 : 0);
    int last = last_lx_ < -0.6f ? -1 : (last_lx_ > 0.6f ? 1 : 0);
    last_lx_ = in.lx;
    if (dir != 0 && (dir != last || nav_cool_ <= 0)) {
        nav_cool_ = dir != last ? 0.35f : 0.18f;
        return dir;
    }
    return 0;
}

int OriginalMenu::axis_y(const Input &in) {
    if (in.hit(SCE_CTRL_UP)) return -1;
    if (in.hit(SCE_CTRL_DOWN)) return 1;
    int dir = in.ly < -0.6f ? -1 : (in.ly > 0.6f ? 1 : 0);
    int last = last_ly_ < -0.6f ? -1 : (last_ly_ > 0.6f ? 1 : 0);
    last_ly_ = in.ly;
    if (dir != 0 && (dir != last || nav_cool_ <= 0)) {
        nav_cool_ = dir != last ? 0.35f : 0.18f;
        return dir;
    }
    return 0;
}

// ---------------------------------------------------------------- update

OriginalMenu::Action OriginalMenu::update(float dt, const Input &in) {
    time_ += dt;
    screen_time_ += dt;
    nav_cool_ -= dt;
    toggle_cool_ -= dt;
    ui_.update(root_, dt);
    if (view_t_ < 1) {
        view_t_ = std::min(1.0f, view_t_ + dt / 0.45f);
        view_y_ = view_from_ + (view_to_ - view_from_) * ease(view_t_);
    }
    if (info_fade_ > 0 && info_fade_ < 1) info_fade_ = std::min(1.0f, info_fade_ + dt / 0.5f);
    if (!root_) return in.cancel() ? Quit : None;
    int dx = axis_x(in), dy = axis_y(in);
    bool ok = in.confirm(), back = in.cancel();
    if (view_t_ < 1) return None;  // camera moving

    switch (screen_) {
        case Main:
            if (dy) {
                main_choice_ = (main_choice_ + dy + 5) % 5;
                play("MenuSelected");
            }
            if (ok) {
                play("MenuPressed");
                switch (main_choice_) {
                    case 0:
                        if (map_ && !(prog_.tinder && *prog_.tinder == 1)) {
                            enter_map(true);
                            go(Map);
                        } else {
                            go(Phone);
                        }
                        break;
                    case 1:
                        gal_page_ = 0;
                        gal_sel_ = 0;
                        if (UiNode *gg = n("Menu_Gallery/Girls_Gallery", false)) ui_.restart(gg);
                        go(GalleryGrid);
                        break;
                    case 2:
                        option_choice_ = 0;
                        go(Options);
                        break;
                    case 3: go(Credits); break;
                    case 4:
                        quit_choice_ = 0;
                        go(QuitAsk);
                        break;
                }
            }
            break;
        case QuitAsk:
            if (dx) {
                quit_choice_ ^= 1;
                play("MenuSelected");
            }
            if (back || (ok && quit_choice_ == 0)) {
                play("BtnMenuBack");
                go(Main);
            } else if (ok) {
                return Quit;
            }
            break;
        case Options:
            if (dy) {
                option_choice_ = (option_choice_ + dy + 4) % 4;
                play("MenuSelected");
            }
            if (back || (ok && option_choice_ == 3)) {
                play("BtnMenuBack");
                if (prog_.save) prog_.save();
                go(Main);
            } else if (ok) {
                play("MenuPressed");
                if (option_choice_ == 0) go(Controls);
                if (option_choice_ == 1) {
                    sound_choice_ = 0;
                    go(Sounds);
                }
                if (option_choice_ == 2) {
                    reset_choice_ = 0;
                    go(ResetAsk);
                }
            }
            break;
        case Sounds: {
            if (dy) {
                sound_choice_ ^= 1;
                play("MenuSelected");
            }
            float *v = sound_choice_ == 0 ? prog_.music_volume : prog_.sound_volume;
            if (dx && v) {
                *v = std::min(1.0f, std::max(0.0f, std::round((*v + dx * 0.1f) * 10.0f) / 10.0f));
                if (prog_.music_volume) audio::set_music_volume(*prog_.music_volume);
                if (prog_.sound_volume) audio::set_sound_volume(*prog_.sound_volume);
                play("MenuSelected");
            }
            if (back || ok) {
                play("BtnMenuBack");
                if (prog_.save) prog_.save();
                go(Options);
            }
            break;
        }
        case Controls:
        case Credits:
            if (back || ok) {
                play("BtnMenuBack");
                go(screen_ == Controls ? Options : Main);
            }
            break;
        case ResetAsk:
            if (dx) {
                reset_choice_ ^= 1;
                play("MenuSelected");
            }
            if (back || (ok && reset_choice_ == 0)) {
                play("BtnMenuBack");
                go(Options);
            } else if (ok) {
                play("OnYesClick");
                if (prog_.reset_save) prog_.reset_save();
                go(Options);
            }
            break;
        case Phone: {
            if (swipe_ != 0) {
                swipe_t_ += dt;
                float t = swipe_t_ / 0.45f;
                if (UiNode *c = n(CARD)) {
                    // the card tilts by 4 degrees, slides 1.5 units, then flies out
                    float slide = t < 0.3f ? t / 0.3f * 1.5f : 1.5f + (t - 0.3f) / 0.7f * 9.0f;
                    c->off_x = swipe_ * slide;
                    c->extra_rot = -swipe_ * (4 + std::max(0.0f, t - 0.3f) * 20);
                    c->fade = t < 0.3f ? 1.0f : std::max(0.0f, 1 - (t - 0.3f) / 0.7f);
                }
                if (t >= 1) {
                    int dir = swipe_;
                    swipe_ = 0;
                    if (dir < 0) {
                        girl_++;
                        fill_girl();
                    } else {
                        info_fade_ = 0.001f;
                        from_map_ = false;
                        go(Info);
                    }
                }
                break;
            }
            if (back) {
                play("BtnMenuBack");
                go(Main);
                break;
            }
            if (map_ && toggle_cool_ <= 0 && (in.hit(SCE_CTRL_RTRIGGER) || in.hit(SCE_CTRL_TRIANGLE))) {
                // "show world map" (R)
                toggle_cool_ = 0.5f;
                play("MenuPressed");
                if (prog_.tinder) *prog_.tinder = 0;
                if (prog_.save) prog_.save();
                enter_map(true);
                go(Map);
                break;
            }
            if (dy) {
                // quick browsing without the swipe (the original's girl bar)
                girl_ += dy;
                play("MenuSelected");
                fill_girl();
            } else if (dx < 0 || in.hit(SCE_CTRL_LTRIGGER)) {
                play("CardFlip");
                swipe_ = -1;
                swipe_t_ = 0;
            } else if (dx > 0 || ok || (!map_ && in.hit(SCE_CTRL_RTRIGGER))) {
                if (unlocked(girl_)) {
                    play("RandomMenuSelect" + std::to_string(1 + static_cast<int>(time_ * 1000) % 7));
                    swipe_ = 1;
                    swipe_t_ = 0;
                } else {
                    play("BtnMenuBack");
                    if (UiNode *c = n(CARD)) c->off_x = 0.15f;  // little shake
                }
            }
            if (UiNode *c = n(CARD))
                if (swipe_ == 0) c->off_x = std::fabs(c->off_x) < 0.01f ? 0.0f : -c->off_x * 0.7f;
            break;
        }
        case Launch: {
            launch_t_ += dt;
            static const float kWater[] = {0.333f, 0.667f, 1.317f, 1.833f, 2.167f, 2.483f};
            while (launch_sounds_ < 6 && launch_t_ >= kWater[launch_sounds_]) {
                launch_sounds_++;
                play("WaterSound", 0.7f);
            }
            if (ui_.take_event("EndTitleLoading") || launch_t_ > 4.2f || (launch_t_ > 0.5f && in.hit(SCE_CTRL_START))) {
                return Play;
            }
            break;
        }
        case GalleryGrid: {
            Action a = None;
            update_gallery(dx, dy, ok, back, in, a);
            if (a != None) return a;
            break;
        }
        case Map:
            update_map(dt, dx, dy, ok, back, in.hit(SCE_CTRL_RTRIGGER) || in.hit(SCE_CTRL_TRIANGLE));
            break;
        case Info:
            if (back || dx < 0) {
                play("BtnMenuBack");
                go(from_map_ ? Map : Phone);
            } else if (ok || dx > 0) {
                play("MenuPressed");
                money_ = !girls_.empty() && girls_[girl_].bonus;
                one_hand_ = false;
                if (girl_complete()) {
                    onehand_choice_ = 1;
                    go(OneHand);
                } else {
                    enter_bike();
                }
            }
            break;
        case OneHand:
            if (dx) {
                onehand_choice_ ^= 1;
                play("MenuSelected");
            }
            if (back) {
                play("BtnMenuBack");
                go(Info);
            } else if (ok) {
                play("MenuPressed");
                one_hand_ = onehand_choice_ == 1;
                enter_bike();
            }
            break;
        case Bike:
            update_shots(dt);
            if (dx) {
                bike_ = (bike_ + dx + bikes::kCount) % bikes::kCount;
                play("MenuSelected");
            }
            if (back) {
                play("BtnMenuBack");
                go(girl_complete() ? OneHand : Info);
            } else if (ok) {
                play("MenuPressed");
                go(Special);
            }
            break;
        case Special:
            if (!money_ && (dx || dy)) {
                // Bomb Slow IncSpeed on top, Ball and Waifu below (the buttons' neighbours)
                static const int kRight[] = {1, 2, 2, 4, 4}, kLeft[] = {0, 0, 1, 3, 3};
                static const int kDown[] = {3, 3, 4, 3, 4}, kUp[] = {0, 1, 2, 0, 2};
                int was = special_;
                if (dx > 0) special_ = kRight[special_];
                if (dx < 0) special_ = kLeft[special_];
                if (dy > 0) special_ = kDown[special_];
                if (dy < 0) special_ = kUp[special_];
                if (special_ != was) play("MenuSelected");
            }
            if (back) {
                play("BtnMenuBack");
                go(Bike);
            } else if (ok) {
                play("MenuPressed");
                go(GameMode);
            }
            break;
        case GameMode: {
            int nd = std::min(5, static_cast<int>(data_.difficulty.size()));
            if (dx && nd > 0) {
                difficulty_ = (difficulty_ + dx + nd) % nd;
                play("MenuSelected");
            }
            if (back) {
                play("BtnMenuBack");
                go(Special);
            } else if (ok) {
                play("OnYesClick");
                if (prog_.difficulty) *prog_.difficulty = difficulty_;
                if (prog_.bike) *prog_.bike = bike_;
                if (prog_.special) *prog_.special = special_;
                if (prog_.save) prog_.save();
                chosen_stage_ = girls_.empty() ? -1 : girls_[girl_].stage;
                if (prog_.last_stage) *prog_.last_stage = chosen_stage_;
                reset_launch();
                go(Launch);
                launch_t_ = 0;
                launch_sounds_ = 0;
                if (UiNode *bg = n(S + "/BG_Other")) ui_.trigger(bg, "loading");
                play("LoadingWaterJet");
            }
            break;
        }
    }
    return None;
}

// ------------------------------------------------------------------ draw

void OriginalMenu::draw() {
    if (!root_) {
        ui_.text("upheavtt", 30, 0, 230, SCREEN_W, 60, 4, C_WHITE, "menu.json has no main menu");
        return;
    }
    float pulse = 1.08f + 0.04f * std::sin(time_ * 6.28f);
    auto highlight = [&](const std::string &path, bool sel) {
        if (UiNode *b = n(path)) {
            if (ui_.has_select_fx(b)) {
                // the original's look: selection sprite and a 15 % bigger text
                ui_.select(b, sel);
                return;
            }
            b->scale = sel ? pulse : 1.0f;
            b->tint = sel ? C_WHITE : C_DIM;
        }
    };
    // moving background layers (BackgroundMovement) and the bike
    static const char *kLayers[] = {"Montains", "Clouds", "Buildings", "Coconut"};
    // BackgroundMovement: world units per second, the canvas is scaled by 1.11
    static const float kSpeed[] = {0.5f / 1.11f, 1.0f / 1.11f, 1.5f / 1.11f, 2.0f / 1.11f};
    for (int i = 0; i < 4; i++) {
        UiNode *layer = n(S + "/BG_Other/City/" + kLayers[i]);
        if (!layer || layer->children.empty()) continue;
        float w = layer->children[0].w * layer->children[0].kx;
        if (w > 0) layer->off_x = -std::fmod(time_ * kSpeed[i], w);
    }
    if (UiNode *water = n(S + "/Water")) water->off_x = -std::fmod(time_ * 10.0f / 1.11f, 16.0f);
    if (UiNode *bike = n(S + "/BG_Other/Motorcicle")) {
        // Motorbike_MainMenu_Idle: up by 0.09 in 0.05 s, down again in 0.1 s (bike scale 0.7)
        float ph = std::fmod(time_, 0.15f);
        float up = ph < 0.05f ? ph / 0.05f : 1 - (ph - 0.05f) / 0.1f;
        bike->off_y = 0.063f * up;
    }

    for (int i = 0; i < 5; i++)
        highlight(OPT + "/" + kMainButtons[i], (screen_ == Main && i == main_choice_) || (screen_ == QuitAsk && i == 4));
    if (UiNode *q = n(OPT + "/Btn_Quit")) q->scale = screen_ == QuitAsk ? 1.0f : q->scale;
    highlight(OPT + "/Btn_Quit/AreYouSure_Holder/Btn_No", quit_choice_ == 0);
    highlight(OPT + "/Btn_Quit/AreYouSure_Holder/Btn_Yes", quit_choice_ == 1);
    for (int i = 0; i < 4; i++)
        highlight(BO + "/" + kOptionButtons[i], (screen_ == Options && i == option_choice_) || (screen_ == ResetAsk && i == 2));
    if (UiNode *r = n(BO + "/Btn_ResetSave")) r->scale = screen_ == ResetAsk ? 1.0f : r->scale;
    highlight(BO + "/Btn_ResetSave/AreYouSure_Holder/Btn_No", reset_choice_ == 0);
    highlight(BO + "/Btn_ResetSave/AreYouSure_Holder/Btn_Yes", reset_choice_ == 1);

    // volume sliders: Fill grows from the left, the handle sits at the value
    const char *sliders[] = {"VolumeMusic/Slider_VolumeMusic", "VolumeEffects/Slider_VolumeEffects"};
    const float *vols[] = {prog_.music_volume, prog_.sound_volume};
    for (int i = 0; i < 2; i++) {
        float v = vols[i] ? *vols[i] : 1.0f;
        std::string base = MO + "/Sounds/" + sliders[i];
        if (UiNode *fill = n(base + "/Fill Area/Fill")) fill->fill_x = v;
        if (UiNode *area = n(base + "/Handle Slide Area"))
            if (UiNode *hd = area->child("Handle")) hd->off_x = (v - 0.5f) * area->w;
        highlight(MO + "/Sounds/" + std::string(i == 0 ? "VolumeMusic" : "VolumeEffects"), sound_choice_ == i);
    }

    if (screen_ == Phone || screen_ == Info) {
        highlight(PH + "/LevelImg/NoGroup", swipe_ < 0);
        highlight(PH + "/LevelImg/YesGroup", swipe_ > 0);
        if (UiNode *ph = n(PH)) ph->fade = 1;
        if (UiNode *gi = n(GI)) gi->fade = screen_ == Info ? ease(info_fade_) : 1;
    }
    highlight(BC + "/btnYes", screen_ == Info);
    highlight(BC + "/btnNo", false);
    if (screen_ == GameMode) {
        for (int i = 0; i < 5; i++) {
            std::string b = GM + "/Dificulty/" + kDiffButtons[i];
            highlight(b, i == difficulty_);
            if (UiNode *sel = n(b + "/Sel", false)) sel->on = i == difficulty_;  // only two buttons have one
        }
        highlight(GM + "/btnYes", true);
        highlight(GM + "/btnNo", false);
    }

    draw_pages();
    if (screen_ == GalleryGrid) draw_gallery();
    if (screen_ == Launch) {
        const bikes::Bike &bk = bikes::get(bike_);
        set_sprite(S + "/BG_Other/Motorcicle 2/img_motorcylce", bk.menu[static_cast<int>(time_ / 0.1f) % bk.menu.size()]);
    }
    // GO!: the menu camera tilts by -3.52 degrees and bobs every 0.17 s
    // (MainCam_Menu_ShakeIdleMENU2, 0.25 s blend; world 0.7 = canvas 0.63)
    float cam_x = 0, cam_y = 0;
    root_->extra_rot = 0;
    if (screen_ == Launch) {
        float blend = std::min(1.0f, launch_t_ / 0.25f);
        float ph = std::fmod(launch_t_, 1.0f / 3.0f) * 3.0f;  // 0..1 over 0.333 s
        float up = ph < 0.5f ? 1 - ph * 2 : (ph - 0.5f) * 2;  // 0.7 -> 0 -> 0.7
        cam_y = 0.63f * up * blend;
        cam_x = 0.054f * (1 - up) * blend;
        root_->extra_rot = 3.52f * blend;
    }
    ui_.draw(root_, cam_x, view_y_ + cam_y);
    if (screen_ == Launch) {
        // "Particle loading": fast light streaks flying left over the city
        for (int i = 0; i < 10; i++) {
            float sp = 900 + 90 * (i % 4);
            float x = SCREEN_W - std::fmod(launch_t_ * sp + i * 211.0f, SCREEN_W + 240.0f);
            float y = 150 + std::fmod(i * 97.0f, 300.0f);
            draw::rect(x, y, 160 + 20 * (i % 3), 2, RGBA8(255, 200, 235, 150));
        }
    }
    if (screen_ == Bike) draw_shots();

    if (screen_ == Controls) {
        // the PC key picture is replaced by the Vita buttons
        static const char *lines[] = {"LEFT STICK / D-PAD   MOVE",       "SQUARE / CROSS / R   SHOOT",
                                      "TRIANGLE / CIRCLE / L   SPECIAL", "START   PAUSE",
                                      "CROSS IN PHOTO MODE   PHOTO",     "CIRCLE   BACK"};
        for (int i = 0; i < 6; i++)
            ui_.text("upheavtt", 30, 180, 150 + i * 44, 600, 40, 4, C_WHITE, lines[i], true, RGBA8(0, 0, 0, 255));
    }
}

// ------------------------------------------------------------------ gallery
// Page 0: 7 x 2 tiles (girls 0..12), the ACADEMY tile on the 14th place.
// Page 1: 4 + 3 Academy girls (stages 13..19), the arrow back on the left.

namespace {
const std::string GAL = "Menu_Gallery/Girls_Gallery";
constexpr int kGalCols[2] = {7, 4};
constexpr int kGalTiles[2] = {13, 7};

std::string gal_tile(int page, int tile) {
    std::string base = GAL + "/Girls" + std::to_string(page) + "/Content/GirlGallery_MainGame";
    return tile == 0 ? base : base + " (" + std::to_string(tile) + ")";
}
std::string gal_switch(int page) {
    return GAL + "/Girls" + std::to_string(page) + (page == 0 ? "/Btn_GirlsAcademy/RightKey" : "/Btn_GirlsNormal/RightKey");
}
}  // namespace

int OriginalMenu::gallery_girl(int page, int tile) const {
    int stage = page == 0 ? tile : 13 + tile;
    for (size_t i = 0; i < girls_.size(); i++)
        if (girls_[i].stage == stage) return static_cast<int>(i);
    return -1;
}

void OriginalMenu::update_gallery(int dx, int dy, bool ok, bool back, const Input &in, Action &out) {
    int cols = kGalCols[gal_page_], tiles = kGalTiles[gal_page_];
    int sw = tiles;  // the page switch button
    int before = gal_sel_;
    auto to_page = [&](int page) {
        if (page == gal_page_) return;
        if (UiNode *g = n(GAL, false)) ui_.trigger(g, page == 1 ? "ToTab1" : "ToTab0");
        gal_page_ = page;
        gal_sel_ = page == 1 ? 0 : 6;
        play("MenuPressed");
    };
    if (in.hit(SCE_CTRL_RTRIGGER)) {
        to_page(1);
        return;
    }
    if (in.hit(SCE_CTRL_LTRIGGER)) {
        to_page(0);
        return;
    }
    if (gal_sel_ == sw) {
        // page 0: the ACADEMY tile sits in row 2, column 7; page 1: the arrow left of row 2
        if (gal_page_ == 0 && dx < 0) gal_sel_ = 12;
        if (gal_page_ == 0 && dy < 0) gal_sel_ = 6;
        if (gal_page_ == 1 && dx > 0) gal_sel_ = 4;
        if (gal_page_ == 1 && dy < 0) gal_sel_ = 0;
    } else {
        int r = gal_sel_ / cols, c = gal_sel_ % cols;
        if (dx) {
            c += dx;
            if (gal_page_ == 1 && c < 0) {
                gal_sel_ = sw;
            } else if (c >= 0 && c < cols) {
                int t = r * cols + c;
                gal_sel_ = t < tiles ? t : sw;
            }
        }
        if (dy && gal_sel_ != sw) {
            int t = (r + dy) * cols + c;
            if (r + dy >= 0 && r + dy < 2) gal_sel_ = t < tiles ? t : sw;
        }
    }
    if (gal_sel_ != before) play("MenuSelected");
    if (back) {
        play("BtnMenuBack");
        if (gal_page_ == 1) {
            to_page(0);
        } else {
            go(Main);
        }
        return;
    }
    if (!ok) return;
    if (gal_sel_ == sw) {
        to_page(1 - gal_page_);
        return;
    }
    int g = gallery_girl(gal_page_, gal_sel_);
    int cloth = g >= 0 && prog_.cloth && girls_[g].stage < static_cast<int>(prog_.cloth->size())
                    ? (*prog_.cloth)[girls_[g].stage]
                    : 0;
    if (g < 0 || !unlocked(g) || cloth < 97) {
        play("BtnMenuBack");  // only complete girls open
        return;
    }
    play("MenuPressed");
    chosen_stage_ = girls_[g].stage;
    from_gallery_ = true;
    out = Gallery;
}

void OriginalMenu::draw_gallery() {
    for (int page = 0; page < 2; page++) {
        for (int t = 0; t < kGalTiles[page]; t++) {
            std::string path = gal_tile(page, t);
            UiNode *tile = n(path, false);
            if (!tile) continue;
            int g = gallery_girl(page, t);
            int stage = g >= 0 ? girls_[g].stage : -1;
            int cloth = stage >= 0 && prog_.cloth && stage < static_cast<int>(prog_.cloth->size()) ? (*prog_.cloth)[stage] : 0;
            int stars = stage >= 0 && prog_.stars && stage < static_cast<int>(prog_.stars->size()) ? (*prog_.stars)[stage] : 0;
            bool complete = cloth >= 97;
            bool open = g >= 0 && unlocked(g) && complete;
            tile->has_image = true;
            tile->sprite = open && !girls_[g].avatar.empty() ? girls_[g].avatar : "LOCKED_DLC_c9d5c6";
            ui_.select(tile, page == gal_page_ && t == gal_sel_);
            if (UiNode *f = tile->find("BarFill_Cloth/Gallery_GirlBar/Gallery_GirlBarFill")) f->fill = complete ? 1.0f : cloth / 100.0f;
            if (UiNode *x = tile->find("BarFill_Cloth/Gallery_GirlBar/Gallery_GirlPercent"))
                x->set_text(complete ? "COMPLETE" : std::to_string(cloth) + "%");
            bool bonus = g >= 0 && girls_[g].bonus;
            if (UiNode *st = tile->child("StarsGallery")) {
                st->on = !bonus;
                for (int k = 0; k < 5; k++)
                    if (UiNode *u = st->child("Star" + std::to_string(k) + "_Unlock")) u->on = k < stars;
            }
        }
        if (UiNode *b = n(gal_switch(page), false)) {
            bool sel = page == gal_page_ && gal_sel_ == kGalTiles[page];
            if (ui_.has_select_fx(b)) ui_.select(b, sel);
            else b->scale = sel ? 1.15f : 1.0f;
        }
    }
}
