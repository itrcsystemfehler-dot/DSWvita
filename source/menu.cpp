#include "menu.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "audio.hpp"
#include "common.hpp"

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
        x.card_name = card_name(g["achievKey"].str(), g["girlName"].str());
        x.logo = g["logo"].str();
        x.job = upper(g["job_en"].str());
        x.blood = g["bloodType_en"].str();
        x.tags = g["tag_en"].str();
        x.description = g["description_en"].str();
        x.stars_needed = g["unlockByStars"].integer(1) ? g["qntStarsToUnlock"].integer(0) : 0;
        x.bonus = g["isBonusStage"].integer(0) != 0;
        x.dlc = g["dlcType"].integer(0) != 0;
        girls_.push_back(x);
    }
    if (prog_.difficulty) difficulty_ = *prog_.difficulty;
    setup_nodes();
    for (const char *k : {"MenuSelected", "MenuPressed", "BtnMenuBack", "CardFlip", "OnYesClick"}) sound(k);
    log_printf("original menu: %u girls", static_cast<unsigned>(girls_.size()));
}

UiNode *OriginalMenu::n(const std::string &path) {
    UiNode *x = root_ ? root_->find(path) : nullptr;
    if (!x && !missing_[path]) {
        missing_[path] = true;
        log_printf("menu.json: %s missing", path.c_str());
    }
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
    for (const char *p : {"Social", "Select_Options/TextStart", "Select_Options/Select_Option/BtnDummy_StartTinder",
                          "Select_Options/Select_Option/BtnDummy_StartMap"})
        show(S + "/" + p, false);
    show(BO + "/Btn_OpenSSFolder", false);
    show(BO + "/Btn_Graphics", false);
    show(MO + "/Controls/Btn_InputChanger", false);
    show(MO + "/Controls/Img_Controls", false);
    for (const char *p : {"Btn_Facebook", "Btn_Youtube", "Btn_Twitter", "Btn_Discord", "Txt_VisitUs", "Btn_Feedback"})
        show(CR + "/Social/" + p, false);
    show(PH + "/Btn_BackToMapSelector", false);
    for (const char *p : {"OneHandModeScreen", "BikeSelect", "SpecialSelect", "Gameplay", "BlockBtn_Back",
                          "Description/ElizaBeth", "Description/Normal/TextMeshPro Text"})
        show(GI + "/" + p, false);
    for (const char *p : {"Select_Speed", "Select_Deadzone", "Img_BreakLine", "Popup_Mouse", "Popup_Gentle"})
        show(GM + "/" + p, false);
    show(BC + "/Btn_OneHandMode", false);
    show(CARD + "/TinderLockedGirl/DlcAcademy", false);
    show(CARD + "/UnlockGirl_Animation", false);
    // Lives per difficulty, as OnStartDificultyHPText writes them.
    for (int i = 0; i < 5 && i < static_cast<int>(data_.difficulty.size()); i++)
        set_text(GM + "/Dificulty/" + kDiffButtons[i] + "/" + kDiffHp[i], "x" + std::to_string(data_.difficulty[i].lives));
    go(Main);
}

// ----------------------------------------------------------------- state

void OriginalMenu::enter_main() { go(Main); }

void OriginalMenu::enter_girls(int stage_index) {
    for (size_t i = 0; i < girls_.size(); i++)
        if (girls_[i].stage == stage_index) girl_ = static_cast<int>(i);
    go(Phone);
    view_y_ = view_to_;
    view_t_ = 1;
}

void OriginalMenu::pan_to(float y) {
    view_from_ = view_y_;
    view_to_ = y;
    view_t_ = 0;
}

void OriginalMenu::go(Screen s) {
    screen_ = s;
    screen_time_ = 0;
    bool start = s == Main || s == QuitAsk || s == Options || s == Sounds || s == Controls || s == ResetAsk ||
                 s == Credits;
    if (start) {
        bool opts = s == Options || s == Sounds || s == Controls || s == ResetAsk;
        show(OPT, s == Main || s == QuitAsk);
        show(OPT + "/Btn_Quit/AreYouSure_Holder", s == QuitAsk);
        show(MO, opts);
        show(BO, s == Options || s == ResetAsk);
        show(BO + "/Btn_ResetSave/AreYouSure_Holder", s == ResetAsk);
        show(MO + "/Sounds", s == Sounds);
        show(MO + "/Controls", s == Controls);
        show(CR, s == Credits);
        show(SO + "/WaifuScreen", s == Main || s == QuitAsk);
        show(SO + "/Title_Letters", s != Credits);
        show(SO + "/ShadowTitle_Letters", s != Credits);
        if (view_to_ != 0) pan_to(0);
        return;
    }
    // girl selection
    if (UiNode *l = n(L)) {
        // the camera looks a bit above the panel's origin (phone and texts)
        float y = l->py + 2.0f;
        if (std::fabs(view_to_ - y) > 0.01f) pan_to(y);
    }
    show(PH, s == Phone);
    show(GI, s == Info || s == GameMode);
    show(BC, s == Info);
    show(GM, s == GameMode);
    for (const char *p : {"HighScore", "Description", "Hashtags"}) show(GI + "/" + p, s == Info);
    swipe_ = 0;
    swipe_t_ = 0;
    if (s == Info && info_fade_ <= 0) info_fade_ = 0.001f;
    if (s == Phone) info_fade_ = 0;
    fill_girl();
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
    if (g.logo.empty() && prog_.stage_preview) g.logo = prog_.stage_preview(g.stage);
    set_text(card + "/Txt_GirlName", g.card_name);
    set_sprite(card + "/Img_Girl", g.logo);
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
            UiNode *t = root_ ? root_->find(base + pct) : nullptr;
            if (!t) continue;
            t->set_text(complete ? "COMPLETE" : std::to_string(cloth) + "%");
            t->tint = complete ? C_YELLOW : C_WHITE;
        }
        for (int k = 0; k < 5; k++) show(base + "/Stars/Star" + std::to_string(k) + "_Unlock", k < stars);
        show(base + "/Txt_BonusStage", g.bonus);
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
    set_sprite(GI + "/Picture/imgGirl", g.logo);
    show(GI + "/Picture/BonusDate", g.stage == 3);
    show(GI + "/Picture/DoubleDate", g.stage == 6);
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
                    case 0: go(Phone); break;
                    case 1: return Gallery;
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
            if (dy) {
                // quick browsing without the swipe (the original's girl bar)
                girl_ += dy;
                play("MenuSelected");
                fill_girl();
            } else if (dx < 0 || in.hit(SCE_CTRL_LTRIGGER)) {
                play("CardFlip");
                swipe_ = -1;
                swipe_t_ = 0;
            } else if (dx > 0 || ok || in.hit(SCE_CTRL_RTRIGGER)) {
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
        case Info:
            if (back || dx < 0) {
                play("BtnMenuBack");
                go(Phone);
            } else if (ok || dx > 0) {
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
                go(Info);
            } else if (ok) {
                play("OnYesClick");
                if (prog_.difficulty) *prog_.difficulty = difficulty_;
                if (prog_.save) prog_.save();
                chosen_stage_ = girls_.empty() ? -1 : girls_[girl_].stage;
                return Play;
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
            b->scale = sel ? pulse : 1.0f;
            b->tint = sel ? C_WHITE : C_DIM;
        }
    };
    // moving background layers (BackgroundMovement) and the bike
    static const char *kLayers[] = {"Montains", "Clouds", "Buildings", "Coconut"};
    static const float kSpeed[] = {0.25f, 0.12f, 0.45f, 0.8f};
    for (int i = 0; i < 4; i++) {
        UiNode *layer = n(S + "/BG_Other/City/" + kLayers[i]);
        if (!layer || layer->children.empty()) continue;
        float w = layer->children[0].w * layer->children[0].kx;
        if (w > 0) layer->off_x = -std::fmod(time_ * kSpeed[i], w);
    }
    if (UiNode *water = n(S + "/Water")) water->off_x = -std::fmod(time_ * 1.6f, 16.0f);
    if (UiNode *bike = n(S + "/BG_Other/Motorcicle")) bike->off_y = 0.06f * std::sin(time_ * 3.1f);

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
            if (UiNode *sel = root_->find(b + "/Sel")) sel->on = i == difficulty_;  // only two buttons have one
        }
        highlight(GM + "/btnYes", true);
        highlight(GM + "/btnNo", false);
    }

    ui_.draw(root_, 0, view_y_);

    if (screen_ == Controls) {
        // the PC key picture is replaced by the Vita buttons
        static const char *lines[] = {"LEFT STICK / D-PAD   MOVE",       "SQUARE / CROSS / R   SHOOT",
                                      "TRIANGLE / CIRCLE / L   SPECIAL", "START   PAUSE",
                                      "CROSS IN PHOTO MODE   PHOTO",     "CIRCLE   BACK"};
        for (int i = 0; i < 6; i++)
            ui_.text("upheavtt", 30, 180, 150 + i * 44, 600, 40, 4, C_WHITE, lines[i], true, RGBA8(0, 0, 0, 255));
    }
}
