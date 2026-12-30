/**
 * @file pico_pins_legacy.h
 * @brief Historical pin numbers for DESCOPED legacy drivers only.
 *
 * These GPIOs were reassigned by the approved Option A pin map
 * (docs/project/BASELINE_STATUS.md §4.2) to actuators:
 *
 *   2  -> MTQ_X_DIR        (was I2C1 SDA / camera)
 *   3  -> MTQ_Y_DIR        (was I2C1 SCL / camera)
 *   6  -> RW1_DIR          (was SPI0 CS RM3100)
 *   11 -> RW2_PWM          (was MAG_DRDY)
 *   13 -> ACTUATOR_ENABLE  (was RAD_IRQ)
 *   14 -> MTQ_Z_DIR        (was SPI0 CS camera)
 *   20 -> RW2_DIR          (was external watchdog)
 *   21 -> RW3_DIR          (was PAYLOAD_ENABLE)
 *   27 -> SUN_SENSOR_X     (was ADC_TEMP)
 *   28 -> SUN_SENSOR_Y     (was RAD_SIGNAL)
 *
 * The descoped drivers (camera, RM3100, radiation, payload rail) are kept
 * for compilation only; they MUST NOT be started in the active baseline.
 */

#ifndef PICO_PINS_LEGACY_H
#define PICO_PINS_LEGACY_H

/* OV2640 camera (descoped) */
#define I2C1_PORT i2c1
#define I2C1_SDA_PIN 2
#define I2C1_SCL_PIN 3
#define SPI_CS_CAM_PIN 14

/* RM3100 magnetometer (descoped) */
#define SPI_CS_MAG_PIN 6
#define MAG_DRDY_PIN 11

/* Radiation detector (descoped) */
#define RAD_IRQ_PIN 13
#define RAD_SIGNAL_PIN 28

/* Payload 5 V rail (descoped) */
#define PAYLOAD_ENABLE_PIN 21

/* Unused / descoped miscellaneous signals */
#define GPS_PPS_PIN 12
#define WATCHDOG_PIN 20
#define ADC_TEMP_PIN 27

#endif /* PICO_PINS_LEGACY_H */
