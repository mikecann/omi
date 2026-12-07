#ifndef OMI_LINK_TX_FSM_H
#define OMI_LINK_TX_FSM_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Explicit state machine for the BLE link lifecycle and its shared bulk-TX
 * permit gate (live audio pusher + offline storage sync).
 *
 * Replaces loose flags (current_connection, is_connected, advertising_started)
 * and the unsafe runtime k_sem_init(&audio_tx_sem) reset on disconnect:
 *  - Every connect/disconnect/stop bumps `generation`.
 *  - Bulk TX permits are bounded by MIN(tx_max, acl_tx_count) - reserved so
 *    bulk sync + live audio can never exhaust the controller ACL TX pool.
 *  - Late bt_gatt_notify_cb completions from a prior connection carry an old
 *    generation and are ignored rather than corrupting the next connection.
 *  - Failed connect callbacks (bt_err != 0) are rejected before taking a
 *    connection reference.
 */

enum omi_link_state {
    OMI_LINK_IDLE = 0,
    OMI_LINK_ADVERTISING = 1,
    OMI_LINK_CONNECTING = 2,
    OMI_LINK_CONNECTED = 3,
    OMI_LINK_STOPPED = 4,
};

enum omi_link_tx_class {
    OMI_LINK_TX_LIVE = 0,
    OMI_LINK_TX_SYNC = 1,
};

struct omi_link_tx_fsm {
    enum omi_link_state state;
    uint32_t generation;
    uint8_t tx_capacity;
    uint8_t tx_in_flight;
    uint8_t sync_in_flight;     /* subset of tx_in_flight owned by OMI_LINK_TX_SYNC */
    uint8_t live_reserved;      /* permits reserved for live when mic is quiet */
    uint8_t sync_active_max;    /* max concurrent sync-owned permits while live audio is flowing */
    bool tx_open;
};

/*
 * Explicit hysteresis state machine for spilling live audio to offline NAND
 * storage whenever BLE live TX stalls. Prevents single-frame interleaving
 * between BLE and SD: once a stall triggers spillover, contiguous frames go to
 * SD for at least `hold_ms` and until BLE TX has drained. Also tracks a
 * post-spill / post-congestion holdoff window so offline sync doesn't
 * immediately flood a recovering slow link and knock live back into spill.
 */
enum omi_live_spill_state {
    OMI_LIVE_SPILL_STREAMING = 0,
    OMI_LIVE_SPILL_ACTIVE = 1,
};

struct omi_live_spill_fsm {
    enum omi_live_spill_state state;
    uint32_t hold_ms;
    uint32_t sync_holdoff_ms;
    int64_t spill_until_ms;
    int64_t sync_holdoff_until_ms;
};

/* Compute safe bulk TX permit count strictly below the ACL TX buffer pool. */
uint8_t omi_link_tx_compute_capacity(uint16_t conn_tx_max, uint16_t acl_tx_count, uint16_t reserved_slots);

void omi_link_tx_fsm_init(struct omi_link_tx_fsm *fsm, uint8_t tx_capacity);

/*
 * Reserve `live_reserved` permits exclusively for OMI_LINK_TX_LIVE (when mic is
 * quiet) and cap sync to `sync_active_max` in-flight packets while live audio
 * is actively streaming. Clamped so sync always retains >= 1 permit when
 * tx_capacity >= 2.
 */
void omi_link_tx_set_live_reserved(struct omi_link_tx_fsm *fsm, uint8_t live_reserved);
void omi_link_tx_set_sync_active_max(struct omi_link_tx_fsm *fsm, uint8_t sync_active_max);

/* Effective sync permit ceiling (accounts for whether live audio is actively flowing). */
uint8_t omi_link_tx_sync_limit(const struct omi_link_tx_fsm *fsm);
uint8_t omi_link_tx_sync_limit_for(const struct omi_link_tx_fsm *fsm, bool live_active);

/* True when the link is open and OMI_LINK_TX_SYNC can currently acquire a permit. */
bool omi_link_tx_can_acquire_sync(const struct omi_link_tx_fsm *fsm);
bool omi_link_tx_can_acquire_sync_for(const struct omi_link_tx_fsm *fsm, bool live_active);

/* Returns true if the transition was accepted. */
bool omi_link_tx_fsm_on_adv_started(struct omi_link_tx_fsm *fsm);

/*
 * Handle BLE connected callback. Rejects bt_err != 0 and any state other than
 * ADVERTISING/IDLE. On success, enters CONNECTING, increments generation
 * (never 0), opens the TX gate with tx_in_flight = 0, and outputs out_gen.
 */
bool omi_link_tx_fsm_on_connected(struct omi_link_tx_fsm *fsm, uint8_t bt_err, uint32_t *out_gen);

/*
 * Promote CONNECTING -> CONNECTED only if generation still matches (guards
 * against a disconnect racing with async connection setup).
 */
bool omi_link_tx_fsm_on_ready(struct omi_link_tx_fsm *fsm, uint32_t generation);

/*
 * Handle BLE disconnected callback. Closes the TX gate, bumps generation,
 * zeroes tx_in_flight, and returns to ADVERTISING (unless already STOPPED).
 * Returns true if any waiters should be woken immediately.
 */
bool omi_link_tx_fsm_on_disconnected(struct omi_link_tx_fsm *fsm);

/*
 * Enter terminal STOPPED state (transport_off). Closes the TX gate, bumps
 * generation, and wakes all waiters.
 */
void omi_link_tx_fsm_on_stop(struct omi_link_tx_fsm *fsm);

/*
 * Try to acquire a bulk TX permit for a given traffic class.
 * OMI_LINK_TX_LIVE may use up to tx_capacity permits; OMI_LINK_TX_SYNC is
 * capped at (tx_capacity - live_reserved) so live audio always has headroom.
 * Returns:
 *   0           if a permit was acquired (out_gen receives its generation tag),
 *   -EAGAIN     if the gate is open but full for this class (caller should wait),
 *   -ECONNRESET if the gate is closed (disconnected or stopped).
 */
int omi_link_tx_try_acquire_for(struct omi_link_tx_fsm *fsm, enum omi_link_tx_class tx_class, uint32_t *out_gen);

/* Convenience wrapper for OMI_LINK_TX_SYNC when live audio may be actively streaming. */
int omi_link_tx_try_acquire_sync(struct omi_link_tx_fsm *fsm, bool live_active, uint32_t *out_gen);

/* Convenience wrapper for OMI_LINK_TX_LIVE. */
int omi_link_tx_try_acquire(struct omi_link_tx_fsm *fsm, uint32_t *out_gen);

/*
 * Release a previously acquired bulk TX permit for the given traffic class.
 * Stale releases from an earlier generation are safely ignored. Returns true
 * if an active permit was freed.
 */
bool omi_link_tx_release_for(struct omi_link_tx_fsm *fsm, enum omi_link_tx_class tx_class, uint32_t token_gen);

/* Convenience wrapper for OMI_LINK_TX_LIVE. */
bool omi_link_tx_release(struct omi_link_tx_fsm *fsm, uint32_t token_gen);

bool omi_link_tx_is_open(const struct omi_link_tx_fsm *fsm);

/* Live-audio spillover FSM */
void omi_live_spill_init(struct omi_live_spill_fsm *fsm, uint32_t hold_ms, uint32_t sync_holdoff_ms);
void omi_live_spill_reset(struct omi_live_spill_fsm *fsm);
bool omi_live_spill_is_active(const struct omi_live_spill_fsm *fsm);
bool omi_live_spill_sync_held_off(const struct omi_live_spill_fsm *fsm, int64_t now_ms);
void omi_live_spill_note_live_wait(struct omi_live_spill_fsm *fsm, int64_t now_ms);

/*
 * Decide whether the next frame should be sent over BLE live GATT.
 * Also safe to poll periodically when no frames are arriving (mic AAD sleep or
 * mute) so ACTIVE always exits on time once hold_ms elapses and BLE drains.
 * Sets *exited_spill = true on ACTIVE -> STREAMING so the caller can flush any
 * partial SD record cleanly.
 */
bool omi_live_spill_should_send_live(struct omi_live_spill_fsm *fsm,
                                     int64_t now_ms,
                                     uint8_t tx_in_flight,
                                     uint32_t queued_frames,
                                     bool sd_available,
                                     bool *exited_spill);

/*
 * Notify the spillover FSM that a live BLE send failed (or queue hit high water)
 * while still connected. Enters ACTIVE for at least hold_ms when SD storage is
 * available, and extends sync_holdoff_until_ms.
 */
bool omi_live_spill_on_tx_failed(struct omi_live_spill_fsm *fsm, int64_t now_ms, bool sd_available);

#ifdef __cplusplus
}
#endif

#endif /* OMI_LINK_TX_FSM_H */
