#include "motion_watch.h"

#include <errno.h>
#include <stdlib.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "lib/core/motion_window.h"

LOG_MODULE_REGISTER(motion_watch, CONFIG_LOG_DEFAULT_LEVEL);

/* LSM6DS3TR-C registers. imu.c owns CTRL10_C.TIMER_EN and WAKE_UP_DUR.TIMER_HR
 * for the timestamp counter, so WAKE_UP_DUR is only ever updated, never written
 * whole. The Zephyr driver sets CTRL6_C.XL_HM_MODE (low-power) at boot and the
 * power-off timestamp code relies on it, so it is set here and never cleared. */
#define REG_CTRL1_XL 0x10
#define REG_CTRL6_C 0x15
#define REG_WAKE_UP_SRC 0x1B
#define REG_OUTX_L_XL 0x28
#define REG_TAP_CFG 0x58
#define REG_WAKE_UP_THS 0x5B
#define REG_WAKE_UP_DUR 0x5C
#define REG_MD1_CFG 0x5E

#define CTRL1_XL_POWER_DOWN 0x00
#define CTRL1_XL_12HZ5_2G 0x10
/* Without this the accelerometer runs in high-performance mode: about 15x the current. */
#define CTRL6_C_XL_HM_MODE BIT(4)
#define WAKE_UP_SRC_WU_IA BIT(3)
/* Latched, or the wake-up flag clears after one sample (80 ms) and a
 * once-a-second read misses nearly all of them. */
#define TAP_CFG_INTERRUPTS_ENABLE BIT(7)
#define TAP_CFG_LIR BIT(0)
/* ST only latches events that are routed to a pin. P1.13 is left an unconfigured
 * input on the nRF side (the driver runs with no trigger), so INT1 drives nothing. */
#define MD1_CFG_INT1_WU BIT(5)
#define WAKE_UP_THS_MASK 0x3F
/* The slope filter halves the sample-to-sample change, so 2 x 31.25 mg at
 * +/-2 g is about 125 mg between samples. Walking clears it; a dock on a
 * table with a speaker playing does not. */
#define WAKE_UP_THS_COUNTS 2
#define WAKE_UP_DUR_WAKE_MASK 0x60
/* Second opinion that needs none of the above: the reading moved this much on
 * any axis since a second ago. 0.061 mg per count at +/-2 g: about 125 mg. */
#define SAMPLE_DELTA_COUNTS 2048

#define POLL_INTERVAL K_SECONDS(1)
/* Powering up reads as a jump from 0 to 1 g. */
#define SETTLE_POLLS 2
#define MAX_I2C_ERRORS 5
/* After that many errors in a row the bus is left alone for a minute at a time. A
 * power-down that keeps failing is retried at that pace for as long as it takes: a
 * running accelerometer is the one way this feature can cost battery. */
#define SICK_BUS_INTERVAL K_SECONDS(60)

static const struct i2c_dt_spec imu = I2C_DT_SPEC_GET(DT_ALIAS(lsm6dsl));

static void poll_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(poll_work, poll_work_handler);

static atomic_t wanted; /* bits of enum motion_watch_user */
static atomic_t broken; /* the last tries to read the chip all failed */
static atomic_t shut_down;
static atomic_t moving;
/* The watch starts from a clean window, even if the last stop never ran. */
static atomic_t fresh_start;
static atomic_t phone_is_new; /* just subscribed: tell it whatever the last one was told */
static motion_watch_listener_t listener;

/* Only touched on the system workqueue (and in shutdown, once the work is cancelled). */
static bool running;    /* the chip may be drawing current: stop must power it down */
static bool configured; /* every setup write landed */
static struct motion_window window;
static uint8_t settle_left;
static uint8_t i2c_errors;
static bool have_sample;
static int16_t last_sample[3];
static bool told_phone;
static bool told_moving;

static int chip_start(void)
{
    int err = i2c_reg_update_byte_dt(&imu, REG_CTRL6_C, CTRL6_C_XL_HM_MODE, CTRL6_C_XL_HM_MODE);
    if (!err) {
        err = i2c_reg_update_byte_dt(&imu, REG_WAKE_UP_DUR, WAKE_UP_DUR_WAKE_MASK, 0);
    }
    if (!err) {
        err = i2c_reg_update_byte_dt(&imu, REG_WAKE_UP_THS, WAKE_UP_THS_MASK, WAKE_UP_THS_COUNTS);
    }
    if (!err) {
        err = i2c_reg_write_byte_dt(&imu, REG_TAP_CFG, TAP_CFG_INTERRUPTS_ENABLE | TAP_CFG_LIR);
    }
    if (!err) {
        err = i2c_reg_update_byte_dt(&imu, REG_MD1_CFG, MD1_CFG_INT1_WU, MD1_CFG_INT1_WU);
    }
    if (!err) {
        err = i2c_reg_write_byte_dt(&imu, REG_CTRL1_XL, CTRL1_XL_12HZ5_2G);
    }
    return err;
}

/* Power-down is what saves the battery, so it goes first and decides the result. */
static int chip_stop(void)
{
    int err = i2c_reg_write_byte_dt(&imu, REG_CTRL1_XL, CTRL1_XL_POWER_DOWN);
    (void) i2c_reg_update_byte_dt(&imu, REG_MD1_CFG, MD1_CFG_INT1_WU, 0);
    (void) i2c_reg_write_byte_dt(&imu, REG_TAP_CFG, 0);
    return err;
}

static int chip_moved(bool *moved)
{
    uint8_t src = 0;
    uint8_t raw[6];
    /* Reading clears the latched flag. */
    int err = i2c_reg_read_byte_dt(&imu, REG_WAKE_UP_SRC, &src);
    if (!err) {
        err = i2c_burst_read_dt(&imu, REG_OUTX_L_XL, raw, sizeof(raw));
    }
    if (err) {
        return err;
    }

    bool shifted = false;
    for (int axis = 0; axis < 3; axis++) {
        int16_t value = (int16_t) sys_get_le16(&raw[axis * 2]);
        if (have_sample && abs((int) value - (int) last_sample[axis]) > SAMPLE_DELTA_COUNTS) {
            shifted = true;
        }
        last_sample[axis] = value;
    }
    have_sample = true;
    *moved = shifted || (src & WAKE_UP_SRC_WU_IA) != 0;
    return 0;
}

/* The chip needs a moment after power-up, but not when it was already running. */
static void begin_window(bool powered_up)
{
    motion_window_reset(&window);
    if (powered_up) {
        settle_left = SETTLE_POLLS;
        have_sample = false;
    }
    told_phone = false;
    atomic_set(&moving, 0);
}

static void tell_phone(void)
{
    bool now_moving = atomic_get(&moving) != 0;
    if (atomic_cas(&phone_is_new, 1, 0)) {
        told_phone = false;
    }
    if (!(atomic_get(&wanted) & MOTION_WATCH_PHONE) || listener == NULL || (told_phone && told_moving == now_moving)) {
        return;
    }
    /* A notification that found no buffer is offered again on the next poll. */
    if (listener(now_moving)) {
        told_phone = true;
        told_moving = now_moving;
    }
}

static void poll_work_handler(struct k_work *work)
{
    ARG_UNUSED(work);

    if (!atomic_get(&wanted) || atomic_get(&shut_down)) {
        atomic_set(&moving, 0);
        /* A new subscriber sets the chip up again, even if this stop only half lands. */
        configured = false;
        if (running && !atomic_get(&shut_down)) {
            int err = chip_stop();
            if (err) {
                /* Still drawing current: keep trying rather than leave it running. */
                if (i2c_errors < MAX_I2C_ERRORS) {
                    i2c_errors++;
                }
                k_work_schedule(&poll_work, i2c_errors < MAX_I2C_ERRORS ? POLL_INTERVAL : SICK_BUS_INTERVAL);
                return;
            }
            running = false;
            i2c_errors = 0;
            LOG_INF("Motion watch off");
        }
        return;
    }

    if (!device_is_ready(imu.bus)) {
        LOG_WRN("Motion watch off: I2C bus not ready");
        atomic_set(&broken, 1);
        atomic_set(&wanted, 0);
        return;
    }

    int err;
    bool fresh = atomic_cas(&fresh_start, 1, 0);
    if (!configured) {
        /* Running even if this fails: some writes may have landed, so stop must undo them. */
        running = true;
        err = chip_start();
        begin_window(true);
        if (!err) {
            configured = true;
            LOG_INF("Motion watch on");
        }
    } else {
        if (fresh) {
            begin_window(false);
        }
        bool moved = false;
        err = chip_moved(&moved);
        if (!err) {
            if (fresh) {
                /* This read covers the second before the clean window began. */
            } else if (settle_left > 0) {
                settle_left--;
            } else if (motion_window_feed(&window, moved)) {
                atomic_set(&moving, window.moving ? 1 : 0);
                LOG_INF("Pendant %s", window.moving ? "moving" : "still");
            }
        }
    }

    if (err) {
        /* A sick bus must not keep the system workqueue busy every second: back off, and
         * set the chip up from scratch when it answers again. The phone is still subscribed,
         * so the watch must come back by itself. */
        if (i2c_errors < MAX_I2C_ERRORS) {
            i2c_errors++;
        }
        if (i2c_errors >= MAX_I2C_ERRORS) {
            if (configured) {
                LOG_WRN("Motion watch: I2C errors (last %d); retrying every minute", err);
            }
            configured = false;
            atomic_set(&moving, 0);
            atomic_set(&broken, 1);
            k_work_schedule(&poll_work, SICK_BUS_INTERVAL);
            return;
        }
    } else {
        i2c_errors = 0;
        atomic_set(&broken, 0);
        tell_phone();
    }
    k_work_schedule(&poll_work, POLL_INTERVAL);
}

void motion_watch_set_listener(motion_watch_listener_t new_listener)
{
    listener = new_listener;
}

void motion_watch_start(enum motion_watch_user user)
{
    if (atomic_get(&shut_down)) {
        return;
    }
    if (user == MOTION_WATCH_PHONE) {
        atomic_set(&phone_is_new, 1);
    }
    /* A phone connecting while the pendant is being picked up must not wipe that movement. */
    const atomic_val_t others = ~(atomic_val_t) user;
    if (!(atomic_get(&wanted) & others)) {
        atomic_set(&fresh_start, 1);
    }
    if (!(atomic_or(&wanted, user) & others)) {
        atomic_set(&fresh_start, 1); /* the other user stopped just now */
    }
    k_work_reschedule(&poll_work, K_NO_WAIT);
}

void motion_watch_restart_window(void)
{
    if (atomic_get(&shut_down) || !atomic_get(&wanted)) {
        return;
    }
    atomic_set(&fresh_start, 1);
    atomic_set(&moving, 0);
    k_work_reschedule(&poll_work, K_NO_WAIT);
}

void motion_watch_stop(enum motion_watch_user user)
{
    atomic_val_t before = atomic_and(&wanted, ~(atomic_val_t) user);
    if ((before & ~(atomic_val_t) user) != 0) {
        return; /* the other user still needs it */
    }
    atomic_set(&moving, 0);
    /* The handler powers the accelerometer down; reschedule so it runs now. */
    k_work_reschedule(&poll_work, K_NO_WAIT);
}

void motion_watch_shutdown(void)
{
    struct k_work_sync sync;

    atomic_set(&shut_down, 1);
    atomic_set(&wanted, 0);
    atomic_set(&moving, 0);
    (void) k_work_cancel_delayable_sync(&poll_work, &sync);
    /* Unconditional, and a few tries: nothing runs after this to try again, and an
     * accelerometer left on would drain the battery through System OFF. */
    if (device_is_ready(imu.bus)) {
        int err = -EIO;
        for (int attempt = 0; attempt < 3 && err; attempt++) {
            if (attempt > 0) {
                k_msleep(50);
            }
            err = chip_stop();
        }
        if (err) {
            LOG_WRN("Motion watch: power-down at shutdown failed (%d)", err);
        }
    }
    running = false;
    configured = false;
}

bool motion_watch_is_working(void)
{
    return atomic_get(&broken) == 0;
}

bool motion_watch_is_moving(void)
{
    return atomic_get(&moving) != 0;
}
