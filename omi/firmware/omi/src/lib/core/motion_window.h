#ifndef MOTION_WINDOW_H
#define MOTION_WINDOW_H

#include <stdbool.h>
#include <stdint.h>

/* Worn-or-carried detection from one "did it move this second" sample a second.
 *
 * Moving needs movement in MOTION_WINDOW_MOVING_MIN of the last
 * MOTION_WINDOW_SECONDS seconds, so one knock on the bedside table is not
 * enough. Still needs a whole window with no movement, so a pause in a walk
 * does not flap the state.
 */
#define MOTION_WINDOW_SECONDS 8
#define MOTION_WINDOW_MOVING_MIN 3

struct motion_window {
    uint8_t samples; /* newest sample in bit 0 */
    bool moving;
};

void motion_window_reset(struct motion_window *window);

/** Feed one second's sample; true when the moving/still state changed. */
bool motion_window_feed(struct motion_window *window, bool moved);

#endif
