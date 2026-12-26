#ifndef CHARGE_HOLD_FSM_H
#define CHARGE_HOLD_FSM_H

#include <stdbool.h>
#include <stdint.h>

/* Pauses capture on the charger without the phone's help.
 *
 * The charger pin says "charging" only while the battery fills. Once full it reads the
 * same on the dock as when worn, so the end of a charge never resumes capture by
 * itself: movement does, or a tap, or the app asking for it.
 */
enum charge_hold_state {
    /** Not holding: the app's mute alone decides. */
    CHARGE_HOLD_OFF = 0,
    /** Holding while the battery fills. */
    CHARGE_HOLD_CHARGING = 1,
    /** Holding after the charge ended: full on the dock, or just lifted off it. */
    CHARGE_HOLD_WAITING = 2,
    /** Told to record on the charger (a tap or the app). Not holding until the next charge,
     *  or until the app mutes it. */
    CHARGE_HOLD_OVERRIDDEN = 3,
};

/** Seconds of steady charging before a hold, so a flicker of the pin can't silence it. */
#define CHARGE_HOLD_START_SECONDS 3

struct charge_hold_fsm {
    enum charge_hold_state state;
    uint8_t charging_seconds; /* only counted in OFF */
};

/** What the pendant knows this second. */
struct charge_hold_inputs {
    bool charging;
    bool moving;         /* worn or carried, from movement since the charge ended */
    bool motion_working; /* false: movement can't be seen, so waiting for it could last forever */
    bool muted;          /* by the app */
};

/** At boot, before anything records. A flat pendant put on its dock starts here. */
void charge_hold_fsm_boot(struct charge_hold_fsm *fsm, bool charging);

/** Once a second. True when the state changed. */
bool charge_hold_fsm_tick(struct charge_hold_fsm *fsm, const struct charge_hold_inputs *in);

/** Record now: a tap, or the app asking for it. True when this ended a hold. */
bool charge_hold_fsm_release(struct charge_hold_fsm *fsm, bool charging);

bool charge_hold_state_is_holding(enum charge_hold_state state);

#endif
