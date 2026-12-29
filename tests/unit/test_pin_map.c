/**
 * @file test_pin_map.c
 * @brief Guard test for the approved Option A pin map (BASELINE_STATUS §4.2).
 *
 * Verifies the active GPIO assignments and that no active pin number is
 * assigned twice. Descoped legacy pins live in pico_pins_legacy.h and are
 * intentionally not part of this check.
 */

#include "pico_pins.h"

#include <stdio.h>

/* Descoped legacy pin macros must not be defined by the active map. */
#if defined(PAYLOAD_ENABLE_PIN) || defined(GPS_PPS_PIN) || defined(ADC_TEMP_PIN) ||                \
    defined(RAD_IRQ_PIN) || defined(RAD_SIGNAL_PIN) || defined(MAG_DRDY_PIN) ||                    \
    defined(WATCHDOG_PIN) || defined(SPI_CS_CAM_PIN) || defined(SPI_CS_MAG_PIN) ||                 \
    defined(I2C1_PORT)
  #error "descoped legacy pin macros must not be defined in active pico_pins.h"
#endif

static int g_failures = 0;

/* Coverity CID 1696490: the pin macros are compile-time constants, so a direct
 * comparison is folded into a constant expression (CONSTANT_EXPRESSION_RESULT).
 * Reading both operands through volatile locals keeps the guard a runtime test. */
#define CHECK_EQ(label, got, want)                                                                 \
  do                                                                                               \
  {                                                                                                \
    volatile int _got = (int)(got);                                                                \
    volatile int _want = (int)(want);                                                              \
    if (_got != _want)                                                                             \
    {                                                                                              \
      printf("  FAIL %s: got %d, want %d\n", (label), (int)_got, (int)_want);                      \
      g_failures++;                                                                                \
    }                                                                                              \
  } while (0)

#define CHECK_UNIQUE(label, value)                                                                 \
  do                                                                                               \
  {                                                                                                \
    for (size_t i = 0; i < used; i++)                                                              \
    {                                                                                              \
      if (pins[i] == (int)(value))                                                                 \
      {                                                                                            \
        printf("  FAIL duplicate pin %d (%s)\n", (int)(value), (label));                           \
        g_failures++;                                                                              \
        break;                                                                                     \
      }                                                                                            \
    }                                                                                              \
    pins[used++] = (int)(value);                                                                   \
  } while (0)

int main(void)
{
  printf("=== Option A pin map tests ===\n");

  /* Table from BASELINE_STATUS §4.2 */
  CHECK_EQ("UART0_TX_PIN", UART0_TX_PIN, 0);
  CHECK_EQ("UART0_RX_PIN", UART0_RX_PIN, 1);
  CHECK_EQ("MTQ_X_DIR_PIN", MTQ_X_DIR_PIN, 2);
  CHECK_EQ("MTQ_Y_DIR_PIN", MTQ_Y_DIR_PIN, 3);
  CHECK_EQ("I2C0_SDA_PIN", I2C0_SDA_PIN, 4);
  CHECK_EQ("I2C0_SCL_PIN", I2C0_SCL_PIN, 5);
  CHECK_EQ("RW1_DIR_PIN", RW1_DIR_PIN, 6);
  CHECK_EQ("SPI_CS_FLASH_PIN", SPI_CS_FLASH_PIN, 7);
  CHECK_EQ("UART1_TX_PIN", UART1_TX_PIN, 8);
  CHECK_EQ("UART1_RX_PIN", UART1_RX_PIN, 9);
  CHECK_EQ("RW1_PWM_PIN", RW1_PWM_PIN, 10);
  CHECK_EQ("RW2_PWM_PIN", RW2_PWM_PIN, 11);
  CHECK_EQ("RW3_PWM_PIN", RW3_PWM_PIN, 12);
  CHECK_EQ("ACTUATOR_ENABLE_PIN", ACTUATOR_ENABLE_PIN, 13);
  CHECK_EQ("MTQ_Z_DIR_PIN", MTQ_Z_DIR_PIN, 14);
  CHECK_EQ("MTQ_Y_PWM_PIN", MTQ_Y_PWM_PIN, 15);
  CHECK_EQ("SPI0_MISO_PIN", SPI0_MISO_PIN, 16);
  CHECK_EQ("MTQ_Z_PWM_PIN", MTQ_Z_PWM_PIN, 17);
  CHECK_EQ("SPI0_SCK_PIN", SPI0_SCK_PIN, 18);
  CHECK_EQ("SPI0_MOSI_PIN", SPI0_MOSI_PIN, 19);
  CHECK_EQ("RW2_DIR_PIN", RW2_DIR_PIN, 20);
  CHECK_EQ("RW3_DIR_PIN", RW3_DIR_PIN, 21);
  CHECK_EQ("MTQ_X_PWM_PIN", MTQ_X_PWM_PIN, 22);
  CHECK_EQ("ADC_VBATT_PIN", ADC_VBATT_PIN, 26);
  CHECK_EQ("SUN_SENSOR_X_PIN", SUN_SENSOR_X_PIN, 27);
  CHECK_EQ("SUN_SENSOR_Y_PIN", SUN_SENSOR_Y_PIN, 28);

  int pins[32];
  size_t used = 0;
  CHECK_UNIQUE("UART0_TX_PIN", UART0_TX_PIN);
  CHECK_UNIQUE("UART0_RX_PIN", UART0_RX_PIN);
  CHECK_UNIQUE("MTQ_X_DIR_PIN", MTQ_X_DIR_PIN);
  CHECK_UNIQUE("MTQ_Y_DIR_PIN", MTQ_Y_DIR_PIN);
  CHECK_UNIQUE("I2C0_SDA_PIN", I2C0_SDA_PIN);
  CHECK_UNIQUE("I2C0_SCL_PIN", I2C0_SCL_PIN);
  CHECK_UNIQUE("RW1_DIR_PIN", RW1_DIR_PIN);
  CHECK_UNIQUE("SPI_CS_FLASH_PIN", SPI_CS_FLASH_PIN);
  CHECK_UNIQUE("UART1_TX_PIN", UART1_TX_PIN);
  CHECK_UNIQUE("UART1_RX_PIN", UART1_RX_PIN);
  CHECK_UNIQUE("RW1_PWM_PIN", RW1_PWM_PIN);
  CHECK_UNIQUE("RW2_PWM_PIN", RW2_PWM_PIN);
  CHECK_UNIQUE("RW3_PWM_PIN", RW3_PWM_PIN);
  CHECK_UNIQUE("ACTUATOR_ENABLE_PIN", ACTUATOR_ENABLE_PIN);
  CHECK_UNIQUE("MTQ_Z_DIR_PIN", MTQ_Z_DIR_PIN);
  CHECK_UNIQUE("MTQ_Y_PWM_PIN", MTQ_Y_PWM_PIN);
  CHECK_UNIQUE("SPI0_MISO_PIN", SPI0_MISO_PIN);
  CHECK_UNIQUE("MTQ_Z_PWM_PIN", MTQ_Z_PWM_PIN);
  CHECK_UNIQUE("SPI0_SCK_PIN", SPI0_SCK_PIN);
  CHECK_UNIQUE("SPI0_MOSI_PIN", SPI0_MOSI_PIN);
  CHECK_UNIQUE("RW2_DIR_PIN", RW2_DIR_PIN);
  CHECK_UNIQUE("RW3_DIR_PIN", RW3_DIR_PIN);
  CHECK_UNIQUE("MTQ_X_PWM_PIN", MTQ_X_PWM_PIN);
  CHECK_UNIQUE("ADC_VBATT_PIN", ADC_VBATT_PIN);
  CHECK_UNIQUE("SUN_SENSOR_X_PIN", SUN_SENSOR_X_PIN);
  CHECK_UNIQUE("SUN_SENSOR_Y_PIN", SUN_SENSOR_Y_PIN);

  if (g_failures == 0)
  {
    printf("ALL PIN MAP TESTS PASSED\n");
    return 0;
  }
  printf("%d PIN MAP TEST(S) FAILED\n", g_failures);
  return 1;
}
