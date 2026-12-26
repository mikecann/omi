#include <assert.h>
#include <stdio.h>

#include "charge_hold_fsm.h"

static struct charge_hold_fsm f;

static bool tick(bool charging, bool moving, bool working)
{
    const struct charge_hold_inputs in = {.charging = charging, .moving = moving, .motion_working = working};
    return charge_hold_fsm_tick(&f, &in);
}

static void seconds(int n, bool charging, bool moving)
{
    for (int i = 0; i < n; i++) {
        (void) tick(charging, moving, true);
    }
}

static bool holding(void)
{
    return charge_hold_state_is_holding(f.state);
}

static void dock_until_full(void)
{
    charge_hold_fsm_boot(&f, false);
    seconds(CHARGE_HOLD_START_SECONDS + 60, true, false);
    seconds(1, false, false);
    assert(f.state == CHARGE_HOLD_WAITING);
}

int main(void)
{
    /* Worn all day, moving or sitting still: never holds. */
    charge_hold_fsm_boot(&f, false);
    seconds(3600, false, true);
    seconds(3600, false, false);
    assert(!holding());

    /* A flicker of the charger pin while worn doesn't silence it, however often. */
    for (int i = 0; i < 100; i++) {
        seconds(CHARGE_HOLD_START_SECONDS - 1, true, false);
        seconds(1, false, false);
        assert(!holding());
    }

    /* Docked with the phone's Bluetooth off, full in an hour, there till morning. */
    charge_hold_fsm_boot(&f, false);
    seconds(CHARGE_HOLD_START_SECONDS - 1, true, true);
    assert(!holding());
    assert(tick(true, true, true));
    assert(f.state == CHARGE_HOLD_CHARGING);
    seconds(3600, true, false);
    seconds(10 * 3600, false, false);
    assert(f.state == CHARGE_HOLD_WAITING && holding());
    /* Picked up. */
    assert(tick(false, true, true));
    assert(f.state == CHARGE_HOLD_OFF);
    seconds(3600, false, false);
    assert(!holding());

    /* A knock while the battery fills changes nothing. */
    charge_hold_fsm_boot(&f, true);
    seconds(100, true, true);
    assert(f.state == CHARGE_HOLD_CHARGING);

    /* Flat, then put on the dock: it boots there, held before anything records. */
    charge_hold_fsm_boot(&f, true);
    assert(holding());

    /* Top-ups through the night stay held. */
    dock_until_full();
    for (int i = 0; i < 20; i++) {
        seconds(30, true, false);
        assert(holding());
        seconds(1800, false, false);
        assert(f.state == CHARGE_HOLD_WAITING);
    }

    /* A motion sensor that can't be read records on the dock rather than lose a day. */
    dock_until_full();
    assert(tick(false, false, false));
    assert(f.state == CHARGE_HOLD_OFF);
    /* While it is still charging there is nothing to lose by waiting. */
    charge_hold_fsm_boot(&f, true);
    assert(!tick(true, false, false) && holding());

    /* A tap or the app on the charger means record anyway, until that charge ends... */
    charge_hold_fsm_boot(&f, true);
    assert(charge_hold_fsm_release(&f, true));
    assert(f.state == CHARGE_HOLD_OVERRIDDEN && !holding());
    seconds(3600, true, false);
    assert(!holding());
    seconds(1, false, false);
    assert(f.state == CHARGE_HOLD_OFF);
    /* ... and the next charge holds again. */
    seconds(CHARGE_HOLD_START_SECONDS, true, false);
    assert(holding());

    /* On, then Snooze on the same charge: held again, so it isn't recording on the dock when the
     * snooze runs out after the battery has filled. */
    charge_hold_fsm_boot(&f, true);
    assert(charge_hold_fsm_release(&f, true));
    const struct charge_hold_inputs snoozed = {.charging = true, .motion_working = true, .muted = true};
    assert(charge_hold_fsm_tick(&f, &snoozed));
    assert(f.state == CHARGE_HOLD_CHARGING);
    seconds(1, false, false);
    assert(f.state == CHARGE_HOLD_WAITING);

    /* Released while full: records, and only a new charge holds. */
    dock_until_full();
    assert(charge_hold_fsm_release(&f, false));
    assert(f.state == CHARGE_HOLD_OFF);
    seconds(3600, false, false);
    assert(!holding());

    /* With nothing held, a release has nothing to end, and one that lands in the seconds
     * before a hold starts still wins. */
    charge_hold_fsm_boot(&f, false);
    assert(!charge_hold_fsm_release(&f, false));
    seconds(1, true, false);
    assert(!charge_hold_fsm_release(&f, true));
    seconds(3600, true, false);
    assert(!holding());

    printf("charge_hold: ok\n");
    return 0;
}
