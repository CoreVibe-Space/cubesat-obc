/**
 * @file pico_usart.c
 * @brief libcsp UART driver implementation for Raspberry Pi Pico (RP2350)
 */

#include "FreeRTOS.h"
#include "hardware/irq.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"
#include "uart_rx_demux.h"

#include <csp/csp_debug.h>
#include <csp/drivers/usart.h>
#include <string.h>

#define UART_RX_TASK_STACK_SIZE 1024
#define UART_RX_TASK_PRIORITY (configMAX_PRIORITIES - 1)
#define UART1_TEXT_QUEUE_DEPTH 4u

typedef struct
{
  uart_inst_t *uart_inst;
  csp_usart_callback_t rx_callback;
  void *user_data;
  SemaphoreHandle_t lock;
  TaskHandle_t rx_task_handle;
  QueueHandle_t text_queue;
  uart_rx_demux_t demux;
} pico_usart_driver_t;

static pico_usart_driver_t driver_instance;

// Forward declaration of the RX task and demux callbacks
static void uart_rx_task(void *pvParameters);
static void pico_uart_text_line_handler(const char *line, void *ctx);
static void pico_uart_kiss_byte_handler(uint8_t byte, void *ctx);

int csp_usart_open(const csp_usart_conf_t *conf, csp_usart_callback_t rx_callback, void *user_data,
                   csp_usart_fd_t *fd)
{

  // For simplicity, we assume UART1 is used if requested via device "uart1"
  if (strcmp(conf->device, "uart0") == 0)
  {
    driver_instance.uart_inst = uart0;
  }
  else
  {
    driver_instance.uart_inst = uart1;
  }

  driver_instance.rx_callback = rx_callback;
  driver_instance.user_data = user_data;

  // Initialize UART
  uart_init(driver_instance.uart_inst, conf->baudrate);

  // Hardcoded pins for now (Task 3.2 strategy)
  if (driver_instance.uart_inst == uart1)
  {
    gpio_set_function(8, GPIO_FUNC_UART);
    gpio_set_function(9, GPIO_FUNC_UART);
  }
  else
  {
    gpio_set_function(0, GPIO_FUNC_UART);
    gpio_set_function(1, GPIO_FUNC_UART);
  }

  uart_set_hw_flow(driver_instance.uart_inst, false, false);
  uart_set_format(driver_instance.uart_inst, conf->databits, conf->stopbits, conf->paritysetting);
  uart_set_fifo_enabled(driver_instance.uart_inst, true);

  // Create mutex for thread-safe writes
  driver_instance.lock = xSemaphoreCreateMutex();
  if (driver_instance.lock == NULL)
  {
    return CSP_ERR_NOMEM;
  }

  // Single UART1 RX owner (issue #71): demux KISS/CSP frames from legacy
  // text lines; text lines are queued for CommandTask via uart1_text_pop().
  driver_instance.text_queue = xQueueCreate(UART1_TEXT_QUEUE_DEPTH, UART_RX_DEMUX_LINE_MAX);
  if (driver_instance.text_queue == NULL)
  {
    return CSP_ERR_NOMEM;
  }
  uart_rx_demux_init(&driver_instance.demux, pico_uart_text_line_handler, &driver_instance,
                     pico_uart_kiss_byte_handler, &driver_instance);
  if (xTaskCreate(uart_rx_task, "UART_RX", UART_RX_TASK_STACK_SIZE, &driver_instance,
                  UART_RX_TASK_PRIORITY, &driver_instance.rx_task_handle) != pdPASS)
  {
    return CSP_ERR_NOMEM;
  }

  if (fd)
  {
    // Return a dummy FD or the pointer to our driver instance
    *fd = 1;
  }

  return CSP_ERR_NONE;
}

int csp_usart_write(csp_usart_fd_t fd, const void *data, size_t data_length)
{
  (void)fd;
  const uint8_t *buf = (const uint8_t *)data;

  if (driver_instance.uart_inst == NULL)
  {
    return -1;
  }

  for (size_t i = 0; i < data_length; i++)
  {
    uart_putc_raw(driver_instance.uart_inst, buf[i]);
  }

  return (int)data_length;
}

void csp_usart_lock(void *driver_data)
{
  (void)driver_data;
  if (driver_instance.lock)
  {
    xSemaphoreTake(driver_instance.lock, portMAX_DELAY);
  }
}

void csp_usart_unlock(void *driver_data)
{
  (void)driver_data;
  if (driver_instance.lock)
  {
    xSemaphoreGive(driver_instance.lock);
  }
}

/**
 * @brief Thread-safe wrapper for uart_puts to UART1
 * Protects against concurrent writes from telemetry and commands
 */
void uart1_puts_safe(const char *str)
{
  if (driver_instance.lock)
  {
    xSemaphoreTake(driver_instance.lock, portMAX_DELAY);
  }

  uart_puts(uart1, str);

  if (driver_instance.lock)
  {
    xSemaphoreGive(driver_instance.lock);
  }
}

/**
 * @brief Acquire UART1 lock for atomic multi-write operations
 * Use with uart1_write_unsafe() and uart1_release_lock()
 */
void uart1_acquire_lock(void)
{
  if (driver_instance.lock)
  {
    xSemaphoreTake(driver_instance.lock, portMAX_DELAY);
  }
}

/**
 * @brief Release UART1 lock
 */
void uart1_release_lock(void)
{
  if (driver_instance.lock)
  {
    xSemaphoreGive(driver_instance.lock);
  }
}

/**
 * @brief Write to UART1 WITHOUT acquiring lock (use within uart1_acquire_lock/uart1_release_lock)
 */
void uart1_write_unsafe(const char *str)
{
  uart_puts(uart1, str);
}

/**
 * @brief Write raw bytes to UART1 with lock protection (binary-safe)
 */
void uart1_write_buf(const uint8_t *data, size_t len)
{
  if (driver_instance.lock)
  {
    xSemaphoreTake(driver_instance.lock, portMAX_DELAY);
  }
  uart_write_blocking(uart1, data, len);
  if (driver_instance.lock)
  {
    xSemaphoreGive(driver_instance.lock);
  }
}

/**
 * @brief Queue one complete text line for CommandTask (RX task context).
 * Drops the line if the queue is full; never blocks the RX path.
 */
static void pico_uart_text_line_handler(const char *line, void *ctx)
{
  pico_usart_driver_t *drv = (pico_usart_driver_t *)ctx;
  if ((drv->text_queue != NULL) && (line != NULL))
  {
    (void)xQueueSend(drv->text_queue, line, 0);
  }
}

/**
 * @brief Forward one KISS byte to the libcsp KISS decoder (RX task context).
 */
static void pico_uart_kiss_byte_handler(uint8_t byte, void *ctx)
{
  pico_usart_driver_t *drv = (pico_usart_driver_t *)ctx;
  if (drv->rx_callback != NULL)
  {
    drv->rx_callback(drv->user_data, &byte, 1u, NULL);
  }
}

bool uart1_text_pop(char *out, size_t out_len)
{
  if ((out == NULL) || (out_len == 0u) || (driver_instance.text_queue == NULL))
  {
    return false;
  }

  char line[UART_RX_DEMUX_LINE_MAX];
  if (xQueueReceive(driver_instance.text_queue, line, 0) != pdTRUE)
  {
    return false;
  }
  line[UART_RX_DEMUX_LINE_MAX - 1u] = '\0';

  size_t len = strlen(line);
  if (len >= out_len)
  {
    len = out_len - 1u;
  }
  (void)memcpy(out, line, len);
  out[len] = '\0';
  return true;
}

static void uart_rx_task(void *pvParameters)
{
  pico_usart_driver_t *drv = (pico_usart_driver_t *)pvParameters;

  while (1)
  {
    bool processed = false;
    while (uart_is_readable(drv->uart_inst))
    {
      const uint8_t byte = (uint8_t)uart_getc(drv->uart_inst);
      uart_rx_demux_feed(&drv->demux, byte);
      processed = true;
    }
    if (!processed)
    {
      // Minimal sleep to avoid pegging CPU if no interrupts used
      vTaskDelay(1);
    }
  }
}
