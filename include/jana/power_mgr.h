/**
 * @file power_mgr.h
 * @brief Seletor Determinístico de Baixo Consumo Limitado por Folga (Slack-Gated Low Power, M4).
 * @req HLR-PWR-001, HLR-PWR-002, HLR-PWR-003, HLR-SYS-003, HLR-SAFE-002
 * @llr LLR-PWR-001, LLR-PWR-002, LLR-PWR-003
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef JANA_POWER_MGR_H
#define JANA_POWER_MGR_H

#include "jana/mc_sched.h"
#include "jana/slot_loader.h"

#define JANA_PWR_C0               0U
#define JANA_PWR_C1               1U
#define JANA_PWR_C1E              2U
#define JANA_PWR_C2               3U
#define JANA_PWR_MAX_STATES       4U

#define JANA_PWR_MAX_LATENCY_NS   1000000000ULL
#define JANA_PWR_MAX_GUARD_NS     1000000000ULL

typedef struct {
    uint64_t entry_latency_ns;
    uint64_t exit_latency_ns;
    uint32_t state_id;
    bool supported;
    bool preserves_cache;
    bool allowed_in_operational;
    uint8_t reserved0;
} jana_pwr_cstate_desc_t;

typedef struct {
    jana_pwr_cstate_desc_t states[JANA_PWR_MAX_STATES];
    uint64_t guard_band_ns;
    uint32_t num_cores;
    uint32_t max_allowed_cstate;
    uint32_t fixed_pstate_ratio;
    bool cat_active;
    bool fixed_pstate_locked;
    uint8_t reserved0;
    uint8_t reserved1;
} jana_pwr_config_t;

typedef struct {
    uint64_t residency_ns[JANA_PWR_MAX_STATES];
    uint64_t transition_count[JANA_PWR_MAX_STATES];
    uint32_t current_cstate;
    uint32_t reserved0;
} jana_pwr_core_state_t;

typedef struct {
    jana_pwr_config_t config;
    jana_pwr_core_state_t cores[JANA_MAX_CORES];
    uint32_t op_mode;
    bool initialized;
    uint8_t reserved0;
    uint8_t reserved1;
    uint8_t reserved2;
} jana_pwr_state_t;

/*@
  predicate jana_pwr_valid_cstate_id(integer s) =
    (0 <= s < JANA_PWR_MAX_STATES);

  predicate jana_pwr_valid_desc{L}(jana_pwr_cstate_desc_t *d, integer idx) =
    \valid_read(d) &&
    (d->state_id == idx) &&
    (d->entry_latency_ns <= JANA_PWR_MAX_LATENCY_NS) &&
    (d->exit_latency_ns <= JANA_PWR_MAX_LATENCY_NS) &&
    ((idx == JANA_PWR_C0) ==>
      ((d->supported == \true) &&
       (d->entry_latency_ns == 0) &&
       (d->exit_latency_ns == 0) &&
       (d->preserves_cache == \true) &&
       (d->allowed_in_operational == \true)));

  predicate jana_pwr_valid_config{L}(jana_pwr_config_t *cfg) =
    \valid_read(cfg) &&
    (1 <= cfg->num_cores <= JANA_MAX_CORES) &&
    (cfg->max_allowed_cstate < JANA_PWR_MAX_STATES) &&
    (cfg->guard_band_ns <= JANA_PWR_MAX_GUARD_NS) &&
    (cfg->fixed_pstate_locked == \true) &&
    (cfg->fixed_pstate_ratio >= 1U) &&
    (\forall integer s; 0 <= s < JANA_PWR_MAX_STATES ==>
      jana_pwr_valid_desc(&cfg->states[s], s));

  predicate jana_pwr_valid_state{L}(jana_pwr_state_t *pwr) =
    \valid_read(pwr) &&
    (pwr->initialized == \true) &&
    jana_slot_valid_mode(pwr->op_mode) &&
    jana_pwr_valid_config(&pwr->config) &&
    (\forall integer c; 0 <= c < JANA_MAX_CORES ==>
      jana_pwr_valid_cstate_id(pwr->cores[c].current_cstate));
*/

/*@
  requires (cfg == \null) || \valid_read(cfg);
  assigns \nothing;
  behavior null_ptr:
    assumes cfg == \null;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes cfg != \null;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) <==> jana_pwr_valid_config(cfg);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_pwr_validate_config(const jana_pwr_config_t *cfg);

/*@
  requires (pwr == \null) || \valid(pwr);
  requires (cfg == \null) || \valid_read(cfg);
  requires (pwr != \null) && (cfg != \null) ==> \separated(pwr, cfg);
  behavior null_args:
    assumes (pwr == \null) || (cfg == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (pwr != \null) && (cfg != \null);
    assigns *pwr;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_ERR_INVALID_ARG) ==> (pwr->initialized == \false);
    ensures (\result == JANA_OK) ==> jana_pwr_valid_state(pwr);
    ensures (\result == JANA_OK) ==> (pwr->op_mode == initial_mode);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_pwr_init(jana_pwr_state_t *pwr,
                            const jana_pwr_config_t *cfg,
                            uint32_t initial_mode);

/*@
  requires (pwr == \null) || \valid(pwr);
  behavior null_ptr:
    assumes pwr == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes pwr != \null;
    assigns pwr->op_mode;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_pwr_valid_state(pwr);
    ensures (\result == JANA_OK) ==> (pwr->op_mode == new_mode);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_pwr_set_mode(jana_pwr_state_t *pwr, uint32_t new_mode);

/*@
  requires (pwr == \null) || \valid(pwr);
  behavior null_ptr:
    assumes pwr == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes pwr != \null;
    assigns pwr->config.max_allowed_cstate,
            pwr->config.guard_band_ns,
            pwr->config.cat_active;
    ensures (\result == JANA_OK) ||
            (\result == JANA_ERR_NOT_INITIALIZED) ||
            (\result == JANA_ERR_DENIED) ||
            (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_pwr_valid_state(pwr);
    ensures (\result == JANA_OK) ==> (\old(pwr->op_mode) == JANA_MODE_MAINTENANCE);
    ensures (\result == JANA_OK) ==> (pwr->config.max_allowed_cstate == max_allowed_cstate);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_pwr_set_policy(jana_pwr_state_t *pwr,
                                  uint32_t max_allowed_cstate,
                                  uint64_t guard_band_ns,
                                  bool cat_active);

/*@
  requires (pwr == \null) || \valid(pwr);
  requires (out_cstate == \null) || \valid(out_cstate);
  requires (pwr != \null) && (out_cstate != \null) ==> \separated(pwr, out_cstate);
  behavior null_args:
    assumes (pwr == \null) || (out_cstate == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (pwr != \null) && (out_cstate != \null);
    assigns pwr->cores[0 .. JANA_MAX_CORES - 1], *out_cstate;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_pwr_valid_state(pwr);
    ensures (\result == JANA_OK) ==> (core_id < pwr->config.num_cores);
    ensures (\result == JANA_OK) ==> (*out_cstate == pwr->cores[core_id].current_cstate);
    ensures (\result == JANA_OK) ==> (*out_cstate <= pwr->config.max_allowed_cstate);
    ensures (\result == JANA_OK) && (*out_cstate != JANA_PWR_C0) ==>
      (pwr->config.states[*out_cstate].supported == \true) &&
      ((pwr->op_mode != JANA_MODE_OPERATIONAL) ||
       (pwr->config.states[*out_cstate].allowed_in_operational == \true)) &&
      ((!pwr->config.cat_active) ||
       (pwr->config.states[*out_cstate].preserves_cache == \true)) &&
      (pwr->config.states[*out_cstate].entry_latency_ns +
       pwr->config.states[*out_cstate].exit_latency_ns +
       pwr->config.guard_band_ns <= slack_ns);
    ensures (\result == JANA_OK) ==>
      (\forall integer q; 0 <= q < JANA_MAX_CORES && q != core_id ==>
        (pwr->cores[q].current_cstate == \old(pwr->cores[q].current_cstate)) &&
        (pwr->cores[q].residency_ns[0] == \old(pwr->cores[q].residency_ns[0])) &&
        (pwr->cores[q].transition_count[0] == \old(pwr->cores[q].transition_count[0])));
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_pwr_select_cstate(jana_pwr_state_t *pwr,
                                     uint32_t core_id,
                                     uint64_t slack_ns,
                                     uint32_t *out_cstate);

/*@
  requires (pwr == \null) || \valid(pwr);
  behavior null_ptr:
    assumes pwr == \null;
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes pwr != \null;
    assigns pwr->cores[0 .. JANA_MAX_CORES - 1];
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_INVALID_ARG);
    ensures (\result == JANA_OK) ==> jana_pwr_valid_state(pwr);
    ensures (\result == JANA_OK) ==> (core_id < pwr->config.num_cores);
    ensures (\result == JANA_OK) ==> (pwr->cores[core_id].current_cstate == JANA_PWR_C0);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_pwr_exit_idle(jana_pwr_state_t *pwr, uint32_t core_id);

/*@
  requires (pwr == \null) || \valid_read(pwr);
  requires (out_core == \null) || \valid(out_core);
  requires (pwr != \null) && (out_core != \null) ==> \separated(pwr, out_core);
  behavior null_args:
    assumes (pwr == \null) || (out_core == \null);
    assigns \nothing;
    ensures \result == JANA_ERR_NULL_PTR;
  behavior non_null:
    assumes (pwr != \null) && (out_core != \null);
    assigns *out_core;
    ensures (\result == JANA_OK) || (\result == JANA_ERR_NOT_INITIALIZED) || (\result == JANA_ERR_INVALID_ARG);
  complete behaviors;
  disjoint behaviors;
*/
jana_status_t jana_pwr_get_telemetry(const jana_pwr_state_t *pwr,
                                     uint32_t core_id,
                                     jana_pwr_core_state_t *out_core);

#endif /* JANA_POWER_MGR_H */
