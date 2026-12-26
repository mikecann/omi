#ifndef OMI_MOTION_WATCH_H_
#define OMI_MOTION_WATCH_H_

#include <stdbool.h>

/* Says whether the pendant is being worn or carried, so capture can start again
 * after a charge without a tap.
 *
 * Off by default: the accelerometer stays in power-down. It runs while either user
 * wants it: the phone, by subscribing to the motion characteristic (until it
 * unsubscribes or disconnects), and the pendant's own charge hold (charge_hold.h).
 * Power-off ends both. While on, the accelerometer runs
 * alone at 12.5 Hz in low-power mode and is read once a second over I2C (the
 * INT1 line has never been exercised on sealed units, so nothing depends on it).
 *
 * Every I2C transfer happens on the system workqueue, never in a Bluetooth
 * callback, except the last power-down in motion_watch_shutdown().
 */

/** Called on the system workqueue with the state to tell the phone. Returns
 *  false if it could not be sent; it is offered again a second later. */
typedef bool (*motion_watch_listener_t)(bool moving);

void motion_watch_set_listener(motion_watch_listener_t listener);

enum motion_watch_user {
    MOTION_WATCH_PHONE = 1 << 0,
    MOTION_WATCH_CHARGE_HOLD = 1 << 1,
};

/** Safe from any thread, including Bluetooth callbacks. The accelerometer stops when
 *  the last user does. The first user starts a clean window; a second one shares it. */
void motion_watch_start(enum motion_watch_user user);
void motion_watch_stop(enum motion_watch_user user);

/** Forget the movement seen so far. Does nothing unless the watch is on. */
void motion_watch_restart_window(void);

/** False while the accelerometer can't be read. */
bool motion_watch_is_working(void);

/** Power-off only: the accelerometer is in power-down on return and the watch
 *  cannot start again. Not for Bluetooth callbacks; it does I2C. */
void motion_watch_shutdown(void);

bool motion_watch_is_moving(void);

#endif
