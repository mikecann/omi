#ifndef CHARGE_HOLD_H
#define CHARGE_HOLD_H

#include <stdbool.h>
#include <stdint.h>

/* The pendant's own pause on the charger (earshot-cv1, 3.0.30-earshot). It sits beside the
 * app's persisted mute and never changes it: capture needs both to allow it. States and
 * why: charge_hold_fsm.h. RAM only, so a reboot on a full dock records until the phone or
 * the next top-up pauses it. */

/** Once at boot, after the charger pin is known and before anything records. */
void charge_hold_boot(void);

/** Once a second, from the main loop only. */
void charge_hold_tick(void);

/** Record now: a tap, or the app writing 0 to the charge hold. True when this ended a hold.
 *  Safe from any thread, not from interrupts. */
bool charge_hold_release(void);

/** Safe from any context. */
bool charge_hold_is_active(void);

/** enum charge_hold_state, for the app. */
uint8_t charge_hold_get_state(void);

#endif
