// The three bikes (ScriptablePlayerBike) and the specials of the original,
// shared by the menu pages (bike / special select) and the stage.
#pragma once

#include <vector>

namespace bikes {

constexpr int kCount = 3;

struct Bike {
    const char *description;  // BikeSelect text
    std::vector<const char *> idle, down, left, right;
    std::vector<const char *> menu;                    // big bike on the select page (MOTOCA)
    std::vector<const char *> map_moving, map_stopped;  // bear on the world map
    const char *shot;                                   // shot texture
};

inline const Bike &get(int i) {
    static const Bike kBikes[kCount] = {
        {"focus shot",
         {"PLAYER_IDLE_1_6f58d6", "PLAYER_IDLE_2_a9f607"},
         {"PLAYER_DOWN_1_fda0d0", "PLAYER_DOWN_2_ca6d8b"},
         {"PLAYER_MOVE_LEFT_1", "PLAYER_MOVE_LEFT_2"},
         {"PLAYER_MOVE_RIGHT_1", "PLAYER_MOVE_RIGHT_2"},
         {"MOTOCA_1_a92bc5", "MOTOCA_2_abfbdc", "MOTOCA_3_6e80a2"},
         {"MotoMap_Blue1", "MotoMap_Blue2_a63477"},
         {"MotoMap_Blue1_40e7d8", "MotoMap_Blue2"},
         "SHOOT_PERSEGUIDOR_PLAYER"},
        {"spread shot",
         {"PLAYER_IDLE_1_9b8fd0", "PLAYER_IDLE_2"},
         {"PLAYER_DOWN_1_39f147", "PLAYER_DOWN_2_a4783e"},
         {"PLAYER_MOVE_LEFT_b53505", "PLAYER_MOVE_2_LEFT_1ae61b"},
         {"PLAYER_MOVE_RIGHT_f42d70", "PLAYER_MOVE_2_RIGHT_86547c"},
         {"MOTOCA_1", "MOTOCA_2", "MOTOCA_3_767339"},
         {"MotoMap_Gray1", "MotoMap_Gray2"},
         {"MotoMap_Cinza1", "MotoMap_Cinza2"},
         "SHOOT_PERSEGUIDOR_PLAYER"},
        {"magnetic shot",
         {"PLAYER_IDLE_1", "PLAYER_IDLE_2_67f750"},
         {"PLAYER_DOWN_1_8d13b0", "PLAYER_DOWN_2_cf9a5c"},
         {"PLAYER_MOVE_LEFT_f3cc85", "PLAYER_MOVE_2_LEFT"},
         {"PLAYER_MOVE_RIGHT_46dc3a", "PLAYER_MOVE_2_RIGHT_5929fc"},
         {"MOTOCA_1_802638", "MOTOCA_2_953709", "MOTOCA_3_cd4855"},
         {"MotoMap_Red1", "MotoMap_Red2_2dfa1d"},
         {"MotoMap_Red1_6320e8", "MotoMap_Red2"},
         "SHOOT_111"},
    };
    return kBikes[i < 0 || i >= kCount ? 0 : i];
}

// BulletPlayer_FJ_Cone: the five beams of the spread shot around the middle
// of the group (canvas units; rot as in Unity, counter-clockwise).
constexpr int kSpread = 5;
struct SpreadBeam {
    float x, y, len, wid, rot;
};
inline const SpreadBeam &spread(int i) {
    static const SpreadBeam kBeams[kSpread] = {{-0.4f, 0.3f, 0.213f, 0.133f, -80},
                                               {-0.2f, 0.4f, 0.266f, 0.167f, -85},
                                               {-0.017f, 0.5f, 0.319f, 0.2f, -90},
                                               {0.2f, 0.4f, 0.266f, 0.167f, -95},
                                               {0.4f, 0.3f, 0.213f, 0.133f, -100}};
    return kBeams[i < 0 || i >= kSpread ? 0 : i];
}

// Specials, in the order of the SpecialSelect buttons.
enum Special { Bomb = 0, Slow, IncSpeed, Ball, Waifu, kSpecials };

struct SpecialInfo {
    const char *button;   // below SpecialSelect/NormalSpecials/GirlSpecialCheck
    const char *sprite;   // HUD and button picture
    const char *preview;  // Img_SpecialExemple
    const char *text;     // Txt_BigTextBlock_Descript
};

inline const SpecialInfo &special(int i) {
    static const SpecialInfo kInfo[kSpecials] = {
        {"Btn_Bomb", "BOMB", "bomb_selected", "THE CLASSIC POWER\nBULLET CLEANER"},
        {"Btn_Slow", "SLOW", "slow_motion_selected", "HALF SPEED\nCLOTHES WORST ENEMY"},
        {"Btn_IncSpeed", "GLITCH", "glitch_selected", "SPEEDRUN DEVIL\nDOUBLE SPEED AND DAMAGE"},
        {"Btn_Ball", "ENERGY_BALL", "ball_selected", "THE BOUNCING NIGHTMARE\nMULTIPLE BOUNCES"},
        {"Btn_Waifu", "WAIFU_BOMB", "waifu_selected", "WAIFU\nTHE ULTIMATE WORD OF POWER"},
    };
    return kInfo[i < 0 || i >= kSpecials ? 0 : i];
}

}  // namespace bikes
