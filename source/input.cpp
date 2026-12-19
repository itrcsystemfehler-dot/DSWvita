#include "input.hpp"

#include <cmath>

#include <psp2/apputil.h>
#include <psp2/system_param.h>
#include <psp2/touch.h>

static float stick_axis(unsigned char raw) {
    float v = (static_cast<int>(raw) - 128) / 127.0f;
    if (std::fabs(v) < 0.18f) return 0.0f;
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    return v;
}

void Input::init() {
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);

    SceAppUtilInitParam init = {};
    SceAppUtilBootParam boot = {};
    sceAppUtilInit(&init, &boot);
    int button = SCE_SYSTEM_PARAM_ENTER_BUTTON_CROSS;
    sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_ENTER_BUTTON, &button);
    swap_confirm_ = (button == SCE_SYSTEM_PARAM_ENTER_BUTTON_CIRCLE);
}

void Input::update() {
    SceCtrlData pad = {};
    sceCtrlPeekBufferPositive(0, &pad, 1);
    pressed = pad.buttons & ~held;
    held = pad.buttons;
    lx = stick_axis(pad.lx);
    ly = stick_axis(pad.ly);
    rx = stick_axis(pad.rx);
    ry = stick_axis(pad.ry);

    SceTouchData touch = {};
    sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1);
    touching = touch.reportNum > 0;
    if (touching) {
        // Front panel reports 1920x1088 for the 960x544 screen.
        touch_x = touch.report[0].x / 2.0f;
        touch_y = touch.report[0].y / 2.0f;
    }
    touch_started = touching && !was_touching_;
    was_touching_ = touching;
}

bool Input::confirm() const {
    return hit(swap_confirm_ ? SCE_CTRL_CIRCLE : SCE_CTRL_CROSS);
}

bool Input::cancel() const {
    return hit(swap_confirm_ ? SCE_CTRL_CROSS : SCE_CTRL_CIRCLE);
}
