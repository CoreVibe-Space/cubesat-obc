/**
 * @file pico_pins.h
 * @brief Pico 2W GPIO pin definitions — approved Option A map.
 *
 * Approved pin map (docs/project/BASELINE_STATUS.md §4.2, Option A).
 * GPIO0–GPIO22, GPIO26–GPIO28 are assigned; GPIO23/24 are CYW43 wireless
 * pins, GPIO25 is the onboard LED.
 *
 * Active assignment:
 *   GPIO0/1   UART0 TX/RX        GPS NEO-6M/7M
 *   GPIO2     MTQ_X_DIR          DRV8833 IN2 (X)
 *   GPIO3     MTQ_Y_DIR          DRV8833 IN2 (Y)
 *   GPIO4/5   I2C0 SDA/SCL       MPU-6050 / QMC5883L housekeeping bus
 *   GPIO6     RW1_DIR            TB6612 AIN2 (RW1)
 *   GPIO7     SPI0 CS            W25Q64 flash
 *   GPIO8/9   UART1 TX/RX        HC-12 radio
 *   GPIO10    RW1_PWM            TB6612 AIN1 (RW1)
 *   GPIO11    RW2_PWM            TB6612 AIN1 (RW2)
 *   GPIO12    RW3_PWM            TB6612 AIN1 (RW3)
 *   GPIO13    ACTUATOR_ENABLE    driver enable / 5 V load switch (active high)
 *   GPIO14    MTQ_Z_DIR          DRV8833 IN2 (Z)
 *   GPIO15    MTQ_Y_PWM          DRV8833 IN1 (Y)
 *   GPIO16    SPI0 MISO
 *   GPIO17    MTQ_Z_PWM          DRV8833 IN1 (Z)
 *   GPIO18    SPI0 SCK
 *   GPIO19    SPI0 MOSI
 *   GPIO20    RW2_DIR            TB6612 AIN2 (RW2)
 *   GPIO21    RW3_DIR            TB6612 AIN2 (RW3)
 *   GPIO22    MTQ_X_PWM          DRV8833 IN1 (X)
 *   GPIO26    ADC0               battery divider (100k/100k + 100nF)
 *   GPIO27    ADC1               sun sensor X
 *   GPIO28    ADC2               sun sensor Y
 *
 * Descoped pins (camera, radiation, RM3100, payload rail, external watchdog,
 * GPS PPS, ADC temperature) are no longer part of the active map; the
 * historical values used by the descoped legacy drivers live in
 * `config/pico_pins_legacy.h` and must never be used by active code.
 */

#ifndef PICO_PINS_H
#define PICO_PINS_H

/* ======================================================================
 * I2C — Housekeeping sensor bus (MPU-6050 / QMC5883L)
 * ====================================================================== */

#define I2C0_PORT i2c0
#define I2C0_SDA_PIN 4
#define I2C0_SCL_PIN 5
#define I2C0_SPEED_HZ 400000

/** MPU6050 — standard address (AD0 = GND) */
#define MPU6050_I2C_ADDR 0x68
#define MPU6050_I2C_PORT I2C0_PORT

/* ======================================================================
 * SPI0 — W25Q64 flash
 * ====================================================================== */

#define SPI0_PORT spi0
#define SPI0_MISO_PIN 16 /**< DO NOT CHANGE — valid SPI0 RX on RP2350 */
#define SPI0_SCK_PIN 18
#define SPI0_MOSI_PIN 19
#define SPI0_BAUD_RATE_INIT 1000000  /* 1 MHz  */
#define SPI0_BAUD_RATE_FAST 10000000 /* 10 MHz */

/** Active chip select (active low, GPIO-controlled) */
#define SPI_CS_FLASH_PIN 7 /**< W25Q64 flash chip select */

/* ======================================================================
 * UART
 * ====================================================================== */

/** UART0 — GPS NEO-6M / NEO-7M receiver */
#define UART0_PORT uart0
#define UART0_TX_PIN 0 /**< OBC TX → GPS RX */
#define UART0_RX_PIN 1 /**< GPS TX → OBC RX */
#define UART0_BAUD_RATE 9600

/** UART1 — HC-12 TT&C radio */
#define UART1_PORT uart1
#define UART1_TX_PIN 8 /**< OBC TX → Radio RX */
#define UART1_RX_PIN 9 /**< Radio TX → OBC RX */
#define UART1_BAUD_RATE 9600

/* ======================================================================
 * ADCS actuators — Option A (BASELINE_STATUS §4.2)
 * ====================================================================== */

/** Reaction wheel PWM (TB6612 AIN1). */
#define RW1_PWM_PIN 10 /**< PWM5A */
#define RW2_PWM_PIN 11 /**< PWM5B */
#define RW3_PWM_PIN 12 /**< PWM6A */

/** Reaction wheel direction (TB6612 AIN2). */
#define RW1_DIR_PIN 6
#define RW2_DIR_PIN 20
#define RW3_DIR_PIN 21

/** Magnetorquer PWM (DRV8833 IN1). */
#define MTQ_X_PWM_PIN 22 /**< PWM3A */
#define MTQ_Y_PWM_PIN 15 /**< PWM7B */
#define MTQ_Z_PWM_PIN 17 /**< PWM0B */

/** Magnetorquer direction (DRV8833 IN2). */
#define MTQ_X_DIR_PIN 2
#define MTQ_Y_DIR_PIN 3
#define MTQ_Z_DIR_PIN 14

/** Active-high enable for the actuator 5 V rail / driver STBY / nSLEEP. */
#define ACTUATOR_ENABLE_PIN 13

/* ======================================================================
 * ADC / analog inputs
 * ====================================================================== */

#define ADC_VBATT_PIN 26 /**< ADC0 — battery voltage divider */

/** Sun sensor (photodiodes for ADCS) */
#define SUN_SENSOR_X_PIN 27 /**< ADC1 — Sun sensor X axis */
#define SUN_SENSOR_Y_PIN 28 /**< ADC2 — Sun sensor Y axis */

/* ======================================================================
 * Miscellaneous
 * ====================================================================== */

#define STATUS_LED_PIN PICO_DEFAULT_LED_PIN /**< GPIO25 onboard LED */

#endif /* PICO_PINS_H */
