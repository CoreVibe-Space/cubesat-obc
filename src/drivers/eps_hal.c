/**
 * @file eps_hal.c
 * @brief Pico-specific EPS HAL override — battery voltage via ADC0/GPIO26
 *        with INA219 bus-voltage fallback.
 *
 * Overrides the weak eps_hal_read() in eps_monitor.c.
 *
 * Primary source: resistor divider on GPIO26 (ADC0), field-calibrated:
 *   Measured 2026-12-29 (USB powered, charger off): VBATT+ = 3.96 V,
 *   divider feed (top of R1) = 3.95 V, divider node 1.88 V on a ~1 MOhm DMM
 *   (consistent with 1.975 V unloaded), ADC raw = 2360 (1.902 V at a 3.3 V
 *   reference, 3V3 rail measured 3.33 V) -> factor = 3.96 / 1.902 = 2.08.
 *   The ADC reads ~3.7 % low against the divider node; the factor absorbs
 *   that.
 *   Earlier factors (2.12 on 2026-12-27, 2.033 on 2026-12-29) were derived
 *   from readings taken while the battery was charging or without a
 *   simultaneous battery-cell reference; always calibrate against the
 *   battery voltage and the raw/derived ADC reading in a stable state.
 *
 * Only a reading inside the 1S LiPo window (2.5–4.35 V) is trusted as a
 * cell voltage.  When the divider is absent, floating, or reading the
 * USB/boost rail (outside that window), the code falls back to the INA219
 * (0x40) system-bus voltage so a dev board without a cell still produces a
 * stable value.
 *
 * The pure conversion and selection helpers (eps_adc_raw_to_cell_voltage,
 * eps_select_battery_voltage) are compiled on host and Pico builds so the
 * formula and the ADC failure path are covered by host unit tests.
 *
 * Hardware:
 *   ADC0 / GPIO26 — battery voltage sense through the resistor divider
 *   INA219 at 0x40 — system bus voltage (battery or USB)
 *   INA219 at 0x41 — solar panel voltage
 *
 * Built only when PICO_BUILD is set (see drivers/CMakeLists.txt).
 */

#include "eps.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef PICO_BUILD
  #include "hardware/adc.h"
  #include "ina219.h"
  #include "pico_pins.h"

  #define EPS_ADC_VBATT_CHANNEL 0

static bool s_adc_configured = false;
#endif /* PICO_BUILD */

/* ADC0 battery divider conversion constants (validated 2026-12-29) */
#define EPS_DIVIDER_FACTOR 2.08f
#define EPS_ADC_VREF 3.3f
#define EPS_ADC_FULL_SCALE 4095.0f
#define EPS_CELL_MIN_V 2.5f
#define EPS_CELL_MAX_V 4.35f

float eps_adc_raw_to_cell_voltage(uint16_t raw)
{
  const float v_adc = (float)raw * EPS_ADC_VREF / EPS_ADC_FULL_SCALE;
  return v_adc * EPS_DIVIDER_FACTOR;
}

bool eps_select_battery_voltage(uint16_t adc_raw, int16_t bus_mv, float *battery_v)
{
  const float cell_v = eps_adc_raw_to_cell_voltage(adc_raw);
  const bool cell_valid = (cell_v >= EPS_CELL_MIN_V) && (cell_v <= EPS_CELL_MAX_V);
  const bool bus_valid = (bus_mv > 0);
  bool have_reading = bus_valid;

  if (battery_v != NULL)
  {
    if (cell_valid)
    {
      *battery_v = cell_v;
      have_reading = true;
    }
    else
    {
      *battery_v = bus_valid ? ((float)bus_mv / 1000.0f) : cell_v;
    }
  }

  return have_reading;
}

#ifdef PICO_BUILD
/**
 * @brief Read a raw sample from ADC0 (GPIO26).
 *
 * Configures the pin for ADC once (disabling the digital pull-down that
 * would load the divider).
 */
static uint16_t eps_read_adc_raw(void)
{
  if (!s_adc_configured)
  {
    adc_init();
    adc_gpio_init(ADC_VBATT_PIN);
    s_adc_configured = true;
  }
  adc_select_input(EPS_ADC_VBATT_CHANNEL);
  return adc_read();
}
#endif /* PICO_BUILD */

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
    have_reading = eps_select_battery_voltage(eps_read_adc_raw(), bus_mv, vbatt);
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
