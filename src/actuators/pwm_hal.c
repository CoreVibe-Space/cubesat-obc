#include "pwm_hal.h"

#include "pico_pins.h"

#ifdef PICO_BUILD
  #include "hardware/clocks.h"
  #include "hardware/gpio.h"
  #include "hardware/pwm.h"

  #define PWM_WRAP 65535u

/* Program a pin as PWM at PWM_HZ with 0 % duty.
 * f_pwm = clk_sys / (clkdiv * (PWM_WRAP + 1)), so derive clkdiv from clk_sys
 * to keep the period correct for any PWM_HZ / system clock. */
static void pwm_init_pin(uint pin)
{
  gpio_set_function(pin, GPIO_FUNC_PWM);

  uint slice_num = pwm_gpio_to_slice_num(pin);
  pwm_config cfg = pwm_get_default_config();
  float clkdiv = (float)((double)clock_get_hz(clk_sys) / ((double)PWM_HZ * (PWM_WRAP + 1u)));
  pwm_config_set_clkdiv(&cfg, clkdiv);
  pwm_config_set_wrap(&cfg, PWM_WRAP);
  pwm_init(slice_num, &cfg, true);

  pwm_set_gpio_level(pin, 0);
}

static uint16_t rw_duty[3] = {0, 0, 0};
static uint16_t mtq_duty[3] = {0, 0, 0};

static const uint rw_pins[3] = {
    RW1_PWM_PIN,
    RW2_PWM_PIN,
    RW3_PWM_PIN,
};

static const uint mtq_pins[3] = {
    MTQ_X_PWM_PIN,
    MTQ_Y_PWM_PIN,
    MTQ_Z_PWM_PIN,
};

int pwm_hal_rw_init(void)
{
  for (uint8_t i = 0; i < 3; i++)
  {
    pwm_init_pin(rw_pins[i]);
  }
  return 0;
}

void pwm_hal_rw_set_duty(uint8_t axis, float duty_cycle)
{
  if (axis >= 3)
  {
    return;
  }
  if (duty_cycle < 0.0f)
  {
    duty_cycle = 0.0f;
  }
  else if (duty_cycle > 1.0f)
  {
    duty_cycle = 1.0f;
  }
  uint16_t level = (uint16_t)(duty_cycle * PWM_WRAP);
  rw_duty[axis] = level;
  pwm_set_gpio_level(rw_pins[axis], level);
}

void pwm_hal_rw_enable(uint8_t axis, bool enable)
{
  if (axis >= 3)
  {
    return;
  }
  uint slice_num = pwm_gpio_to_slice_num(rw_pins[axis]);
  pwm_set_enabled(slice_num, enable);
  if (!enable)
  {
    pwm_set_gpio_level(rw_pins[axis], 0);
  }
  else
  {
    pwm_set_gpio_level(rw_pins[axis], rw_duty[axis]);
  }
}

int pwm_hal_mtq_init(void)
{
  for (uint8_t i = 0; i < 3; i++)
  {
    pwm_init_pin(mtq_pins[i]);
  }
  return 0;
}

void pwm_hal_mtq_set_duty(uint8_t axis, float duty_cycle)
{
  if (axis >= 3)
  {
    return;
  }
  if (duty_cycle < 0.0f)
  {
    duty_cycle = 0.0f;
  }
  else if (duty_cycle > 1.0f)
  {
    duty_cycle = 1.0f;
  }
  uint16_t level = (uint16_t)(duty_cycle * PWM_WRAP);
  mtq_duty[axis] = level;
  pwm_set_gpio_level(mtq_pins[axis], level);
}

void pwm_hal_mtq_enable(uint8_t axis, bool enable)
{
  if (axis >= 3)
  {
    return;
  }
  uint slice_num = pwm_gpio_to_slice_num(mtq_pins[axis]);
  pwm_set_enabled(slice_num, enable);
  if (!enable)
  {
    pwm_set_gpio_level(mtq_pins[axis], 0);
  }
  else
  {
    pwm_set_gpio_level(mtq_pins[axis], mtq_duty[axis]);
  }
}

#else

int pwm_hal_rw_init(void)
{
  return 0;
}

void pwm_hal_rw_set_duty(uint8_t axis, float duty_cycle)
{
  (void)axis;
  (void)duty_cycle;
}

void pwm_hal_rw_enable(uint8_t axis, bool enable)
{
  (void)axis;
  (void)enable;
}

int pwm_hal_mtq_init(void)
{
  return 0;
}

void pwm_hal_mtq_set_duty(uint8_t axis, float duty_cycle)
{
  (void)axis;
  (void)duty_cycle;
}

void pwm_hal_mtq_enable(uint8_t axis, bool enable)
{
  (void)axis;
  (void)enable;
}

#endif
