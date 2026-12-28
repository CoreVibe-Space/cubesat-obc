/**
 * @file pin_hal.c
 * @brief GPIO output HAL implementation for the actuator output layer.
 *
 * RP2040/RP2350: hardware/gpio (register writes only — ISR-safe).
 * Host builds: no-op stubs (tests override pin_hal_* with strong symbols).
 */

#include "pin_hal.h"

#ifdef PICO_BUILD
  #include "hardware/gpio.h"

void pin_hal_init_output(uint8_t pin, bool initial_level)
{
  gpio_init(pin);
  gpio_set_dir(pin, GPIO_OUT);
  gpio_put(pin, initial_level);
}

void pin_hal_write(uint8_t pin, bool level)
{
  gpio_put(pin, level);
}

#else

void pin_hal_init_output(uint8_t pin, bool initial_level)
{
  (void)pin;
  (void)initial_level;
}

void pin_hal_write(uint8_t pin, bool level)
{
  (void)pin;
  (void)level;
}

#endif
