/**
 * @file pin_hal.h
 * @brief Minimal GPIO output HAL used by the actuator output layer.
 *
 * Platform implementations:
 *   Host / unit-test   : no-ops (overridable with strong test symbols)
 *   RP2040 / RP2350    : hardware/gpio (src/actuators/pin_hal.c)
 *
 * Both operations are ISR-safe on the Pico target (register writes only,
 * no locking).
 */

#ifndef PIN_HAL_H
#define PIN_HAL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

  /**
   * @brief Configure a GPIO as a push-pull output at a known initial level.
   *
   * Safe to call from task context during initialisation.
   */
  void pin_hal_init_output(uint8_t pin, bool initial_level);

  /**
   * @brief Drive a GPIO output level (true = high, false = low).
   *
   * ISR-safe: performs a single register write, no locking.
   */
  void pin_hal_write(uint8_t pin, bool level);

#ifdef __cplusplus
}
#endif

#endif /* PIN_HAL_H */
