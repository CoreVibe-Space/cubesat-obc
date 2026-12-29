/**
 * @file test_safety_wiring.c
 * @brief Verifies the FMM invokes safety_outputs_apply() on SAFE entry.
 *
 * Links the real flight mode manager, data layer and actuator output layer;
 * pwm_hal_* / pin_hal_* are instrumented strong symbols.
 *
 * Tests:
 *   T-SW-01 fmm_force_safe() applies safe outputs immediately
 *   T-SW-02 fmm_request_transition(FM_SAFE) applies safe outputs
 *   T-SW-03 non-SAFE transitions do not call safety outputs
 *   T-SW-04 SAFE latch blocks stale re-enable; authorised exit clears it
 */

#include "actuator_output.h"
#include "data_layer.h"
#include "fault_manager.h"
#include "flight_mode.h"
#include "logger.h"
#include "pico_pins.h"
#include "pin_hal.h"
#include "pwm_hal.h"

#include <stdbool.h>
#include <stdio.h>

/* ------------------------------------------------------------------ */
/* FMM dependencies                                                    */
/* ------------------------------------------------------------------ */

static fault_level_t s_fault_level = FAULT_LEVEL_NONE;

fault_level_t fault_get_highest_level(void)
{
  return s_fault_level;
}

void log_event(uint16_t event_id, log_class_t log_class, const void *data, uint8_t data_len)
{
  (void)event_id;
  (void)log_class;
  (void)data;
  (void)data_len;
}

/* ------------------------------------------------------------------ */
/* Instrumented low-level mocks                                        */
/* ------------------------------------------------------------------ */

static int s_pin_writes[32] = {0};
static bool s_pin_level[32] = {false};
static int s_pwm_duty_calls[2][3] = {{0}};
static float s_pwm_duty[2][3] = {{0.0f}};
static int s_pwm_enable_calls[2][3] = {{0}};
static bool s_pwm_enabled[2][3] = {{false}};

int pwm_hal_rw_init(void)
{
  return 0;
}

void pwm_hal_rw_set_duty(uint8_t axis, float duty_cycle)
{
  s_pwm_duty_calls[0][axis]++;
  s_pwm_duty[0][axis] = duty_cycle;
}

void pwm_hal_rw_enable(uint8_t axis, bool enable)
{
  s_pwm_enable_calls[0][axis]++;
  s_pwm_enabled[0][axis] = enable;
}

int pwm_hal_mtq_init(void)
{
  return 0;
}

void pwm_hal_mtq_set_duty(uint8_t axis, float duty_cycle)
{
  s_pwm_duty_calls[1][axis]++;
  s_pwm_duty[1][axis] = duty_cycle;
}

void pwm_hal_mtq_enable(uint8_t axis, bool enable)
{
  s_pwm_enable_calls[1][axis]++;
  s_pwm_enabled[1][axis] = enable;
}

void pin_hal_init_output(uint8_t pin, bool initial_level)
{
  s_pin_level[pin] = initial_level;
}

void pin_hal_write(uint8_t pin, bool level)
{
  s_pin_writes[pin]++;
  s_pin_level[pin] = level;
}

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static int g_failures = 0;

#define CHECK(cond, msg)                                                                           \
  do                                                                                               \
  {                                                                                                \
    if (!(cond))                                                                                   \
    {                                                                                              \
      printf("  FAIL [%s:%d] %s\n", __func__, __LINE__, (msg));                                    \
      g_failures++;                                                                                \
    }                                                                                              \
  } while (0)

static void reset_mocks(void)
{
  for (int i = 0; i < 32; i++)
  {
    s_pin_writes[i] = 0;
    s_pin_level[i] = false;
  }
  for (int g = 0; g < 2; g++)
  {
    for (int a = 0; a < 3; a++)
    {
      s_pwm_duty_calls[g][a] = 0;
      s_pwm_duty[g][a] = 0.0f;
      s_pwm_enable_calls[g][a] = 0;
      s_pwm_enabled[g][a] = false;
    }
  }
}

static bool safety_was_applied(void)
{
  if (s_pin_writes[ACTUATOR_ENABLE_PIN] == 0 || s_pin_level[ACTUATOR_ENABLE_PIN])
  {
    return false;
  }
  for (int g = 0; g < 2; g++)
  {
    for (int a = 0; a < 3; a++)
    {
      if (s_pwm_duty_calls[g][a] == 0 || s_pwm_duty[g][a] != 0.0f)
      {
        return false;
      }
      if (s_pwm_enable_calls[g][a] == 0 || s_pwm_enabled[g][a])
      {
        return false;
      }
    }
  }
  return !s_pin_level[RW1_DIR_PIN] && !s_pin_level[RW2_DIR_PIN] && !s_pin_level[RW3_DIR_PIN] &&
         !s_pin_level[MTQ_X_DIR_PIN] && !s_pin_level[MTQ_Y_DIR_PIN] && !s_pin_level[MTQ_Z_DIR_PIN];
}

/* Puts the system in FM_NOMINAL with RW output active and non-zero duty. */
static void bring_up_nominal(void)
{
  s_fault_level = FAULT_LEVEL_NONE;
  data_layer_init();
  flight_mode_manager_init();
  CHECK(actuator_output_init() == 0, "actuator_output_init must succeed");
  reset_mocks();

  CHECK(fmm_request_transition(FM_DETUMBLE) == FMM_OK, "BOOT->DETUMBLE");
  CHECK(fmm_request_transition(FM_NOMINAL) == FMM_OK, "DETUMBLE->NOMINAL");
  actuator_output_mode_apply(FM_NOMINAL);
  actuator_output_rw_set(0, 0.5f);
  CHECK(s_pin_level[ACTUATOR_ENABLE_PIN], "precondition: rail high");
  CHECK(s_pwm_duty[0][0] == 0.5f, "precondition: RW duty 0.5");
}

/* ------------------------------------------------------------------ */
/* T-SW-01 fmm_force_safe() applies safe outputs immediately           */
/* ------------------------------------------------------------------ */

static void test_force_safe(void)
{
  bring_up_nominal();
  fmm_force_safe();
  CHECK(fmm_get_mode() == FM_SAFE, "mode FM_SAFE after force");
  CHECK(safety_was_applied(), "fmm_force_safe must apply safe outputs");
  printf("  PASS T-SW-01 force_safe safe outputs\n");
}

/* ------------------------------------------------------------------ */
/* T-SW-02 fmm_request_transition(FM_SAFE) applies safe outputs        */
/* ------------------------------------------------------------------ */

static void test_request_safe(void)
{
  bring_up_nominal();
  CHECK(fmm_request_transition(FM_SAFE) == FMM_OK, "NOMINAL->SAFE allowed");
  CHECK(fmm_get_mode() == FM_SAFE, "mode FM_SAFE after request");
  CHECK(safety_was_applied(), "SAFE transition must apply safe outputs");
  printf("  PASS T-SW-02 request SAFE safe outputs\n");
}

/* ------------------------------------------------------------------ */
/* T-SW-03 non-SAFE transitions do not call safety outputs             */
/* ------------------------------------------------------------------ */

static void test_non_safe_transition(void)
{
  s_fault_level = FAULT_LEVEL_NONE;
  data_layer_init();
  flight_mode_manager_init();
  CHECK(actuator_output_init() == 0, "actuator_output_init must succeed");
  reset_mocks();

  CHECK(fmm_request_transition(FM_DETUMBLE) == FMM_OK, "BOOT->DETUMBLE");
  CHECK(s_pin_writes[ACTUATOR_ENABLE_PIN] == 0, "no enable write on DETUMBLE transition");
  CHECK(s_pwm_duty_calls[0][0] == 0 && s_pwm_duty_calls[1][0] == 0,
        "no PWM writes on DETUMBLE transition");
  printf("  PASS T-SW-03 non-SAFE transition\n");
}

/* ------------------------------------------------------------------ */
/* T-SW-04 SAFE latch vs stale snapshot / authorised exit              */
/* ------------------------------------------------------------------ */

static void test_safe_latch_and_authorised_exit(void)
{
  bring_up_nominal();
  CHECK(fmm_request_transition(FM_SAFE) == FMM_OK, "NOMINAL->SAFE allowed");
  CHECK(safety_was_applied(), "SAFE applied");

  reset_mocks();
  /* Stale task snapshot still says NOMINAL: must NOT re-enable outputs. */
  actuator_output_mode_apply(FM_NOMINAL);
  CHECK(s_pin_writes[ACTUATOR_ENABLE_PIN] == 0, "stale NOMINAL must not write enable");
  CHECK(s_pin_level[ACTUATOR_ENABLE_PIN] == false, "rail stays low while latched");
  CHECK(s_pwm_enable_calls[0][0] == 0, "no RW slice enable while latched");

  /* Authorised SAFE exit clears the latch; next control step enables.
   * Age the SAFE entry tick so the 5 s minimum dwell is satisfied. */
  data_layer_set_mode_entry_tick((uint32_t)(0u - 5000u));
  CHECK(fmm_request_transition(FM_DETUMBLE) == FMM_OK, "SAFE->DETUMBLE allowed");
  actuator_output_mode_apply(FM_DETUMBLE);
  CHECK(s_pin_level[ACTUATOR_ENABLE_PIN] == true, "rail enabled after authorised exit");
  CHECK(s_pwm_enabled[1][0] == true, "MTQ group enabled in DETUMBLE");
  CHECK(s_pwm_enabled[0][0] == false, "RW group stays disabled in DETUMBLE");
  printf("  PASS T-SW-04 SAFE latch and authorised exit\n");
}

int main(void)
{
  printf("=== SAFE output wiring tests ===\n");
  test_force_safe();
  test_request_safe();
  test_non_safe_transition();
  test_safe_latch_and_authorised_exit();

  if (g_failures == 0)
  {
    printf("ALL SAFE WIRING TESTS PASSED\n");
    return 0;
  }
  printf("%d SAFE WIRING TEST(S) FAILED\n", g_failures);
  return 1;
}
