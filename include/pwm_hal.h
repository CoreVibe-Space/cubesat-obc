/**
 * @file pwm_hal.h
 * @brief PWM Hardware Abstraction Layer for reaction wheels and magnetorquers.
 *
 * Provides a platform-independent PWM interface using the Pico SDK hardware_pwm
 * API at PWM_HZ for motor control (2 kHz bench setting for the L298N
 * H-bridge; L298N practical range is about 1-5 kHz).
 *
 * Platform implementations:
 *   Host / unit-test  : stub implementations (no-ops)
 *   RP2040/RP2350 Pico : src/actuators/pwm_hal.c (hardware_pwm)
 *
 * Pin mapping (from pico_pins.h, Option A):
 *   Reaction Wheels: GPIO10 (RW1_PWM), GPIO11 (RW2_PWM), GPIO12 (RW3_PWM)
 *   Magnetorquers:  GPIO22 (MTQ_X_PWM), GPIO15 (MTQ_Y_PWM), GPIO17 (MTQ_Z_PWM)
 */

#ifndef PWM_HAL_H
#define PWM_HAL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define PWM_HZ 2000

  int pwm_hal_rw_init(void);

  void pwm_hal_rw_set_duty(uint8_t axis, float duty_cycle);

  void pwm_hal_rw_enable(uint8_t axis, bool enable);

  int pwm_hal_mtq_init(void);

  void pwm_hal_mtq_set_duty(uint8_t axis, float duty_cycle);

  void pwm_hal_mtq_enable(uint8_t axis, bool enable);

#ifdef __cplusplus
}
#endif

#endif /* PWM_HAL_H */
