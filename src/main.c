// stadia-s3-bridge — ESP-IDF entry point.
//
// M2: USB-OTG via esp_tinyusb with one CDC-ACM port. ESP_LOG output goes to that port, and opening it
// at 1200 baud reboots the board into ROM download mode so it can be re-flashed without pressing BOOT.

#include <inttypes.h>

#include "download_mode.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "tinyusb_default_config.h"

static const char *TAG = "bridge";

static TaskHandle_t s_main_task;

// Runs on the TinyUSB task: only signal the main task, which tears USB down outside TinyUSB.
static void on_line_coding(int itf, cdcacm_event_t *event)
{
    (void)itf;
    if (event->line_coding_changed_data.p_line_coding->bit_rate == 1200) {
        xTaskNotifyGive(s_main_task);
    }
}

static const char *reset_reason_name(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brown-out";
    case ESP_RST_USB: return "USB";
    default: return "other";
    }
}

static void usb_start(void)
{
    const tinyusb_config_t usb_cfg = TINYUSB_DEFAULT_CONFIG();
    ESP_ERROR_CHECK(tinyusb_driver_install(&usb_cfg));

    const tinyusb_config_cdcacm_t acm_cfg = {
        .cdc_port = TINYUSB_CDC_ACM_0,
        .callback_line_coding_changed = on_line_coding,
    };
    ESP_ERROR_CHECK(tinyusb_cdcacm_init(&acm_cfg));
    ESP_ERROR_CHECK(tinyusb_console_init(TINYUSB_CDC_ACM_0));
}

void app_main(void)
{
    s_main_task = xTaskGetCurrentTaskHandle();
    usb_start();

    ESP_LOGI(TAG, "stadia-s3-bridge M2 (ESP-IDF), reset reason: %s", reset_reason_name(esp_reset_reason()));

    for (uint32_t n = 0;; n++) {
        // Wake once a second for the heartbeat, or immediately on a 1200-baud touch.
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000))) {
            download_mode_reboot();
        }
        ESP_LOGI(TAG, "heartbeat %" PRIu32, n);
    }
}
