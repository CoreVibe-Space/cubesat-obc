/**
 * @file test_eps_hal.c
 * @brief Unit tests for eps_hal.c — host fallback and ADC0 conversion helpers.
 *
 * Host fallback: eps_hal_read() returns fixed values (4.2 V, 0 A, 25 °C) on
 * host builds.  This test is compiled WITHOUT a strong-symbol override so it
 * exercises the real eps_hal_read() from eps_hal.c, and it also exercises
 * the portable ADC0 conversion / selection helpers used by the Pico path.
 *
 * Must NOT be linked against eps_lib (which contains eps_monitor.c's weak
 * eps_hal_read) or test_eps_monitor (which provides a strong override).
 * Instead, compile eps_hal.c directly.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "eps.h"

#ifdef PICO_BUILD
  #include "unity.h"
#else
  #include "host/unity.h"
#endif

void setUp(void) {}
void tearDown(void) {}

/* ------------------------------------------------------------------ */
/* Host fallback of eps_hal_read()                                     */
/* ------------------------------------------------------------------ */

void test_eps_hal_read_returns_expected_values(void)
{
  float vbatt = 0.0f;
  float ibatt = 0.0f;
  float temp  = 0.0f;

  bool ok = eps_hal_read(&vbatt, &ibatt, &temp);
  TEST_ASSERT_TRUE(ok);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 4.2f, vbatt);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, ibatt);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 25.0f, temp);
}

void test_eps_hal_read_null_vbatt(void)
{
  float ibatt = 0.0f;
  float temp  = 25.0f;
  bool ok = eps_hal_read(NULL, &ibatt, &temp);
  TEST_ASSERT_TRUE(ok);
}

void test_eps_hal_read_null_ibatt(void)
{
  float vbatt = 0.0f;
  float temp  = 0.0f;
  bool ok = eps_hal_read(&vbatt, NULL, &temp);
  TEST_ASSERT_TRUE(ok);
}

void test_eps_hal_read_null_temp(void)
{
  float vbatt = 0.0f;
  float ibatt = 0.0f;
  bool ok = eps_hal_read(&vbatt, &ibatt, NULL);
  TEST_ASSERT_TRUE(ok);
}

void test_eps_hal_read_all_null(void)
{
  bool ok = eps_hal_read(NULL, NULL, NULL);
  TEST_ASSERT_TRUE(ok);
}

/* ------------------------------------------------------------------ */
/* ADC0 conversion formula: Vbatt = raw * 3300 / 4095 * 2.08           */
/* ------------------------------------------------------------------ */

void test_adc_raw_to_cell_voltage_endpoints(void)
{
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, eps_adc_raw_to_cell_voltage(0));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 3.3f * 2.08f, eps_adc_raw_to_cell_voltage(4095));
}

void test_adc_raw_to_cell_voltage_nominal_points(void)
{
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 3.0f, eps_adc_raw_to_cell_voltage(1790));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 3.96f, eps_adc_raw_to_cell_voltage(2362));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 4.2f, eps_adc_raw_to_cell_voltage(2506));
}

/* ------------------------------------------------------------------ */
/* Selection between ADC0 cell voltage and INA219 bus fallback         */
/* ------------------------------------------------------------------ */

void test_select_battery_voltage_uses_valid_adc(void)
{
  float v = 0.0f;
  TEST_ASSERT_TRUE(eps_select_battery_voltage(2362, 4900, &v));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 3.96f, v);
}

void test_select_battery_voltage_uses_valid_adc_without_bus(void)
{
  float v = 0.0f;
  TEST_ASSERT_TRUE(eps_select_battery_voltage(2362, 0, &v));
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 3.96f, v);
}

void test_select_battery_voltage_falls_back_when_adc_below_window(void)
{
  float v = 0.0f;
  TEST_ASSERT_TRUE(eps_select_battery_voltage(1486, 4900, &v));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.9f, v);
}

void test_select_battery_voltage_falls_back_when_adc_above_window(void)
{
  float v = 0.0f;
  TEST_ASSERT_TRUE(eps_select_battery_voltage(2601, 4900, &v));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.9f, v);
}

void test_select_battery_voltage_window_edges(void)
{
  float v = 0.0f;

  /* 1492 raw ≈ 2.501 V and 2595 raw ≈ 4.350 V are inside the 1S window */
  TEST_ASSERT_TRUE(eps_select_battery_voltage(1492, 4900, &v));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.50088f, v);
  TEST_ASSERT_TRUE(eps_select_battery_voltage(2595, 4900, &v));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.34971f, v);

  /* 1491 raw ≈ 2.499 V and 2596 raw ≈ 4.351 V are outside → bus fallback */
  TEST_ASSERT_TRUE(eps_select_battery_voltage(1491, 4900, &v));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.9f, v);
  TEST_ASSERT_TRUE(eps_select_battery_voltage(2596, 4900, &v));
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.9f, v);
}

void test_select_battery_voltage_failure_when_both_invalid(void)
{
  float v = 0.0f;

  /* ADC below window and no INA219 reading → failure, out-of-range value */
  TEST_ASSERT_FALSE(eps_select_battery_voltage(1486, 0, &v));
  TEST_ASSERT_TRUE(v < 2.5f);

  /* ADC above window and no INA219 reading → failure, out-of-range value */
  TEST_ASSERT_FALSE(eps_select_battery_voltage(2601, 0, &v));
  TEST_ASSERT_TRUE(v > 4.35f);
}

void test_select_battery_voltage_null_output(void)
{
  TEST_ASSERT_TRUE(eps_select_battery_voltage(2362, 4900, NULL));
  TEST_ASSERT_FALSE(eps_select_battery_voltage(2362, 0, NULL));
}

int main(void)
{
  UNITY_BEGIN();
  RUN_TEST(test_eps_hal_read_returns_expected_values);
  RUN_TEST(test_eps_hal_read_null_vbatt);
  RUN_TEST(test_eps_hal_read_null_ibatt);
  RUN_TEST(test_eps_hal_read_null_temp);
  RUN_TEST(test_eps_hal_read_all_null);
  RUN_TEST(test_adc_raw_to_cell_voltage_endpoints);
  RUN_TEST(test_adc_raw_to_cell_voltage_nominal_points);
  RUN_TEST(test_select_battery_voltage_uses_valid_adc);
  RUN_TEST(test_select_battery_voltage_uses_valid_adc_without_bus);
  RUN_TEST(test_select_battery_voltage_falls_back_when_adc_below_window);
  RUN_TEST(test_select_battery_voltage_falls_back_when_adc_above_window);
  RUN_TEST(test_select_battery_voltage_window_edges);
  RUN_TEST(test_select_battery_voltage_failure_when_both_invalid);
  RUN_TEST(test_select_battery_voltage_null_output);
  return UNITY_END();
}
