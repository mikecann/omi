#include "charge_hold_fsm.h"

static bool move_to(struct charge_hold_fsm *fsm, enum charge_hold_state next)
{
    bool changed = fsm->state != next;
    fsm->state = next;
    fsm->charging_seconds = 0;
    return changed;
}

void charge_hold_fsm_boot(struct charge_hold_fsm *fsm, bool charging)
{
    (void) move_to(fsm, charging ? CHARGE_HOLD_CHARGING : CHARGE_HOLD_OFF);
}

bool charge_hold_fsm_tick(struct charge_hold_fsm *fsm, const struct charge_hold_inputs *in)
{
    switch (fsm->state) {
    case CHARGE_HOLD_OFF:
        if (!in->charging) {
            fsm->charging_seconds = 0;
            return false;
        }
        if (++fsm->charging_seconds < CHARGE_HOLD_START_SECONDS) {
            return false;
        }
        return move_to(fsm, CHARGE_HOLD_CHARGING);
    case CHARGE_HOLD_CHARGING:
        return in->charging ? false : move_to(fsm, CHARGE_HOLD_WAITING);
    case CHARGE_HOLD_WAITING:
        if (in->charging) {
            return move_to(fsm, CHARGE_HOLD_CHARGING); /* a top-up: still on the dock */
        }
        /* A broken motion sensor records on the dock rather than lose a day. */
        return (in->moving || !in->motion_working) ? move_to(fsm, CHARGE_HOLD_OFF) : false;
    case CHARGE_HOLD_OVERRIDDEN:
        if (!in->charging) {
            return move_to(fsm, CHARGE_HOLD_OFF);
        }
        /* Snoozed or turned off since: "record on this charge" is withdrawn. */
        return in->muted ? move_to(fsm, CHARGE_HOLD_CHARGING) : false;
    }
    return move_to(fsm, CHARGE_HOLD_OFF);
}

bool charge_hold_fsm_release(struct charge_hold_fsm *fsm, bool charging)
{
    bool was_holding = charge_hold_state_is_holding(fsm->state);
    (void) move_to(fsm, charging ? CHARGE_HOLD_OVERRIDDEN : CHARGE_HOLD_OFF);
    return was_holding;
}

bool charge_hold_state_is_holding(enum charge_hold_state state)
{
    return state == CHARGE_HOLD_CHARGING || state == CHARGE_HOLD_WAITING;
}
