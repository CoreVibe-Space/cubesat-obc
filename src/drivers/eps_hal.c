/**
 * @file eps_hal.c
 * @brief Pico-specific EPS HAL override — battery voltage via ADC0/GPIO26
 *        with INA219 bus-voltage fallback.
 *
 * Overrides the weak eps_hal_read() in eps_monitor.c.
 *
 * Primary source: resistor divider on GPIO26 (ADC0), field-calibrated:
 *   Measured 2026-12-27: V_batt = 2.84 V, V_ADC = 1.34 V -> factor = 2.12
 *   (previous board calibration was 3.67; always recalibrate with a DMM
 *   reading taken at the same time as the ADC node voltage)
 *
 * Only a reading inside the 1S LiPo window (2.5–4.35 V) is trusted as a
 * cell voltage.  When the divider is absent, floating, or reading the
 * USB/boost rail (outside that window), the code falls back to the INA219
 * (0x40) system-bus voltage so a dev board without a cell still produces a
 * stable value.
 *
 * Hardware:
 *   ADC0 / GPIO26 — battery voltage sense through the resistor divider
 *   INA219 at 0x40 — system bus voltage (battery or USB)
 *   INA219 at 0x41 — solar panel voltage
 *
 * Built only when PICO_BUILD is set (see drivers/CMakeLists.txt).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef PICO_BUILD
  #include "hardware/adc.h"
  #include "ina219.h"
  #include "pico_pins.h"

  #define EPS_DIVIDER_FACTOR 2.12f
  #define EPS_ADC_VREF 3.3f
  #define EPS_ADC_FULL_SCALE 4095.0f
  #define EPS_ADC_VBATT_CHANNEL 0
  #define EPS_CELL_MIN_V 2.5f
  #define EPS_CELL_MAX_V 4.35f

static bool s_adc_configured = false;

/**
 * @brief Read the cell-side divider voltage from ADC0 (GPIO26).
 *
 * Configures the pin for ADC once (disabling the digital pull-down that
 * would load the divider) and applies the calibrated divider factor.
 */
static float eps_read_cell_voltage(void)
{
  if (!s_adc_configured)
  {
    adc_init();
    adc_gpio_init(ADC_VBATT_PIN);
    s_adc_configured = true;
  }
  adc_select_input(EPS_ADC_VBATT_CHANNEL);
  const uint16_t raw = adc_read();
  const float v_adc = (float)raw * EPS_ADC_VREF / EPS_ADC_FULL_SCALE;
  return v_adc * EPS_DIVIDER_FACTOR;
}
#endif /* PICO_BUILD */

/* Forward declaration of the weak symbol we are overriding (MISRA-C:2012
 * Rule 8.4 — non-static functions require a declaration before definition). */
bool eps_hal_read(float *vbatt, float *ibatt, float *temp);

/**
 * @brief Read battery voltage from ADC0/GPIO26 with INA219 fallback.
 *
 * A divider reading within the 1S LiPo range is used as the cell voltage;
 * any other reading falls back to the INA219 system-bus voltage.
 *
 * @param[out] vbatt  Battery voltage (V).
 * @param[out] ibatt  Battery current (A) — not implemented, set to 0.
 * @param[out] temp   Temperature (°C) — not available, set to 0.
 * @return true when a voltage reading is available, false otherwise.
 */
bool eps_hal_read(float *vbatt, float *ibatt, float *temp)
{
#ifdef PICO_BUILD
  const int16_t bus_mv = ina219_get_voltage_mv();
  bool have_reading = (bus_mv > 0);

  if (vbatt != NULL)
  {
    const float cell_v = eps_read_cell_voltage();
    if (cell_v >= EPS_CELL_MIN_V && cell_v <= EPS_CELL_MAX_V)
    {
      *vbatt = cell_v;
      have_reading = true;
    }
    else
    {
      *vbatt = (bus_mv > 0) ? ((float)bus_mv / 1000.0f) : cell_v;
    }
  }
  if (ibatt != NULL)
  {
    /* No current sense mapped in this HAL — set to 0 */
    *ibatt = 0.0f;
  }
  if (temp != NULL)
  {
    /* No EPS temperature sensor — set to 0 */
    *temp = 0.0f;
  }

  return have_reading;

#else  /* PICO_BUILD — not reached in practice, keeps MISRA-C:2012 Rule 14.4 */
  if (vbatt != NULL)
  {
    *vbatt = 4.2f;
  }
  if (ibatt != NULL)
  {
    *ibatt = 0.0f;
  }
  if (temp != NULL)
  {
    *temp = 25.0f;
  }
  return true;
#endif /* PICO_BUILD */
}
