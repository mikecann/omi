#include "motion_window.h"

void motion_window_reset(struct motion_window *window)
{
    window->samples = 0;
    window->moving = false;
}

bool motion_window_feed(struct motion_window *window, bool moved)
{
    window->samples = (uint8_t) ((window->samples << 1) | (moved ? 1U : 0U));

    uint8_t count = 0;
    for (uint8_t bits = window->samples; bits != 0; bits >>= 1) {
        count += bits & 1U;
    }

    bool moving = window->moving;
    if (count >= MOTION_WINDOW_MOVING_MIN) {
        moving = true;
    } else if (count == 0) {
        moving = false;
    }

    bool changed = moving != window->moving;
    window->moving = moving;
    return changed;
}
