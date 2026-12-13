// stadia-s3-bridge — ESP-IDF entry point.
//
// M4: four XInput (Xbox 360) players and a zero-endpoint debug interface (logs, reboot-to-download,
// test-pattern switch; see debug_if.h and tools/bridge.py). The players stay idle (neutral) until the
// host turns the test pattern on for them, so a plugged-in bridge doesn't disturb games.

#include <inttypes.h>
#include <math.h>
#include <string.h>

#include "debug_if.h"
#include "download_mode.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "usb_desc.h"
#include "xinput.h"

static const char *TAG = "bridge";

#define LED_GPIO GPIO_NUM_21   // XIAO ESP32S3 user LED, active low

#define NOTIFY_REBOOT_DOWNLOAD (1u << 0)

static TaskHandle_t s_main_task;
static volatile uint8_t s_pattern_mask;
static volatile uint8_t s_connected_mask;   // receiver mode: players shown as connected
static uint8_t s_rumbling_mask;

// TinyUSB task: record the command, defer real work to the main task.
static void on_debug_cmd(uint8_t request, uint16_t value)
{
    switch (request) {
    case DEBUG_REQ_REBOOT_DOWNLOAD:
        xTaskNotify(s_main_task, NOTIFY_REBOOT_DOWNLOAD, eSetBits);
        break;
    case DEBUG_REQ_PATTERN:
        s_pattern_mask = value & ((1u << XINPUT_MAX_PLAYERS) - 1);
        ESP_LOGI(TAG, "test pattern mask 0x%x", s_pattern_mask);
        break;
    case DEBUG_REQ_CONNECT:
        s_connected_mask = value & ((1u << XINPUT_MAX_PLAYERS) - 1);
        ESP_LOGI(TAG, "connected mask 0x%x", s_connected_mask);
        break;
    default:
        ESP_LOGI(TAG, "debug command 0x%02x (0x%04x) not handled in this mode", request, value);
        break;
    }
}

static void on_rumble(uint8_t player, uint8_t left, uint8_t right)
{
    ESP_LOGI(TAG, "player %u rumble: left %u right %u", player + 1, left, right);
    if (left || right) {
        s_rumbling_mask |= 1u << player;
    } else {
        s_rumbling_mask &= ~(1u << player);
    }
    gpio_set_level(LED_GPIO, s_rumbling_mask ? 0 : 1);
}

static void on_led(uint8_t player, uint8_t pattern)
{
    ESP_LOGI(TAG, "player %u LED pattern %u", player + 1, pattern);
}

static void on_power_off(uint8_t player)
{
    ESP_LOGI(TAG, "player %u: host asks to power the pad off", player + 1);
    s_connected_mask &= ~(1u << player);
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
    const xinput_callbacks_t cb = {.rumble = on_rumble, .led = on_led, .power_off = on_power_off};
    xinput_set_callbacks(&cb);
    debug_if_init(usb_desc_debug_itf(), on_debug_cmd);

    tinyusb_config_t usb_cfg = TINYUSB_DEFAULT_CONFIG();
    usb_desc_fill(&usb_cfg.descriptor);
    ESP_ERROR_CHECK(tinyusb_driver_install(&usb_cfg));
}

// Test pattern, phase-shifted per player: left stick circles once per 2 s, right stick the other way,
// triggers ramp, the d-pad steps round, and each player blinks its own face button (A, B, X, Y).
static void test_pattern(uint8_t player, uint32_t ms, xinput_gamepad_t *pad)
{
    ms += player * 500u;
    const float a = (float)(ms % 2000) / 2000.0f * 2.0f * (float)M_PI;
    pad->lx = (int16_t)(cosf(a) * 32767.0f);
    pad->ly = (int16_t)(sinf(a) * 32767.0f);
    pad->rx = (int16_t)(cosf(-a) * 32767.0f);
    pad->ry = (int16_t)(sinf(-a) * 32767.0f);
    const uint8_t ramp = (uint8_t)((ms % 1000) * 255 / 999);
    pad->left_trigger = ramp;
    pad->right_trigger = 255 - ramp;
    static const uint16_t dpad[4] = {XINPUT_DPAD_UP, XINPUT_DPAD_RIGHT, XINPUT_DPAD_DOWN, XINPUT_DPAD_LEFT};
    static const uint16_t face[4] = {XINPUT_A, XINPUT_B, XINPUT_X, XINPUT_Y};
    pad->buttons = dpad[(ms / 500) % 4] | (((ms / 1000) % 2) ? face[player % 4] : 0);
}

void app_main(void)
{
    s_main_task = xTaskGetCurrentTaskHandle();
    gpio_set_direction(LED_GPIO, GPIO_MODE_OUTPUT);
    gpio_set_level(LED_GPIO, 1);
    usb_start();

    ESP_LOGI(TAG, "stadia-s3-bridge M4 (%d XInput players, %s mode), reset reason: %s", XINPUT_MAX_PLAYERS,
             BRIDGE_RECEIVER_MODE ? "receiver" : "wired", reset_reason_name(esp_reset_reason()));

    xinput_gamepad_t last[XINPUT_MAX_PLAYERS];
    bool have_last[XINPUT_MAX_PLAYERS] = {0};
    uint32_t sent[XINPUT_MAX_PLAYERS] = {0};
    uint32_t last_log_ms = 0;

    for (;;) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, UINT32_MAX, &bits, pdMS_TO_TICKS(4));
        if (bits & NOTIFY_REBOOT_DOWNLOAD) {
            ESP_LOGI(TAG, "rebooting into download mode");
            vTaskDelay(pdMS_TO_TICKS(50));   // let the control transfer's status stage finish
            download_mode_reboot();
        }

        const uint32_t ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        for (uint8_t p = 0; p < XINPUT_MAX_PLAYERS; p++) {
            const bool connected = s_connected_mask & (1u << p);
            if (BRIDGE_RECEIVER_MODE && !connected) {
                have_last[p] = false;   // send the full state again when the pad comes back
            }
            xinput_set_connected(p, connected);
        }
        xinput_poll();
        for (uint8_t p = 0; p < XINPUT_MAX_PLAYERS; p++) {
            if (!xinput_ready(p)) {
                have_last[p] = false;
                continue;
            }
            xinput_gamepad_t pad;
            memset(&pad, 0, sizeof(pad));
            if (s_pattern_mask & (1u << p)) {
                test_pattern(p, ms, &pad);
            }
            if (have_last[p] && memcmp(&pad, &last[p], sizeof(pad)) == 0) {
                continue;   // only send changes
            }
            if (xinput_send(p, &pad)) {
                last[p] = pad;
                have_last[p] = true;
                sent[p]++;
            }
        }

        if (ms - last_log_ms >= 10000) {
            last_log_ms = ms;
            ESP_LOGI(TAG, "players ready %d%d%d%d, reports sent %" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32,
                     xinput_ready(0), xinput_ready(1), xinput_ready(2), xinput_ready(3), sent[0], sent[1], sent[2],
                     sent[3]);
        }
    }
}
