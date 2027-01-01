/**
 * @file actuator_output.c
 * @brief Actuator output layer — TB6612 (RW) / DRV8833 (MTQ) wiring.
 *
 * See include/actuator_output.h for the mapping and safety rules.
 * Spec ref: BASELINE_STATUS §4.2, §4.3, §9.1.
 */

#include "actuator_output.h"

#include "pico_pins.h"
#include "pin_hal.h"
#include "pwm_hal.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define ACTUATOR_AXES 3u

static const uint8_t s_rw_dir_pins[ACTUATOR_AXES] = {
    RW1_DIR_PIN,
    RW2_DIR_PIN,
    RW3_DIR_PIN,
};

static const uint8_t s_mtq_dir_pins[ACTUATOR_AXES] = {
    MTQ_X_DIR_PIN,
    MTQ_Y_DIR_PIN,
    MTQ_Z_DIR_PIN,
};

/* Gating state is written by task context and by safety_outputs_apply() from
 * ISR context, so it is volatile. The SAFE latch stays set after a safe-outputs
 * application until the FMM authorises a fresh non-SAFE transition, so a task
 * holding a stale mode snapshot cannot re-enable the outputs. */
static volatile bool s_rail_enabled = false;
static volatile bool s_rw_active = false;
static volatile bool s_mtq_active = false;
static volatile bool s_safe_latched = false;

/* Bench override (RW_TEST): per-axis fixed command that suppresses
 * controller writes until the group is disabled or SAFE is applied.
 * actuator_output_rw_bench_stop() zeroes the axis but keeps the latch. */
static volatile bool s_rw_bench_active[3] = {false, false, false};

static void rw_bench_reset(void)
{
  for (uint8_t i = 0; i < 3; i++)
  {
    s_rw_bench_active[i] = false;
  }
}

typedef void (*pwm_set_duty_fn)(uint8_t axis, float duty_cycle);

/* Translate a signed normalised command into DIR level + PWM duty. */
static void command_axis(uint8_t dir_pin, uint8_t axis, float command, pwm_set_duty_fn set_duty)
{
  bool dir = false;
  float duty = 0.0f;

  /* Non-finite input (NaN, +/-Inf) -> safe neutral command. */
  if (!isfinite(command))
  {
    command = 0.0f;
  }

  if (command > 0.0f)
  {
    /* Forward: PWM on IN1, DIR low. */
    duty = (command > 1.0f) ? 1.0f : command;
  }
  else if (command < 0.0f)
  {
    /* Reverse: DIR high, inverted duty (1 - |c|); brake on the high phase. */
    float mag = -command;
    if (mag > 1.0f)
    {
      mag = 1.0f;
    }
    dir = true;
    duty = 1.0f - mag;
  }
  /* Zero, +0/-0 and NaN fall through to DIR=0, duty=0 (safe coast). */

  pin_hal_write(dir_pin, dir);
  set_duty(axis, duty);
}

static void rw_group_apply(bool active)
{
  if (active == s_rw_active)
  {
    return;
  }
  for (uint8_t i = 0; i < ACTUATOR_AXES; i++)
  {
    pin_hal_write(s_rw_dir_pins[i], false);
    pwm_hal_rw_set_duty(i, 0.0f);
    pwm_hal_rw_enable(i, active);
  }
  if (!active)
  {
    rw_bench_reset();
  }
  s_rw_active = active;
}

static void mtq_group_apply(bool active)
{
  if (active == s_mtq_active)
  {
    return;
  }
  for (uint8_t i = 0; i < ACTUATOR_AXES; i++)
  {
    pin_hal_write(s_mtq_dir_pins[i], false);
    pwm_hal_mtq_set_duty(i, 0.0f);
    pwm_hal_mtq_enable(i, active);
  }
  s_mtq_active = active;
}

int actuator_output_init(void)
{
  int rw_rc = pwm_hal_rw_init();
  int mtq_rc = pwm_hal_mtq_init();

  pin_hal_init_output(ACTUATOR_ENABLE_PIN, false);
  for (uint8_t i = 0; i < ACTUATOR_AXES; i++)
  {
    pin_hal_init_output(s_rw_dir_pins[i], false);
    pin_hal_init_output(s_mtq_dir_pins[i], false);
  }

  s_rail_enabled = false;
  s_rw_active = false;
  s_mtq_active = false;
  s_safe_latched = false;
  rw_bench_reset();

  return (rw_rc == 0 && mtq_rc == 0) ? 0 : -1;
}

void safety_outputs_apply(void)
{
  /* Latch first: until the FMM authorises a non-SAFE transition, no task
   * context may re-enable the outputs (closes the stale-snapshot window). */
  s_safe_latched = true;

  /* Kill the actuator rail first, then neutralise every channel. */
  pin_hal_write(ACTUATOR_ENABLE_PIN, false);
  s_rail_enabled = false;

  for (uint8_t i = 0; i < ACTUATOR_AXES; i++)
  {
    pin_hal_write(s_rw_dir_pins[i], false);
    pwm_hal_rw_set_duty(i, 0.0f);
    pwm_hal_rw_enable(i, false);

    pin_hal_write(s_mtq_dir_pins[i], false);
    pwm_hal_mtq_set_duty(i, 0.0f);
    pwm_hal_mtq_enable(i, false);
  }

  s_rw_active = false;
  s_mtq_active = false;
  rw_bench_reset();
}

void actuator_output_mode_apply(flight_mode_t mode)
{
  bool rw_active = (mode == FM_NOMINAL) || (mode == FM_DIAGNOSTIC);
  bool mtq_active = (mode == FM_DETUMBLE);

  if (!rw_active && !mtq_active)
  {
    safety_outputs_apply();
    return;
  }

  /* Outputs stay locked out after SAFE until the FMM authorises a transition
   * (actuator_output_clear_safe_latch()). */
  if (s_safe_latched)
  {
    return;
  }

  if (!s_rail_enabled)
  {
    /* Start from a neutral state before powering the driver rail. */
    for (uint8_t i = 0; i < ACTUATOR_AXES; i++)
    {
      pin_hal_write(s_rw_dir_pins[i], false);
      pwm_hal_rw_set_duty(i, 0.0f);
      pwm_hal_rw_enable(i, false);
      pin_hal_write(s_mtq_dir_pins[i], false);
      pwm_hal_mtq_set_duty(i, 0.0f);
      pwm_hal_mtq_enable(i, false);
    }
    s_rw_active = false;
    s_mtq_active = false;
    pin_hal_write(ACTUATOR_ENABLE_PIN, true);
    s_rail_enabled = true;
  }

  if (rw_active)
  {
    mtq_group_apply(false);
    rw_group_apply(true);
  }
  else
  {
    rw_group_apply(false);
    mtq_group_apply(true);
  }

  /* If a SAFE entry preempted us while enabling, re-apply safe outputs. */
  if (s_safe_latched)
  {
    safety_outputs_apply();
  }
}

void actuator_output_clear_safe_latch(void)
{
  s_safe_latched = false;
}

void actuator_output_rw_set(uint8_t axis, float command)
{
  if (axis >= ACTUATOR_AXES || s_safe_latched || !s_rail_enabled || !s_rw_active)
  {
    return;
  }
  if (s_rw_bench_active[axis])
  {
    return; /* bench override owns this axis until cleared or expired */
  }
  command_axis(s_rw_dir_pins[axis], axis, command, pwm_hal_rw_set_duty);
}

bool actuator_output_rw_bench_set(uint8_t axis, float command)
{
  if (axis >= ACTUATOR_AXES || s_safe_latched || !s_rail_enabled || !s_rw_active)
  {
    return false;
  }
  if (!isfinite(command))
  {
    command = 0.0f;
  }
  if (command > 1.0f)
  {
    command = 1.0f;
  }
  else if (command < -1.0f)
  {
    command = -1.0f;
  }
  /* The first bench command claims every RW axis at zero so the attitude
   * controller cannot drive any motor while the bench holds control. */
  for (uint8_t i = 0; i < ACTUATOR_AXES; i++)
  {
    if (!s_rw_bench_active[i])
    {
      s_rw_bench_active[i] = true;
      command_axis(s_rw_dir_pins[i], i, 0.0f, pwm_hal_rw_set_duty);
    }
  }
  command_axis(s_rw_dir_pins[axis], axis, command, pwm_hal_rw_set_duty);
  return true;
}

void actuator_output_rw_bench_stop(void)
{
  for (uint8_t i = 0; i < ACTUATOR_AXES; i++)
  {
    if (!s_rw_bench_active[i])
    {
      continue;
    }
    if (!s_safe_latched && s_rail_enabled && s_rw_active)
    {
      command_axis(s_rw_dir_pins[i], i, 0.0f, pwm_hal_rw_set_duty);
    }
  }
}

void actuator_output_mtq_set(uint8_t axis, float command)
{
  if (axis >= ACTUATOR_AXES || s_safe_latched || !s_rail_enabled || !s_mtq_active)
  {
    return;
  }
  command_axis(s_mtq_dir_pins[axis], axis, command, pwm_hal_mtq_set_duty);
}
