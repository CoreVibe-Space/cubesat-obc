/**
 * @file test_actuator_output.c
 * @brief Unit tests for the actuator output layer (TB6612 / DRV8833 wiring).
 *
 * pwm_hal_* and pin_hal_* are replaced by instrumented strong symbols.
 *
 * Tests:
 *   T-AO-01 init: PWM inits, DIR and ACTUATOR_ENABLE initialised low
 *   T-AO-02 commands ignored while rail disabled
 *   T-AO-03 FM_DETUMBLE enables rail + MTQ only; signed mapping
 *   T-AO-04 signed mapping clamping and non-finite input
 *   T-AO-05 axis bounds
 *   T-AO-06 FM_NOMINAL enables RW only; RW mapping; MTQ commands ignored
 *   T-AO-07 FM_DIAGNOSTIC enables RW group
 *   T-AO-08 mode change DETUMBLE -> NOMINAL zeroes/disables MTQ first
 *   T-AO-09 SAFE / BOOT / PAYLOAD apply safe outputs
 *   T-AO-10 safety_outputs_apply disables rail before zeroing PWM
 *   T-AO-11 non-finite (+/-inf) -> neutral; MTQ axis bound while active
 *   T-AO-12 SAFE latch blocks stale re-enable until cleared
 */

#include "actuator_output.h"
#include "flight_mode.h"
#include "pico_pins.h"
#include "pin_hal.h"
#include "pwm_hal.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>

/* ------------------------------------------------------------------ */
/* Instrumented mocks                                                  */
/* ------------------------------------------------------------------ */

static int s_seq = 0;

static int s_rw_init_calls = 0;
static int s_mtq_init_calls = 0;
static int s_rw_duty_calls[3] = {0};
static float s_rw_duty[3] = {0.0f};
static int s_rw_enable_calls[3] = {0};
static bool s_rw_enabled[3] = {false};
static int s_mtq_duty_calls[3] = {0};
static float s_mtq_duty[3] = {0.0f};
static int s_mtq_enable_calls[3] = {0};
static bool s_mtq_enabled[3] = {false};

static int s_pin_init_calls[32] = {0};
static bool s_pin_init_level[32] = {false};
static int s_pin_write_calls[32] = {0};
static bool s_pin_level[32] = {false};

static int s_enable_off_seq = -1;
static int s_first_pwm_zero_seq = -1;

int pwm_hal_rw_init(void)
{
  s_rw_init_calls++;
  return 0;
}

void pwm_hal_rw_set_duty(uint8_t axis, float duty_cycle)
{
  s_rw_duty_calls[axis]++;
  s_rw_duty[axis] = duty_cycle;
  if (s_first_pwm_zero_seq < 0 && duty_cycle == 0.0f)
  {
    s_first_pwm_zero_seq = s_seq++;
  }
  else
  {
    s_seq++;
  }
}

void pwm_hal_rw_enable(uint8_t axis, bool enable)
{
  s_rw_enable_calls[axis]++;
  s_rw_enabled[axis] = enable;
}

int pwm_hal_mtq_init(void)
{
  s_mtq_init_calls++;
  return 0;
}

void pwm_hal_mtq_set_duty(uint8_t axis, float duty_cycle)
{
  s_mtq_duty_calls[axis]++;
  s_mtq_duty[axis] = duty_cycle;
  if (s_first_pwm_zero_seq < 0 && duty_cycle == 0.0f)
  {
    s_first_pwm_zero_seq = s_seq++;
  }
  else
  {
    s_seq++;
  }
}

void pwm_hal_mtq_enable(uint8_t axis, bool enable)
{
  s_mtq_enable_calls[axis]++;
  s_mtq_enabled[axis] = enable;
}

void pin_hal_init_output(uint8_t pin, bool initial_level)
{
  s_pin_init_calls[pin]++;
  s_pin_init_level[pin] = initial_level;
  s_pin_level[pin] = initial_level;
}

void pin_hal_write(uint8_t pin, bool level)
{
  s_pin_write_calls[pin]++;
  s_pin_level[pin] = level;
  if (pin == ACTUATOR_ENABLE_PIN && !level && s_enable_off_seq < 0)
  {
    s_enable_off_seq = s_seq++;
  }
  else
  {
    s_seq++;
  }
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

#define FPEQ(a, b) (fabsf((a) - (b)) < 1e-6f)

static void reset_mocks(void)
{
  s_seq = 0;
  s_rw_init_calls = 0;
  s_mtq_init_calls = 0;
  s_enable_off_seq = -1;
  s_first_pwm_zero_seq = -1;
  for (int i = 0; i < 3; i++)
  {
    s_rw_duty_calls[i] = 0;
    s_rw_duty[i] = 0.0f;
    s_rw_enable_calls[i] = 0;
    s_rw_enabled[i] = false;
    s_mtq_duty_calls[i] = 0;
    s_mtq_duty[i] = 0.0f;
    s_mtq_enable_calls[i] = 0;
    s_mtq_enabled[i] = false;
  }
  for (int i = 0; i < 32; i++)
  {
    s_pin_init_calls[i] = 0;
    s_pin_init_level[i] = false;
    s_pin_write_calls[i] = 0;
    s_pin_level[i] = false;
  }
}

/* ------------------------------------------------------------------ */
/* T-AO-01 init                                                        */
/* ------------------------------------------------------------------ */

static void test_init(void)
{
  reset_mocks();
  int ret = actuator_output_init();
  CHECK(ret == 0, "actuator_output_init must return 0");
  CHECK(s_rw_init_calls == 1, "pwm_hal_rw_init called once");
  CHECK(s_mtq_init_calls == 1, "pwm_hal_mtq_init called once");
  CHECK(s_pin_init_calls[ACTUATOR_ENABLE_PIN] == 1, "enable pin initialised");
  CHECK(s_pin_init_level[ACTUATOR_ENABLE_PIN] == false, "enable pin starts low");
  CHECK(s_pin_init_calls[RW1_DIR_PIN] == 1 && !s_pin_init_level[RW1_DIR_PIN], "RW1 DIR low");
  CHECK(s_pin_init_calls[RW2_DIR_PIN] == 1 && !s_pin_init_level[RW2_DIR_PIN], "RW2 DIR low");
  CHECK(s_pin_init_calls[RW3_DIR_PIN] == 1 && !s_pin_init_level[RW3_DIR_PIN], "RW3 DIR low");
  CHECK(s_pin_init_calls[MTQ_X_DIR_PIN] == 1 && !s_pin_init_level[MTQ_X_DIR_PIN], "MTQ X DIR low");
  CHECK(s_pin_init_calls[MTQ_Y_DIR_PIN] == 1 && !s_pin_init_level[MTQ_Y_DIR_PIN], "MTQ Y DIR low");
  CHECK(s_pin_init_calls[MTQ_Z_DIR_PIN] == 1 && !s_pin_init_level[MTQ_Z_DIR_PIN], "MTQ Z DIR low");
  printf("  PASS T-AO-01 init\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-02 commands ignored while disabled                             */
/* ------------------------------------------------------------------ */

static void test_commands_ignored_when_disabled(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();

  actuator_output_rw_set(0, 0.5f);
  actuator_output_mtq_set(0, 0.5f);
  CHECK(s_rw_duty_calls[0] == 0, "RW command ignored while rail disabled");
  CHECK(s_mtq_duty_calls[0] == 0, "MTQ command ignored while rail disabled");
  printf("  PASS T-AO-02 disabled gating\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-03 FM_DETUMBLE: MTQ only + signed mapping                      */
/* ------------------------------------------------------------------ */

static void test_detumble_mtq_only(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();

  actuator_output_mode_apply(FM_DETUMBLE);
  CHECK(s_pin_write_calls[ACTUATOR_ENABLE_PIN] == 1, "rail enabled once");
  CHECK(s_pin_level[ACTUATOR_ENABLE_PIN] == true, "rail is high");
  for (int i = 0; i < 3; i++)
  {
    CHECK(s_mtq_enabled[i] == true, "MTQ slice enabled in DETUMBLE");
    CHECK(s_rw_enabled[i] == false, "RW slice must stay disabled in DETUMBLE");
    CHECK(FPEQ(s_rw_duty[i], 0.0f), "RW duty stays 0 in DETUMBLE");
  }

  actuator_output_mtq_set(0, 0.5f);
  CHECK(s_pin_level[MTQ_X_DIR_PIN] == false, "positive command -> DIR low");
  CHECK(FPEQ(s_mtq_duty[0], 0.5f), "positive command -> duty = c");

  actuator_output_mtq_set(1, -0.25f);
  CHECK(s_pin_level[MTQ_Y_DIR_PIN] == true, "negative command -> DIR high");
  CHECK(FPEQ(s_mtq_duty[1], 0.75f), "negative command -> duty = 1-|c|");

  actuator_output_mtq_set(2, -1.0f);
  CHECK(s_pin_level[MTQ_Z_DIR_PIN] == true, "full reverse -> DIR high");
  CHECK(FPEQ(s_mtq_duty[2], 0.0f), "full reverse -> duty 0");

  /* RW commands are ignored while the RW group is inactive */
  int before = s_rw_duty_calls[0];
  actuator_output_rw_set(0, 0.5f);
  CHECK(s_rw_duty_calls[0] == before, "RW command ignored in DETUMBLE");
  printf("  PASS T-AO-03 DETUMBLE MTQ mapping\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-04 clamping + non-finite                                       */
/* ------------------------------------------------------------------ */

static void test_clamping(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();
  actuator_output_mode_apply(FM_NOMINAL);

  actuator_output_rw_set(0, 5.0f);
  CHECK(s_pin_level[RW1_DIR_PIN] == false, "clamped positive -> DIR low");
  CHECK(FPEQ(s_rw_duty[0], 1.0f), "clamped positive -> duty 1.0");

  actuator_output_rw_set(1, -5.0f);
  CHECK(s_pin_level[RW2_DIR_PIN] == true, "clamped negative -> DIR high");
  CHECK(FPEQ(s_rw_duty[1], 0.0f), "clamped negative -> duty 0.0");

  actuator_output_rw_set(2, 0.0f);
  CHECK(s_pin_level[RW3_DIR_PIN] == false, "zero -> DIR low");
  CHECK(FPEQ(s_rw_duty[2], 0.0f), "zero -> duty 0");

  actuator_output_rw_set(2, NAN);
  CHECK(s_pin_level[RW3_DIR_PIN] == false, "NaN -> DIR low (safe)");
  CHECK(FPEQ(s_rw_duty[2], 0.0f), "NaN -> duty 0 (safe)");
  printf("  PASS T-AO-04 clamping\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-05 axis bounds                                                 */
/* ------------------------------------------------------------------ */

static void test_axis_bounds(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();
  actuator_output_mode_apply(FM_NOMINAL);
  int total = 0;
  for (int i = 0; i < 3; i++)
  {
    total += s_rw_duty_calls[i];
  }
  actuator_output_rw_set(3, 0.5f);
  actuator_output_mtq_set(7, 0.5f);
  int after = 0;
  for (int i = 0; i < 3; i++)
  {
    after += s_rw_duty_calls[i];
  }
  CHECK(after == total, "out-of-range axis ignored");
  printf("  PASS T-AO-05 axis bounds\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-06 FM_NOMINAL: RW only                                         */
/* ------------------------------------------------------------------ */

static void test_nominal_rw_only(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();
  actuator_output_mode_apply(FM_NOMINAL);

  CHECK(s_pin_level[ACTUATOR_ENABLE_PIN] == true, "rail is high in NOMINAL");
  for (int i = 0; i < 3; i++)
  {
    CHECK(s_rw_enabled[i] == true, "RW slice enabled in NOMINAL");
    CHECK(s_mtq_enabled[i] == false, "MTQ slice disabled in NOMINAL");
  }

  actuator_output_rw_set(0, -0.25f);
  CHECK(s_pin_level[RW1_DIR_PIN] == true, "RW negative -> DIR high");
  CHECK(FPEQ(s_rw_duty[0], 0.75f), "RW negative -> inverted duty");
  actuator_output_rw_set(1, 0.5f);
  CHECK(s_pin_level[RW2_DIR_PIN] == false, "RW positive -> DIR low");
  CHECK(FPEQ(s_rw_duty[1], 0.5f), "RW positive -> duty c");

  int before = s_mtq_duty_calls[0];
  actuator_output_mtq_set(0, 0.5f);
  CHECK(s_mtq_duty_calls[0] == before, "MTQ command ignored in NOMINAL");
  printf("  PASS T-AO-06 NOMINAL RW mapping\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-07 FM_DIAGNOSTIC enables RW group                              */
/* ------------------------------------------------------------------ */

static void test_diagnostic_rw(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();
  actuator_output_mode_apply(FM_DIAGNOSTIC);
  for (int i = 0; i < 3; i++)
  {
    CHECK(s_rw_enabled[i] == true, "RW slice enabled in DIAGNOSTIC");
    CHECK(s_mtq_enabled[i] == false, "MTQ slice disabled in DIAGNOSTIC");
  }
  printf("  PASS T-AO-07 DIAGNOSTIC RW group\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-08 group transition zeroes previous group                      */
/* ------------------------------------------------------------------ */

static void test_mode_switch_zeroes_previous_group(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();

  actuator_output_mode_apply(FM_DETUMBLE);
  actuator_output_mtq_set(0, 0.5f);
  CHECK(FPEQ(s_mtq_duty[0], 0.5f), "MTQ duty set in DETUMBLE");

  actuator_output_mode_apply(FM_NOMINAL);
  CHECK(s_mtq_enabled[0] == false, "MTQ slice disabled on switch");
  CHECK(FPEQ(s_mtq_duty[0], 0.0f), "MTQ duty zeroed on switch");
  CHECK(s_pin_level[MTQ_X_DIR_PIN] == false, "MTQ DIR zeroed on switch");
  CHECK(FPEQ(s_rw_duty[0], 0.0f), "RW duty starts at 0");
  CHECK(s_rw_enabled[0] == true, "RW enabled on switch");
  printf("  PASS T-AO-08 mode switch zeroes previous group\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-09 SAFE / BOOT / PAYLOAD apply safe outputs                    */
/* ------------------------------------------------------------------ */

static void test_safe_modes(void)
{
  const flight_mode_t safe_modes[] = {FM_SAFE, FM_BOOT, FM_PAYLOAD};
  for (size_t m = 0; m < sizeof(safe_modes) / sizeof(safe_modes[0]); m++)
  {
    reset_mocks();
    CHECK(actuator_output_init() == 0, "init ok");
    reset_mocks();
    actuator_output_mode_apply(FM_NOMINAL);
    actuator_output_rw_set(0, 0.5f);

    actuator_output_mode_apply(safe_modes[m]);
    CHECK(s_pin_level[ACTUATOR_ENABLE_PIN] == false, "safe mode drops rail");
    for (int i = 0; i < 3; i++)
    {
      CHECK(s_rw_enabled[i] == false, "safe mode disables RW slice");
      CHECK(FPEQ(s_rw_duty[i], 0.0f), "safe mode zeroes RW duty");
      CHECK(s_mtq_enabled[i] == false, "safe mode disables MTQ slice");
      CHECK(FPEQ(s_mtq_duty[i], 0.0f), "safe mode zeroes MTQ duty");
    }
    CHECK(s_pin_level[RW1_DIR_PIN] == false, "safe mode clears RW DIR");
    CHECK(s_pin_level[MTQ_X_DIR_PIN] == false, "safe mode clears MTQ DIR");
  }
  printf("  PASS T-AO-09 safe modes\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-10 safety_outputs_apply ordering                               */
/* ------------------------------------------------------------------ */

static void test_safety_outputs_order(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();
  actuator_output_mode_apply(FM_NOMINAL);
  actuator_output_rw_set(0, 0.5f);

  reset_mocks();
  safety_outputs_apply();
  CHECK(s_enable_off_seq >= 0, "rail disable recorded");
  CHECK(s_first_pwm_zero_seq >= 0, "PWM zero recorded");
  CHECK(s_enable_off_seq < s_first_pwm_zero_seq,
        "ACTUATOR_ENABLE=0 must be written before PWM is zeroed");
  CHECK(s_pin_level[ACTUATOR_ENABLE_PIN] == false, "rail off after safety");
  printf("  PASS T-AO-10 safety ordering\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-11 non-finite infinities and MTQ axis bound                    */
/* ------------------------------------------------------------------ */

static void test_nonfinite_infinities_and_mtq_bound(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();
  actuator_output_mode_apply(FM_NOMINAL);

  actuator_output_rw_set(0, INFINITY);
  CHECK(s_pin_level[RW1_DIR_PIN] == false, "+inf -> DIR low");
  CHECK(FPEQ(s_rw_duty[0], 0.0f), "+inf -> duty 0");
  actuator_output_rw_set(1, -INFINITY);
  CHECK(s_pin_level[RW2_DIR_PIN] == false, "-inf -> DIR low");
  CHECK(FPEQ(s_rw_duty[1], 0.0f), "-inf -> duty 0");

  actuator_output_mode_apply(FM_DETUMBLE);
  int before = s_mtq_duty_calls[0];
  actuator_output_mtq_set(3, 0.5f);
  CHECK(s_mtq_duty_calls[0] == before, "MTQ axis >= 3 ignored while active");
  printf("  PASS T-AO-11 non-finite (+/-inf) and MTQ axis bound\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-12 SAFE latch blocks stale re-enable until cleared             */
/* ------------------------------------------------------------------ */

static void test_safe_latch_blocks_stale_reenable(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();
  actuator_output_mode_apply(FM_NOMINAL);
  safety_outputs_apply();

  reset_mocks();
  actuator_output_mode_apply(FM_NOMINAL);
  CHECK(s_pin_write_calls[ACTUATOR_ENABLE_PIN] == 0, "no enable write while SAFE latched");
  CHECK(s_pin_level[ACTUATOR_ENABLE_PIN] == false, "rail stays low while latched");
  CHECK(s_rw_enable_calls[0] == 0, "no RW enable while latched");
  CHECK(s_rw_duty_calls[0] == 0, "no RW duty written while latched");

  actuator_output_clear_safe_latch();
  actuator_output_mode_apply(FM_NOMINAL);
  CHECK(s_pin_level[ACTUATOR_ENABLE_PIN] == true, "rail enabled after latch cleared");
  CHECK(s_rw_enabled[0] == true, "RW enabled after latch cleared");
  printf("  PASS T-AO-12 SAFE latch blocks stale re-enable\n");
}

/* ------------------------------------------------------------------ */
/* T-AO-13 bench override (RW_TEST)                                    */
/* ------------------------------------------------------------------ */

static void test_rw_bench_override(void)
{
  reset_mocks();
  CHECK(actuator_output_init() == 0, "init ok");
  reset_mocks();

  /* Not active before the mode enables the RW group. */
  CHECK(!actuator_output_rw_bench_set(0, 0.5f), "bench_set refused while inactive");
  CHECK(s_rw_duty_calls[0] == 0, "no PWM write while inactive");

  actuator_output_mode_apply(FM_DIAGNOSTIC);
  reset_mocks();

  CHECK(actuator_output_rw_bench_set(0, 0.25f), "bench_set accepted in DIAGNOSTIC");
  CHECK(s_pin_level[RW1_DIR_PIN] == false, "bench +cmd -> DIR low");
  CHECK(FPEQ(s_rw_duty[0], 0.25f), "bench +cmd -> duty = cmd");

  /* First bench command claims all axes: controller writes are suppressed on
   * every axis and the untouched axes are held at zero. */
  int before = s_rw_duty_calls[0];
  actuator_output_rw_set(0, 0.9f);
  CHECK(s_rw_duty_calls[0] == before, "controller write ignored on bench axis");
  CHECK(FPEQ(s_rw_duty[0], 0.25f), "bench duty retained");
  actuator_output_rw_set(1, 0.5f);
  CHECK(FPEQ(s_rw_duty[1], 0.0f), "untouched axis claimed at zero");
  CHECK(FPEQ(s_rw_duty[2], 0.0f), "third axis claimed at zero");

  /* Negative bench command maps like the controller convention. */
  CHECK(actuator_output_rw_bench_set(2, -0.25f), "bench_set negative accepted");
  CHECK(s_pin_level[RW3_DIR_PIN] == true, "bench -cmd -> DIR high");
  CHECK(FPEQ(s_rw_duty[2], 0.75f), "bench -cmd -> duty = 1-|c|");

  /* Stop zeroes the overridden axes and holds them latched at zero: the
   * controller must not resume driving until the RW group is disabled. */
  actuator_output_rw_bench_stop();
  CHECK(s_pin_level[RW1_DIR_PIN] == false, "stop -> DIR low");
  CHECK(FPEQ(s_rw_duty[0], 0.0f), "stop -> duty 0");
  CHECK(s_pin_level[RW3_DIR_PIN] == false, "stop -> DIR2 low");
  CHECK(FPEQ(s_rw_duty[2], 0.0f), "stop -> duty2 0");
  actuator_output_rw_set(0, 0.6f);
  CHECK(FPEQ(s_rw_duty[0], 0.0f), "controller stays suppressed after stop");
  actuator_output_rw_set(2, 0.6f);
  CHECK(FPEQ(s_rw_duty[2], 0.0f), "controller stays suppressed on axis 3 after stop");

  /* Leaving the RW mode clears a live override. */
  CHECK(actuator_output_rw_bench_set(0, 0.4f), "bench_set again");
  actuator_output_mode_apply(FM_DETUMBLE);
  reset_mocks();
  actuator_output_mode_apply(FM_DIAGNOSTIC);
  actuator_output_rw_set(0, 0.3f);
  CHECK(FPEQ(s_rw_duty[0], 0.3f), "override cleared when group disabled");

  /* SAFE clears a live override too. */
  CHECK(actuator_output_rw_bench_set(0, 0.4f), "bench_set before SAFE");
  safety_outputs_apply();
  actuator_output_clear_safe_latch();
  reset_mocks();
  actuator_output_mode_apply(FM_DIAGNOSTIC);
  actuator_output_rw_set(0, 0.2f);
  CHECK(FPEQ(s_rw_duty[0], 0.2f), "override cleared by SAFE outputs");

  printf("  PASS T-AO-13 bench override\n");
}

int main(void)
{
  printf("=== Actuator output tests ===\n");
  test_init();
  test_commands_ignored_when_disabled();
  test_detumble_mtq_only();
  test_clamping();
  test_axis_bounds();
  test_nominal_rw_only();
  test_diagnostic_rw();
  test_mode_switch_zeroes_previous_group();
  test_safe_modes();
  test_safety_outputs_order();
  test_nonfinite_infinities_and_mtq_bound();
  test_safe_latch_blocks_stale_reenable();
  test_rw_bench_override();

  if (g_failures == 0)
  {
    printf("ALL ACTUATOR OUTPUT TESTS PASSED\n");
    return 0;
  }
  printf("%d ACTUATOR OUTPUT TEST(S) FAILED\n", g_failures);
  return 1;
}
