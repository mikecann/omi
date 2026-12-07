#include "link_tx_fsm.h"

#include <errno.h>
#include <stddef.h>

static uint32_t next_nonzero_gen(uint32_t gen)
{
    gen++;
    if (gen == 0U) {
        gen = 1U;
    }
    return gen;
}

uint8_t omi_link_tx_compute_capacity(uint16_t conn_tx_max, uint16_t acl_tx_count, uint16_t reserved_slots)
{
    uint16_t pool = (conn_tx_max < acl_tx_count) ? conn_tx_max : acl_tx_count;
    if (pool <= reserved_slots) {
        return 1U;
    }
    uint16_t cap = (uint16_t) (pool - reserved_slots);
    return (cap > UINT8_MAX) ? UINT8_MAX : (uint8_t) cap;
}

void omi_link_tx_fsm_init(struct omi_link_tx_fsm *fsm, uint8_t tx_capacity)
{
    if (!fsm) {
        return;
    }
    fsm->state = OMI_LINK_IDLE;
    fsm->generation = 1U;
    fsm->tx_capacity = (tx_capacity > 0U) ? tx_capacity : 1U;
    fsm->tx_in_flight = 0U;
    fsm->sync_in_flight = 0U;
    fsm->live_reserved = 0U;
    fsm->sync_active_max = 0U;
    fsm->tx_open = false;
}

void omi_link_tx_set_live_reserved(struct omi_link_tx_fsm *fsm, uint8_t live_reserved)
{
    if (!fsm) {
        return;
    }
    if (fsm->tx_capacity <= 1U) {
        fsm->live_reserved = 0U;
        return;
    }
    uint8_t max_res = (uint8_t) (fsm->tx_capacity - 1U);
    fsm->live_reserved = (live_reserved > max_res) ? max_res : live_reserved;
}

void omi_link_tx_set_sync_active_max(struct omi_link_tx_fsm *fsm, uint8_t sync_active_max)
{
    if (!fsm) {
        return;
    }
    fsm->sync_active_max = sync_active_max;
}

uint8_t omi_link_tx_sync_limit(const struct omi_link_tx_fsm *fsm)
{
    if (!fsm || fsm->tx_capacity == 0U) {
        return 0U;
    }
    if (fsm->live_reserved >= fsm->tx_capacity) {
        return 1U;
    }
    return (uint8_t) (fsm->tx_capacity - fsm->live_reserved);
}

uint8_t omi_link_tx_sync_limit_for(const struct omi_link_tx_fsm *fsm, bool live_active)
{
    uint8_t base = omi_link_tx_sync_limit(fsm);
    if (!live_active || !fsm || fsm->sync_active_max == 0U) {
        return base;
    }
    return (fsm->sync_active_max < base) ? fsm->sync_active_max : base;
}

bool omi_link_tx_can_acquire_sync_for(const struct omi_link_tx_fsm *fsm, bool live_active)
{
    if (!fsm || !fsm->tx_open) {
        return false;
    }
    if (fsm->tx_in_flight >= omi_link_tx_sync_limit(fsm)) {
        return false;
    }
    if (live_active && fsm->sync_active_max > 0U && fsm->sync_in_flight >= fsm->sync_active_max) {
        return false;
    }
    return true;
}

bool omi_link_tx_can_acquire_sync(const struct omi_link_tx_fsm *fsm)
{
    return omi_link_tx_can_acquire_sync_for(fsm, false);
}

bool omi_link_tx_fsm_on_adv_started(struct omi_link_tx_fsm *fsm)
{
    if (!fsm) {
        return false;
    }
    if (fsm->state == OMI_LINK_IDLE || fsm->state == OMI_LINK_STOPPED) {
        fsm->state = OMI_LINK_ADVERTISING;
        fsm->tx_open = false;
        fsm->tx_in_flight = 0U;
        fsm->sync_in_flight = 0U;
        return true;
    }
    return false;
}

bool omi_link_tx_fsm_on_connected(struct omi_link_tx_fsm *fsm, uint8_t bt_err, uint32_t *out_gen)
{
    if (!fsm || bt_err != 0U) {
        return false;
    }
    if (fsm->state != OMI_LINK_ADVERTISING && fsm->state != OMI_LINK_IDLE) {
        return false;
    }
    fsm->generation = next_nonzero_gen(fsm->generation);
    fsm->state = OMI_LINK_CONNECTING;
    fsm->tx_in_flight = 0U;
    fsm->sync_in_flight = 0U;
    fsm->tx_open = true;
    if (out_gen) {
        *out_gen = fsm->generation;
    }
    return true;
}

bool omi_link_tx_fsm_on_ready(struct omi_link_tx_fsm *fsm, uint32_t generation)
{
    if (!fsm) {
        return false;
    }
    if (fsm->state != OMI_LINK_CONNECTING || fsm->generation != generation) {
        return false;
    }
    fsm->state = OMI_LINK_CONNECTED;
    return true;
}

bool omi_link_tx_fsm_on_disconnected(struct omi_link_tx_fsm *fsm)
{
    if (!fsm) {
        return false;
    }
    bool was_open = fsm->tx_open;
    fsm->generation = next_nonzero_gen(fsm->generation);
    fsm->tx_in_flight = 0U;
    fsm->sync_in_flight = 0U;
    fsm->tx_open = false;
    if (fsm->state == OMI_LINK_CONNECTING || fsm->state == OMI_LINK_CONNECTED) {
        fsm->state = OMI_LINK_ADVERTISING;
    }
    return was_open;
}

void omi_link_tx_fsm_on_stop(struct omi_link_tx_fsm *fsm)
{
    if (!fsm) {
        return;
    }
    fsm->generation = next_nonzero_gen(fsm->generation);
    fsm->tx_in_flight = 0U;
    fsm->sync_in_flight = 0U;
    fsm->tx_open = false;
    fsm->state = OMI_LINK_STOPPED;
}

int omi_link_tx_try_acquire_for(struct omi_link_tx_fsm *fsm, enum omi_link_tx_class tx_class, uint32_t *out_gen)
{
    if (!fsm || !fsm->tx_open) {
        return -ECONNRESET;
    }
    uint8_t limit = (tx_class == OMI_LINK_TX_SYNC) ? omi_link_tx_sync_limit(fsm) : fsm->tx_capacity;
    if (fsm->tx_in_flight >= limit) {
        return -EAGAIN;
    }
    fsm->tx_in_flight++;
    if (tx_class == OMI_LINK_TX_SYNC) {
        fsm->sync_in_flight++;
    }
    if (out_gen) {
        *out_gen = fsm->generation;
    }
    return 0;
}

int omi_link_tx_try_acquire_sync(struct omi_link_tx_fsm *fsm, bool live_active, uint32_t *out_gen)
{
    if (!fsm || !fsm->tx_open) {
        return -ECONNRESET;
    }
    if (!omi_link_tx_can_acquire_sync_for(fsm, live_active)) {
        return -EAGAIN;
    }
    fsm->tx_in_flight++;
    fsm->sync_in_flight++;
    if (out_gen) {
        *out_gen = fsm->generation;
    }
    return 0;
}

int omi_link_tx_try_acquire(struct omi_link_tx_fsm *fsm, uint32_t *out_gen)
{
    return omi_link_tx_try_acquire_for(fsm, OMI_LINK_TX_LIVE, out_gen);
}

bool omi_link_tx_release_for(struct omi_link_tx_fsm *fsm, enum omi_link_tx_class tx_class, uint32_t token_gen)
{
    if (!fsm || !fsm->tx_open || token_gen != fsm->generation) {
        return false;
    }
    if (fsm->tx_in_flight == 0U) {
        return false;
    }
    if (tx_class == OMI_LINK_TX_SYNC) {
        if (fsm->sync_in_flight == 0U) {
            return false;
        }
        fsm->sync_in_flight--;
    }
    fsm->tx_in_flight--;
    return true;
}

bool omi_link_tx_release(struct omi_link_tx_fsm *fsm, uint32_t token_gen)
{
    return omi_link_tx_release_for(fsm, OMI_LINK_TX_LIVE, token_gen);
}

bool omi_link_tx_is_open(const struct omi_link_tx_fsm *fsm)
{
    return fsm && fsm->tx_open;
}

#define OMI_LIVE_SPILL_RESUME_QUEUE_MAX 4U

void omi_live_spill_init(struct omi_live_spill_fsm *fsm, uint32_t hold_ms, uint32_t sync_holdoff_ms)
{
    if (!fsm) {
        return;
    }
    fsm->state = OMI_LIVE_SPILL_STREAMING;
    fsm->hold_ms = (hold_ms > 0U) ? hold_ms : 2000U;
    fsm->sync_holdoff_ms = sync_holdoff_ms;
    fsm->spill_until_ms = 0;
    fsm->sync_holdoff_until_ms = 0;
}

void omi_live_spill_reset(struct omi_live_spill_fsm *fsm)
{
    if (!fsm) {
        return;
    }
    fsm->state = OMI_LIVE_SPILL_STREAMING;
    fsm->spill_until_ms = 0;
    fsm->sync_holdoff_until_ms = 0;
}

bool omi_live_spill_is_active(const struct omi_live_spill_fsm *fsm)
{
    return fsm && fsm->state == OMI_LIVE_SPILL_ACTIVE;
}

bool omi_live_spill_sync_held_off(const struct omi_live_spill_fsm *fsm, int64_t now_ms)
{
    if (!fsm) {
        return false;
    }
    if (fsm->state == OMI_LIVE_SPILL_ACTIVE) {
        return true;
    }
    return fsm->sync_holdoff_until_ms > 0 && now_ms < fsm->sync_holdoff_until_ms;
}

void omi_live_spill_note_live_wait(struct omi_live_spill_fsm *fsm, int64_t now_ms)
{
    if (!fsm || fsm->sync_holdoff_ms == 0U) {
        return;
    }
    int64_t until = now_ms + (int64_t) fsm->sync_holdoff_ms;
    if (until > fsm->sync_holdoff_until_ms) {
        fsm->sync_holdoff_until_ms = until;
    }
}

bool omi_live_spill_should_send_live(struct omi_live_spill_fsm *fsm,
                                     int64_t now_ms,
                                     uint8_t tx_in_flight,
                                     uint32_t queued_frames,
                                     bool sd_available,
                                     bool *exited_spill)
{
    if (exited_spill) {
        *exited_spill = false;
    }
    if (!fsm || fsm->state == OMI_LIVE_SPILL_STREAMING) {
        return true;
    }
    if (!sd_available || (now_ms >= fsm->spill_until_ms && tx_in_flight == 0U &&
                          queued_frames < OMI_LIVE_SPILL_RESUME_QUEUE_MAX)) {
        fsm->state = OMI_LIVE_SPILL_STREAMING;
        fsm->spill_until_ms = 0;
        if (fsm->sync_holdoff_ms > 0U) {
            int64_t until = now_ms + (int64_t) fsm->sync_holdoff_ms;
            if (until > fsm->sync_holdoff_until_ms) {
                fsm->sync_holdoff_until_ms = until;
            }
        }
        if (exited_spill) {
            *exited_spill = true;
        }
        return true;
    }
    return false;
}

bool omi_live_spill_on_tx_failed(struct omi_live_spill_fsm *fsm, int64_t now_ms, bool sd_available)
{
    if (!fsm) {
        return false;
    }
    omi_live_spill_note_live_wait(fsm, now_ms);
    if (!sd_available) {
        return false;
    }
    fsm->state = OMI_LIVE_SPILL_ACTIVE;
    fsm->spill_until_ms = now_ms + (int64_t) fsm->hold_ms;
    return true;
}
