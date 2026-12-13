// stadia-s3-bridge — ESP-IDF entry point.
//
// M3: one XInput (Xbox 360) player driven by a test pattern, plus the CDC log port. Opening the log
// port at 1200 baud reboots into ROM download mode for button-free re-flashing (download_mode.c).

#include <inttypes.h>
#include <math.h>

#include "download_mode.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_console.h"
#include "tinyusb_default_config.h"
#include "usb_desc.h"
#include "xinput.h"

static const char *TAG = "bridge";

#define LED_GPIO GPIO_NUM_21   // XIAO ESP32S3 user LED, active low

static TaskHandle_t s_main_task;

// Runs on the TinyUSB task: only signal the main task, which tears USB down outside TinyUSB.
static void on_line_coding(int itf, cdcacm_event_t *event)
{
    (void)itf;
    if (event->line_coding_changed_data.p_line_coding->bit_rate == 1200) {
        xTaskNotifyGive(s_main_task);
    }
}

static void on_rumble(uint8_t player, uint8_t left, uint8_t right)
{
    ESP_LOGI(TAG, "player %u rumble: left %u right %u", player + 1, left, right);
    gpio_set_level(LED_GPIO, (left || right) ? 0 : 1);
}

static void on_led(uint8_t player, uint8_t pattern)
{
    ESP_LOGI(TAG, "player %u LED pattern %u", player + 1, pattern);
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
    xinput_set_callbacks(on_rumble, on_led);

    tinyusb_config_t usb_cfg = TINYUSB_DEFAULT_CONFIG();
    usb_desc_fill(&usb_cfg.descriptor);
    ESP_ERROR_CHECK(tinyusb_driver_install(&usb_cfg));

    const tinyusb_config_cdcacm_t acm_cfg = {
        .cdc_port = TINYUSB_CDC_ACM_0,
        .callback_line_coding_changed = on_line_coding,
    };
    ESP_ERROR_CHECK(tinyusb_cdcacm_init(&acm_cfg));
    ESP_ERROR_CHECK(tinyusb_console_init(TINYUSB_CDC_ACM_0));
}

// Test pattern: left stick circles once per 2 s, right stick the other way, triggers ramp in
// opposite directions, A toggles every second, the d-pad steps through its four directions.
static void test_pattern(uint32_t ms, xinput_gamepad_t *pad)
{
    const float a = (float)(ms % 2000) / 2000.0f * 2.0f * (float)M_PI;
    pad->lx = (int16_t)(cosf(a) * 32767.0f);
    pad->ly = (int16_t)(sinf(a) * 32767.0f);
    pad->rx = (int16_t)(cosf(-a) * 32767.0f);
    pad->ry = (int16_t)(sinf(-a) * 32767.0f);
    const uint8_t ramp = (uint8_t)((ms % 1000) * 255 / 999);
    pad->left_trigger = ramp;
    pad->right_trigger = 255 - ramp;
    static const uint16_t dpad[4] = {XINPUT_DPAD_UP, XINPUT_DPAD_RIGHT, XINPUT_DPAD_DOWN, XINPUT_DPAD_LEFT};
    pad->buttons = dpad[(ms / 500) % 4] | (((ms / 1000) % 2) ? XINPUT_A : 0);
}

void app_main(void)
{
    s_main_task = xTaskGetCurrentTaskHandle();
    gpio_set_direction(LED_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(LED_GPIO, 1);
    usb_start();

    ESP_LOGI(TAG, "stadia-s3-bridge M3 (XInput test pattern), reset reason: %s",
             reset_reason_name(esp_reset_reason()));

    uint32_t sent = 0, last_log_ms = 0;
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(4))) {
            download_mode_reboot();
        }
        const uint32_t ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        xinput_gamepad_t pad;
        test_pattern(ms, &pad);
        if (xinput_send(0, &pad)) {
            sent++;
        }
        if (ms - last_log_ms >= 5000) {
            last_log_ms = ms;
            ESP_LOGI(TAG, "player 1 %s, %" PRIu32 " reports sent", xinput_ready(0) ? "ready" : "not configured", sent);
        }
    }
}
