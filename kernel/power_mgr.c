/**
 * @file power_mgr.c
 * @brief Implementação verificada do Gerenciador Determinístico de Baixo Consumo (M4).
 * @req HLR-PWR-001, HLR-PWR-002, HLR-PWR-003, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-PWR-001, LLR-PWR-002, LLR-PWR-003
 * SPDX-License-Identifier: Apache-2.0
 */
#include "jana/power_mgr.h"

/*@
  requires \valid_read(d);
  assigns \nothing;
  ensures (\result == \true) <==> jana_pwr_valid_desc(d, idx);
*/
static bool jana_pwr_desc_ok(const jana_pwr_cstate_desc_t *d, uint32_t idx)
{
    if ((d->state_id != idx) ||
        (d->entry_latency_ns > JANA_PWR_MAX_LATENCY_NS) ||
        (d->exit_latency_ns > JANA_PWR_MAX_LATENCY_NS)) {
        return false;
    }

    if (idx == JANA_PWR_C0) {
        if ((!d->supported) ||
            (d->entry_latency_ns != 0ULL) ||
            (d->exit_latency_ns != 0ULL) ||
            (!d->preserves_cache) ||
            (!d->allowed_in_operational)) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid_read(cfg);
  assigns \nothing;
  ensures (\result == \true) <==> jana_pwr_valid_config(cfg);
*/
static bool jana_pwr_cfg_ok(const jana_pwr_config_t *cfg)
{
    uint32_t s = 0U;

    if ((cfg->num_cores == 0U) ||
        (cfg->num_cores > JANA_MAX_CORES) ||
        (cfg->max_allowed_cstate >= JANA_PWR_MAX_STATES) ||
        (cfg->guard_band_ns > JANA_PWR_MAX_GUARD_NS) ||
        (!cfg->fixed_pstate_locked) ||
        (cfg->fixed_pstate_ratio == 0U)) {
        return false;
    }

    /*@
      loop invariant 0 <= s <= JANA_PWR_MAX_STATES;
      loop invariant \forall integer k; 0 <= k < s ==>
        jana_pwr_valid_desc(&cfg->states[k], k);
      loop assigns s;
      loop variant JANA_PWR_MAX_STATES - s;
    */
    for (s = 0U; s < JANA_PWR_MAX_STATES; s++) {
        if (!jana_pwr_desc_ok(&cfg->states[s], s)) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid_read(pwr);
  assigns \nothing;
  ensures (\result == \true) <==> jana_pwr_valid_state(pwr);
*/
static bool jana_pwr_state_ok(const jana_pwr_state_t *pwr)
{
    uint32_t c = 0U;

    if ((!pwr->initialized) ||
        ((pwr->op_mode != JANA_MODE_OPERATIONAL) && (pwr->op_mode != JANA_MODE_MAINTENANCE))) {
        return false;
    }

    if (!jana_pwr_cfg_ok(&pwr->config)) {
        return false;
    }

    /*@
      loop invariant 0 <= c <= JANA_MAX_CORES;
      loop invariant \forall integer q; 0 <= q < c ==>
        jana_pwr_valid_cstate_id(pwr->cores[q].current_cstate);
      loop assigns c;
      loop variant JANA_MAX_CORES - c;
    */
    for (c = 0U; c < JANA_MAX_CORES; c++) {
        if (pwr->cores[c].current_cstate >= JANA_PWR_MAX_STATES) {
            return false;
        }
    }

    return true;
}

/*@
  requires \valid(dst);
  requires \valid_read(src);
  requires jana_pwr_valid_config(src);
  requires \separated(dst, src);
  assigns *dst;
  ensures jana_pwr_valid_config(dst);
*/
static void jana_pwr_copy_cfg(jana_pwr_config_t *dst, const jana_pwr_config_t *src)
{
    uint32_t s = 0U;

    /*@
      loop invariant 0 <= s <= JANA_PWR_MAX_STATES;
      loop invariant \forall integer k; 0 <= k < s ==>
        jana_pwr_valid_desc(&dst->states[k], k);
      loop assigns s, dst->states[0 .. JANA_PWR_MAX_STATES - 1];
      loop variant JANA_PWR_MAX_STATES - s;
    */
    for (s = 0U; s < JANA_PWR_MAX_STATES; s++) {
        dst->states[s] = src->states[s];
        dst->states[s].reserved0 = 0U;
    }
    dst->guard_band_ns = src->guard_band_ns;
    dst->num_cores = src->num_cores;
    dst->max_allowed_cstate = src->max_allowed_cstate;
    dst->fixed_pstate_ratio = src->fixed_pstate_ratio;
    dst->cat_active = src->cat_active;
    dst->fixed_pstate_locked = src->fixed_pstate_locked;
    dst->reserved0 = 0U;
    dst->reserved1 = 0U;
}

/*@
  requires \valid(pwr);
  assigns pwr->cores[0 .. JANA_MAX_CORES - 1];
  ensures \forall integer c; 0 <= c < JANA_MAX_CORES ==>
    pwr->cores[c].current_cstate == JANA_PWR_C0;
*/
static void jana_pwr_reset_cores(jana_pwr_state_t *pwr)
{
    uint32_t c = 0U;

    /*@
      loop invariant 0 <= c <= JANA_MAX_CORES;
      loop invariant \forall integer q; 0 <= q < c ==>
        pwr->cores[q].current_cstate == JANA_PWR_C0;
      loop assigns c, pwr->cores[0 .. JANA_MAX_CORES - 1];
      loop variant JANA_MAX_CORES - c;
    */
    for (c = 0U; c < JANA_MAX_CORES; c++) {
        uint32_t s = 0U;
        /*@
          loop invariant 0 <= s <= JANA_PWR_MAX_STATES;
          loop assigns s, pwr->cores[c].residency_ns[0 .. JANA_PWR_MAX_STATES - 1],
                          pwr->cores[c].transition_count[0 .. JANA_PWR_MAX_STATES - 1];
          loop variant JANA_PWR_MAX_STATES - s;
        */
        for (s = 0U; s < JANA_PWR_MAX_STATES; s++) {
            pwr->cores[c].residency_ns[s] = 0ULL;
            pwr->cores[c].transition_count[s] = 0ULL;
        }
        pwr->cores[c].current_cstate = JANA_PWR_C0;
        pwr->cores[c].reserved0 = 0U;
    }
}

jana_status_t jana_pwr_validate_config(const jana_pwr_config_t *cfg)
{
    if (cfg == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_pwr_cfg_ok(cfg)) {
        return JANA_ERR_INVALID_ARG;
    }

    return JANA_OK;
}

jana_status_t jana_pwr_init(jana_pwr_state_t *pwr,
                            const jana_pwr_config_t *cfg,
                            uint32_t initial_mode)
{
    if ((pwr == NULL) || (cfg == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (((initial_mode != JANA_MODE_OPERATIONAL) && (initial_mode != JANA_MODE_MAINTENANCE)) ||
        (!jana_pwr_cfg_ok(cfg))) {
        pwr->initialized = false;
        return JANA_ERR_INVALID_ARG;
    }

    jana_pwr_copy_cfg(&pwr->config, cfg);
    jana_pwr_reset_cores(pwr);
    pwr->op_mode = initial_mode;
    pwr->reserved0 = 0U;
    pwr->reserved1 = 0U;
    pwr->reserved2 = 0U;
    pwr->initialized = true;
    return JANA_OK;
}

jana_status_t jana_pwr_set_mode(jana_pwr_state_t *pwr, uint32_t new_mode)
{
    if (pwr == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_pwr_state_ok(pwr)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if ((new_mode != JANA_MODE_OPERATIONAL) && (new_mode != JANA_MODE_MAINTENANCE)) {
        return JANA_ERR_INVALID_ARG;
    }

    pwr->op_mode = new_mode;
    return JANA_OK;
}

jana_status_t jana_pwr_set_policy(jana_pwr_state_t *pwr,
                                  uint32_t max_allowed_cstate,
                                  uint64_t guard_band_ns,
                                  bool cat_active)
{
    uint32_t c = 0U;

    if (pwr == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_pwr_state_ok(pwr)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (pwr->op_mode == JANA_MODE_OPERATIONAL) {
        return JANA_ERR_DENIED;
    }

    if ((max_allowed_cstate >= JANA_PWR_MAX_STATES) ||
        (guard_band_ns > JANA_PWR_MAX_GUARD_NS)) {
        return JANA_ERR_INVALID_ARG;
    }

    /*@
      loop invariant 0 <= c <= pwr->config.num_cores;
      loop assigns c;
      loop variant pwr->config.num_cores - c;
    */
    for (c = 0U; c < pwr->config.num_cores; c++) {
        if (pwr->cores[c].current_cstate != JANA_PWR_C0) {
            return JANA_ERR_DENIED;
        }
    }

    pwr->config.max_allowed_cstate = max_allowed_cstate;
    pwr->config.guard_band_ns = guard_band_ns;
    pwr->config.cat_active = cat_active;
    return JANA_OK;
}

jana_status_t jana_pwr_select_cstate(jana_pwr_state_t *pwr,
                                     uint32_t core_id,
                                     uint64_t slack_ns,
                                     uint32_t *out_cstate)
{
    uint32_t selected = JANA_PWR_C0;
    uint32_t s = 0U;

    if ((pwr == NULL) || (out_cstate == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_pwr_state_ok(pwr)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (core_id >= pwr->config.num_cores) {
        return JANA_ERR_INVALID_ARG;
    }

    /*@
      loop invariant 1 <= s <= JANA_PWR_MAX_STATES;
      loop invariant selected <= pwr->config.max_allowed_cstate;
      loop invariant jana_pwr_valid_cstate_id(selected);
      loop invariant (selected != JANA_PWR_C0) ==>
        (pwr->config.states[selected].supported == \true) &&
        ((pwr->op_mode != JANA_MODE_OPERATIONAL) ||
         (pwr->config.states[selected].allowed_in_operational == \true)) &&
        ((!pwr->config.cat_active) ||
         (pwr->config.states[selected].preserves_cache == \true)) &&
        (pwr->config.states[selected].entry_latency_ns +
         pwr->config.states[selected].exit_latency_ns +
         pwr->config.guard_band_ns <= slack_ns);
      loop assigns s, selected;
      loop variant JANA_PWR_MAX_STATES - s;
    */
    for (s = 1U; s < JANA_PWR_MAX_STATES; s++) {
        uint64_t req_ns = pwr->config.states[s].entry_latency_ns +
                          pwr->config.states[s].exit_latency_ns +
                          pwr->config.guard_band_ns;
        bool mode_ok = (pwr->op_mode != JANA_MODE_OPERATIONAL) ||
                       pwr->config.states[s].allowed_in_operational;
        bool cat_ok = (!pwr->config.cat_active) ||
                      pwr->config.states[s].preserves_cache;
        if ((s <= pwr->config.max_allowed_cstate) &&
            pwr->config.states[s].supported &&
            mode_ok &&
            cat_ok &&
            (req_ns <= slack_ns)) {
            selected = s;
        }
    }

    pwr->cores[core_id].current_cstate = selected;
    if (pwr->cores[core_id].transition_count[selected] < UINT64_MAX) {
        pwr->cores[core_id].transition_count[selected] += 1ULL;
    }
    if (pwr->cores[core_id].residency_ns[selected] <= (UINT64_MAX - slack_ns)) {
        pwr->cores[core_id].residency_ns[selected] += slack_ns;
    } else {
        pwr->cores[core_id].residency_ns[selected] = UINT64_MAX;
    }

    *out_cstate = selected;
    return JANA_OK;
}

jana_status_t jana_pwr_exit_idle(jana_pwr_state_t *pwr, uint32_t core_id)
{
    if (pwr == NULL) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_pwr_state_ok(pwr)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (core_id >= pwr->config.num_cores) {
        return JANA_ERR_INVALID_ARG;
    }

    pwr->cores[core_id].current_cstate = JANA_PWR_C0;
    if (pwr->cores[core_id].transition_count[JANA_PWR_C0] < UINT64_MAX) {
        pwr->cores[core_id].transition_count[JANA_PWR_C0] += 1ULL;
    }
    return JANA_OK;
}

jana_status_t jana_pwr_get_telemetry(const jana_pwr_state_t *pwr,
                                     uint32_t core_id,
                                     jana_pwr_core_state_t *out_core)
{
    if ((pwr == NULL) || (out_core == NULL)) {
        return JANA_ERR_NULL_PTR;
    }

    if (!jana_pwr_state_ok(pwr)) {
        return JANA_ERR_NOT_INITIALIZED;
    }

    if (core_id >= pwr->config.num_cores) {
        return JANA_ERR_INVALID_ARG;
    }

    *out_core = pwr->cores[core_id];
    return JANA_OK;
}
