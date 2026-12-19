#pragma once

#include <psp2/ctrl.h>

struct Input {
    unsigned held = 0;
    unsigned pressed = 0;  // went down this frame
    float lx = 0.0f, ly = 0.0f;  // left stick, -1..1 with dead zone
    float rx = 0.0f, ry = 0.0f;  // right stick
    bool touching = false;
    bool touch_started = false;
    float touch_x = 0.0f, touch_y = 0.0f;  // screen pixels

    void init();
    void update();

    bool down(unsigned button) const { return (held & button) != 0; }
    bool hit(unsigned button) const { return (pressed & button) != 0; }
    bool confirm() const;  // Cross (or Circle when the system swaps them)
    bool cancel() const;

private:
    bool swap_confirm_ = false;
    bool was_touching_ = false;
};
