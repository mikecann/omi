#include "charge_hold.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include "capture_mute.h"
#include "charge_hold_fsm.h"
#include "motion_watch.h"
#ifdef CONFIG_OMI_ENABLE_HAPTIC
#include "haptic.h"
#endif

LOG_MODULE_REGISTER(charge_hold, CONFIG_LOG_DEFAULT_LEVEL);

extern bool is_charging;
extern bool is_connected;
extern bool is_off;

static struct k_spinlock fsm_lock;
static struct charge_hold_fsm fsm;
/* A copy of fsm.state for readers that must not take the lock. */
static atomic_t state = ATOMIC_INIT(CHARGE_HOLD_OFF);
static bool watching; /* main loop only */

/* The accelerometer runs for the whole hold. On the charger that costs the battery
 * nothing, and it is already warm when the pendant is picked up. */
static void sync_motion_watch(void)
{
    bool holding = charge_hold_is_active();
    if (holding == watching) {
        return;
    }
    watching = holding;
    if (holding) {
        motion_watch_start(MOTION_WATCH_CHARGE_HOLD);
    } else {
        motion_watch_stop(MOTION_WATCH_CHARGE_HOLD);
    }
}

void charge_hold_boot(void)
{
    k_spinlock_key_t key = k_spin_lock(&fsm_lock);
    charge_hold_fsm_boot(&fsm, is_charging);
    atomic_set(&state, fsm.state);
    k_spin_unlock(&fsm_lock, key);
    sync_motion_watch();
}

void charge_hold_tick(void)
{
    if (is_off) {
        return;
    }
    const struct charge_hold_inputs in = {
        .charging = is_charging,
        .moving = motion_watch_is_moving(),
        .motion_working = motion_watch_is_working(),
        .muted = capture_mute_is_set(),
    };

    k_spinlock_key_t key = k_spin_lock(&fsm_lock);
    enum charge_hold_state before = fsm.state;
    bool changed = charge_hold_fsm_tick(&fsm, &in);
    enum charge_hold_state after = fsm.state;
    atomic_set(&state, after);
    k_spin_unlock(&fsm_lock, key);

    if (changed) {
        LOG_INF("Charge hold %d -> %d", before, after);
        if (after == CHARGE_HOLD_WAITING) {
            /* Movement from before the charge ended (putting it on the dock) doesn't count. */
            motion_watch_restart_window();
        }
        capture_mute_apply_runtime();
#ifdef CONFIG_OMI_ENABLE_HAPTIC
        /* The same short buzz the app gives when it resumes. With the app there, it does it. */
        if (before == CHARGE_HOLD_WAITING && after == CHARGE_HOLD_OFF && !is_connected && !capture_mute_is_set()) {
            play_haptic_milli(100);
        }
#endif
    }
    sync_motion_watch(); /* every tick: a release from another thread is picked up here */
}

bool charge_hold_release(void)
{
    k_spinlock_key_t key = k_spin_lock(&fsm_lock);
    bool ended = charge_hold_fsm_release(&fsm, is_charging);
    atomic_set(&state, fsm.state);
    k_spin_unlock(&fsm_lock, key);
    if (ended) {
        LOG_INF("Charge hold released");
        capture_mute_apply_runtime();
    }
    return ended;
}

bool charge_hold_is_active(void)
{
    return charge_hold_state_is_holding((enum charge_hold_state) atomic_get(&state));
}

uint8_t charge_hold_get_state(void)
{
    return (uint8_t) atomic_get(&state);
}
