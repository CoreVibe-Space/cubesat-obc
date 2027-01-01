/**
 * @file actuator_output.h
 * @brief Actuator output layer — TB6612 (reaction wheels) / DRV8833 (magnetorquers).
 *
 * Hardware mapping (Option A, BASELINE_STATUS §4.2):
 *   TB6612 (RW)  : AIN1 = PWM (GPIO10/11/12), AIN2 = DIR (GPIO6/20/21),
 *                  PWMA/B/C + STBY tied to ACTUATOR_ENABLE (GPIO13).
 *   DRV8833 (MTQ): IN1  = PWM (GPIO22/15/17), IN2  = DIR (GPIO2/3/14),
 *                  nSLEEP tied to ACTUATOR_ENABLE (GPIO13).
 *
 * Signed command convention (per axis, normalised):
 *   c > 0  -> DIR = 0, PWM duty = c
 *   c < 0  -> DIR = 1, PWM duty = 1 - |c|  (inverted duty, brake on high phase)
 *   c == 0 -> DIR = 0, PWM duty = 0
 *
 * Commands are clamped to [-1, 1] and ignored while the rail or the group is
 * inactive. All output pins start safe (rail off, PWM 0, DIR 0).
 *
 * Mode gating (BASELINE_STATUS §4.3):
 *   FM_DETUMBLE                 -> rail enabled, MTQ active only
 *   FM_NOMINAL / FM_DIAGNOSTIC  -> rail enabled, RW active only
 *   FM_BOOT / FM_SAFE / PAYLOAD -> safety_outputs_apply()
 *
 * Spec ref: BASELINE_STATUS §4.2, §4.3, §9.1; README actuator wiring notes.
 */

#ifndef ACTUATOR_OUTPUT_H
#define ACTUATOR_OUTPUT_H

#include "flight_mode.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

  /**
   * @brief Initialise PWM slices, DIR pins and ACTUATOR_ENABLE (all safe).
   *
   * Configures all DIR pins low, ACTUATOR_ENABLE low and initialises the RW
   * and MTQ PWM slices at zero duty. Outputs remain disabled until a mode is
   * applied via actuator_output_mode_apply().
   *
   * @return 0 on success, non-zero if a PWM init failed.
   */
  int actuator_output_init(void);

  /**
   * @brief Force all actuator outputs to the safe electrical state.
   *
   * Sequence: ACTUATOR_ENABLE=0 first, then all PWM duties 0 with slices
   * disabled and all DIR pins low. ISR-safe (register writes only); safe to
   * call before actuator_output_init().
   */
  void safety_outputs_apply(void);

  /**
   * @brief Idempotently apply mode-dependent actuator gating.
   *
   * Enables the rail and the group required by @p mode, zeroing and
   * disabling any group that must be inactive. For non-actuator modes
   * (BOOT, SAFE, PAYLOAD) this calls safety_outputs_apply().
   *
   * While the SAFE latch is set (after any safety_outputs_apply() call),
   * an active mode is refused until the FMM clears the latch on an
   * authorised non-SAFE transition via actuator_output_clear_safe_latch().
   */
  void actuator_output_mode_apply(flight_mode_t mode);

  /**
   * @brief Release the SAFE latch after an authorised non-SAFE transition.
   *
   * Called by the Flight Mode Manager once a transition away from FM_SAFE
   * has been accepted. Task context only.
   */
  void actuator_output_clear_safe_latch(void);

  /**
   * @brief Command a reaction-wheel axis with a signed normalised value.
   *
   * Ignored if the rail or the RW group is inactive or @p axis >= 3, and
   * ignored for an axis currently owned by the bench override.
   * @param axis    0..2
   * @param command Signed command in [-1, 1] (clamped; non-finite -> 0).
   */
  void actuator_output_rw_set(uint8_t axis, float command);

  /**
   * @brief Bench-only override: drive one reaction-wheel axis directly.
   *
   * The first call claims every RW axis at zero and suppresses controller
   * writes (`actuator_output_rw_set`) on all axes until the RW group is
   * disabled or a SAFE output state is applied; @p axis is then driven with
   * @p command. Later calls just update @p axis.
   *
   * @param axis    0..2
   * @param command Signed command in [-1, 1] (clamped; non-finite -> 0).
   * @return true if the override was applied; false if outputs are inactive.
   */
  bool actuator_output_rw_bench_set(uint8_t axis, float command);

  /**
   * @brief Stop every bench-overridden axis and hold it at zero.
   *
   * Drives each overridden axis to command 0 and keeps the override latched
   * so the attitude controller cannot resume driving that axis until the RW
   * group is disabled (mode change) or SAFE outputs are applied. No-op when
   * no override is active.
   */
  void actuator_output_rw_bench_stop(void);

  /**
   * @brief Command a magnetorquer axis with a signed normalised value.
   *
   * Ignored if the rail or the MTQ group is inactive or @p axis >= 3.
   * @param axis    0..2 (X, Y, Z)
   * @param command Signed command in [-1, 1] (clamped; non-finite -> 0).
   */
  void actuator_output_mtq_set(uint8_t axis, float command);

#ifdef __cplusplus
}
#endif

#endif /* ACTUATOR_OUTPUT_H */
