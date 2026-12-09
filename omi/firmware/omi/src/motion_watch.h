#ifndef OMI_MOTION_WATCH_H_
#define OMI_MOTION_WATCH_H_

#include <stdbool.h>

/* Tells the phone whether the pendant is being worn or carried, so it can
 * start recording again after a charge without a tap.
 *
 * Off by default: the accelerometer stays in power-down. The phone turns the
 * watch on by subscribing to the motion characteristic, which it only does
 * while capture is paused after charging, and it goes off again on
 * unsubscribe, disconnect and power-off. While on, the accelerometer runs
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

/** Safe from any thread, including Bluetooth callbacks. */
void motion_watch_start(void);
void motion_watch_stop(void);

/** Power-off only: the accelerometer is in power-down on return and the watch
 *  cannot start again. Not for Bluetooth callbacks; it does I2C. */
void motion_watch_shutdown(void);

bool motion_watch_is_moving(void);

#endif
