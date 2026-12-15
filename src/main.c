// stadia-s3-bridge — ESP-IDF entry point.
//
// Stadia controllers over Bluetooth LE (pads.c) -> four XInput players over USB (xinput.c), plus a
// zero-endpoint USB debug interface (debug_if.c, tools/bridge.py) for logs, re-flashing and tests.
//
// Pad slot i drives XInput player i. A player is "connected" (receiver mode: visible in Windows) while
// its pad is connected, or while the debug interface says so (`bridge.py connect`), in which case the
// test pattern (`bridge.py pattern`) or neutral input is sent.

#include <inttypes.h>
#include <math.h>
#include <string.h>

#include "debug_if.h"
#include "download_mode.h"
#include "driver/gpio.h"
#include "bridge_version.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "pads.h"
#include "stadia.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "usb_desc.h"
#include "xinput.h"

static const char *TAG = "bridge";

#define LED_GPIO GPIO_NUM_21    // XIAO ESP32S3 user LED, active low
#define BOOT_GPIO GPIO_NUM_0    // XIAO ESP32S3 BOOT button, active low (external pull-up on the board)
#define FORGET_HOLD_MS 5000     // hold BOOT this long to forget all pads

#define NOTIFY_REBOOT_DOWNLOAD (1u << 0)
#define NOTIFY_FORGET_ALL (1u << 1)
#define NOTIFY_WAKE_HOST (1u << 2)
#define NOTIFY_FORGET_PAD (1u << 3)
#define NOTIFY_INPUT (1u << 4)       // a pad sent input: forward it to USB now
#define RUMBLE_TEST_MS 400

// How long USB must stay suspended / unconfigured before the pads are let go. Short enough that pads
// don't run down overnight, long enough to ride out a USB reset or a quick suspend.
#define HOST_SUSPENDED_MS 5000
#define HOST_ABSENT_MS 10000

_Static_assert(PADS_MAX == XINPUT_MAX_PLAYERS, "one pad slot per player");

static TaskHandle_t s_main_task;
static volatile uint8_t s_pattern_mask;
static volatile uint8_t s_debug_connected_mask;
static volatile uint8_t s_pad_connected_mask;
static volatile uint8_t s_power_off_mask;   // players Windows asked to turn off (handled in the main loop)

// Latest state per pad, written by the BLE host task, read by the main loop.
static portMUX_TYPE s_pad_lock = portMUX_INITIALIZER_UNLOCKED;
static xinput_gamepad_t s_pad_state[PADS_MAX];
static int64_t s_pad_state_us[PADS_MAX];   // when s_pad_state last changed (esp_timer), for the latency log

// Rumble per player as Windows last set it (TinyUSB task), forwarded to the pad by the main loop.
static volatile uint8_t s_rumble[XINPUT_MAX_PLAYERS][2];
static volatile uint8_t s_rumble_test_mask;   // debug RUMBLE_TEST requests, picked up by the main loop
static volatile uint8_t s_forget_mask;        // debug FORGET_PAD requests
static volatile pads_host_t s_host_state = PADS_HOST_ACTIVE;   // as last applied
static volatile bool s_remote_wakeup_allowed;

// --- Debug interface (TinyUSB task): record, defer real work -----------------------------------------

static void on_debug_cmd(uint8_t request, uint16_t value)
{
    const uint8_t mask = value & ((1u << XINPUT_MAX_PLAYERS) - 1);
    switch (request) {
    case DEBUG_REQ_REBOOT_DOWNLOAD:
        xTaskNotify(s_main_task, NOTIFY_REBOOT_DOWNLOAD, eSetBits);
        break;
    case DEBUG_REQ_PATTERN:
        s_pattern_mask = value & 0xFF;   // bits 4-7: hold A (see debug_if.h)
        ESP_LOGI(TAG, "test pattern mask 0x%x", s_pattern_mask);
        break;
    case DEBUG_REQ_CONNECT:
        s_debug_connected_mask = mask;
        ESP_LOGI(TAG, "debug connected mask 0x%x", mask);
        break;
    case DEBUG_REQ_PAIRING:
        pads_set_pairing(value != 0);
        break;
    case DEBUG_REQ_FORGET_ALL:
        xTaskNotify(s_main_task, NOTIFY_FORGET_ALL, eSetBits);
        break;
    case DEBUG_REQ_RUMBLE_TEST:
        if (value < PADS_MAX) {
            s_rumble_test_mask |= 1u << value;
        }
        break;
    case DEBUG_REQ_FORGET_PAD:
        if (value < PADS_MAX) {
            s_forget_mask |= 1u << value;
            xTaskNotify(s_main_task, NOTIFY_FORGET_PAD, eSetBits);
        }
        break;
    default:
        ESP_LOGI(TAG, "debug command 0x%02x (0x%04x) not handled", request, value);
        break;
    }
}

// --- XInput callbacks (TinyUSB task) ----------------------------------------------------------------

static void on_rumble(uint8_t player, uint8_t left, uint8_t right)
{
    ESP_LOGI(TAG, "player %u rumble: left %u right %u", player + 1, left, right);
    s_rumble[player][0] = left;
    s_rumble[player][1] = right;
}

static void on_led(uint8_t player, uint8_t pattern)
{
    ESP_LOGD(TAG, "player %u LED pattern %u", player + 1, pattern);
}

static void on_power_off(uint8_t player)
{
    ESP_LOGI(TAG, "player %u: Windows asks to turn the pad off", player + 1);
    s_debug_connected_mask &= ~(1u << player);
    s_power_off_mask |= 1u << player;
}

// --- Pad callbacks (BLE tasks) -----------------------------------------------------------------------

// TinyUSB task. esp_tinyusb leaves these to the application unless its own callbacks are enabled.
// TinyUSB task: the STATUS reply for the web page and bridge.py.
static void fill_status(bridge_status_t *st)
{
    st->version = BRIDGE_STATUS_VERSION;
    st->slot_size = sizeof(bridge_slot_status_t);
    st->slot_count = BRIDGE_STATUS_SLOTS;
    st->host = (uint8_t)s_host_state;
    st->flags = (pads_pairing() ? 0x01 : 0) | (s_remote_wakeup_allowed ? 0x02 : 0);
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: st->reset_reason = BRIDGE_RESET_POWER_ON; break;
    case ESP_RST_SW: st->reset_reason = BRIDGE_RESET_SOFTWARE; break;
    case ESP_RST_PANIC: st->reset_reason = BRIDGE_RESET_CRASH; break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: st->reset_reason = BRIDGE_RESET_WATCHDOG; break;
    case ESP_RST_BROWNOUT: st->reset_reason = BRIDGE_RESET_BROWNOUT; break;
    case ESP_RST_USB: st->reset_reason = BRIDGE_RESET_USB; break;
    default: st->reset_reason = BRIDGE_RESET_OTHER; break;
    }
    st->uptime_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    strlcpy(st->firmware, BRIDGE_VERSION, sizeof(st->firmware));   // git describe at build time
    for (uint8_t i = 0; i < BRIDGE_STATUS_SLOTS; i++) {
        pads_get_status(i, &st->slot[i]);
    }
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    s_remote_wakeup_allowed = remote_wakeup_en;
    ESP_LOGI(TAG, "USB suspended (remote wakeup %s by the PC)", remote_wakeup_en ? "allowed" : "not allowed");
}

void tud_resume_cb(void)
{
    ESP_LOGI(TAG, "USB resumed");
}

static void on_pad_connected(uint8_t slot, bool connected)
{
    ESP_LOGI(TAG, "pad %u %s", slot + 1, connected ? "connected" : "disconnected");
    if (connected && tud_suspended()) {
        xTaskNotify(s_main_task, NOTIFY_WAKE_HOST, eSetBits);   // a pad woke up: wake the PC too
    }
    portENTER_CRITICAL(&s_pad_lock);
    memset(&s_pad_state[slot], 0, sizeof(s_pad_state[slot]));
    portEXIT_CRITICAL(&s_pad_lock);
    if (connected) {
        s_pad_connected_mask |= 1u << slot;
    } else {
        s_pad_connected_mask &= ~(1u << slot);
    }
    s_rumble[slot][0] = s_rumble[slot][1] = 0;
}

static void on_pad_battery(uint8_t slot, uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    xinput_set_battery(slot, (uint8_t)(percent * 255u / 100u));
}

static void on_pad_input(uint8_t slot, const uint8_t *report, uint16_t len)
{
    static uint32_t logged[PADS_MAX];
    if (logged[slot] < 5) {   // the first few raw reports, to check the layout against docs/stadia-hid.md
        logged[slot]++;
        ESP_LOGI(TAG, "pad %u raw input (%u bytes):", slot + 1, len);
        ESP_LOG_BUFFER_HEX(TAG, report, len);
    }
    xinput_gamepad_t pad;
    if (!stadia_to_xinput(report, len, false, &pad)) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    bool changed;
    portENTER_CRITICAL(&s_pad_lock);
    changed = memcmp(&s_pad_state[slot], &pad, sizeof(pad)) != 0;
    if (changed) {
        s_pad_state[slot] = pad;
        s_pad_state_us[slot] = now;
    }
    portEXIT_CRITICAL(&s_pad_lock);
    if (changed) {
        // Wake the main loop instead of letting it find the change on its next 2 ms round.
        xTaskNotify(s_main_task, NOTIFY_INPUT, eSetBits);
    }
}

// --- Startup -----------------------------------------------------------------------------------------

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
    debug_if_set_status_cb(fill_status);

    tinyusb_config_t usb_cfg = TINYUSB_DEFAULT_CONFIG();
    usb_desc_fill(&usb_cfg.descriptor);
    ESP_ERROR_CHECK(tinyusb_driver_install(&usb_cfg));
}

static void nvs_start(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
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
    gpio_set_direction(BOOT_GPIO, GPIO_MODE_INPUT);
    gpio_set_pull_mode(BOOT_GPIO, GPIO_PULLUP_ONLY);
    nvs_start();
    usb_start();

    ESP_LOGI(TAG, "stadia-s3-bridge %s (%d XInput players, %s mode), reset reason: %s", BRIDGE_VERSION, XINPUT_MAX_PLAYERS,
             BRIDGE_RECEIVER_MODE ? "receiver" : "wired", reset_reason_name(esp_reset_reason()));

    const pads_callbacks_t pcb = {.connected = on_pad_connected, .input = on_pad_input, .battery = on_pad_battery};
    pads_init(&pcb);

    xinput_gamepad_t last[XINPUT_MAX_PLAYERS];
    bool have_last[XINPUT_MAX_PLAYERS] = {0};
    uint32_t sent[XINPUT_MAX_PLAYERS] = {0};
    // Pad input arriving -> report handed to USB, over the last status-log period.
    int64_t lat_sum_us = 0, lat_max_us = 0;
    uint32_t lat_count = 0;
    uint32_t last_log_ms = 0;
    pads_host_t host_raw = PADS_HOST_ACTIVE;
    bool boot_down = false, boot_done = false, boot_armed = false;
    uint32_t rumble_test_until[PADS_MAX] = {0};
    bool rumble_test_on[PADS_MAX] = {0};
    uint32_t boot_since_ms = 0, led_off_until_ms = 0;
    uint32_t host_since_ms = 0;

    for (;;) {
        uint32_t bits = 0;
        xTaskNotifyWait(0, UINT32_MAX, &bits, pdMS_TO_TICKS(2));
        if (bits & NOTIFY_REBOOT_DOWNLOAD) {
            ESP_LOGI(TAG, "rebooting into download mode");
            vTaskDelay(pdMS_TO_TICKS(50));   // let the control transfer's status stage finish
            download_mode_reboot();
        }
        if (bits & NOTIFY_FORGET_ALL) {
            pads_forget_all();
        }
        if (bits & NOTIFY_FORGET_PAD) {
            const uint8_t m = s_forget_mask;
            s_forget_mask &= ~m;
            for (uint8_t p = 0; p < PADS_MAX; p++) {
                if (m & (1u << p)) {
                    pads_forget(p);
                }
            }
        }
        if (bits & NOTIFY_WAKE_HOST) {
            const esp_err_t err = tinyusb_remote_wakeup();
            ESP_LOGI(TAG, "waking the PC: %s", esp_err_to_name(err));
            if (err != ESP_OK) {
                // The PC can't be woken from here: let the pads sleep again rather than hold them all night.
                for (uint8_t p = 0; p < PADS_MAX; p++) {
                    pads_power_off(p);
                }
            }
        }

        const uint8_t power_off = s_power_off_mask;
        if (power_off) {
            s_power_off_mask &= ~power_off;
            for (uint8_t p = 0; p < PADS_MAX; p++) {
                if (power_off & (1u << p)) {
                    pads_power_off(p);
                }
            }
        }

        const uint32_t ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);

        // PC state from USB, debounced.
        const pads_host_t raw = !tud_mounted() ? PADS_HOST_ABSENT
                                : tud_suspended() ? PADS_HOST_SUSPENDED
                                                  : PADS_HOST_ACTIVE;
        if (raw != host_raw) {
            host_raw = raw;
            host_since_ms = ms;
        }
        if (raw == PADS_HOST_ACTIVE || ms - host_since_ms >= (raw == PADS_HOST_SUSPENDED ? HOST_SUSPENDED_MS
                                                                                          : HOST_ABSENT_MS)) {
            pads_set_host(raw);
            s_host_state = raw;
        }
        const uint8_t pads = s_pad_connected_mask;
        for (uint8_t p = 0; p < XINPUT_MAX_PLAYERS; p++) {
            const bool connected = ((pads | s_debug_connected_mask) >> p) & 1;
            if (BRIDGE_RECEIVER_MODE && !connected) {
                have_last[p] = false;   // send the full state again when the pad comes back
            }
            xinput_set_connected(p, connected);
            if (s_rumble_test_mask & (1u << p)) {
                s_rumble_test_mask &= ~(1u << p);
                rumble_test_until[p] = ms + RUMBLE_TEST_MS;
                rumble_test_on[p] = true;
            }
            if (rumble_test_on[p] && (int32_t)(rumble_test_until[p] - ms) <= 0) {
                rumble_test_on[p] = false;
            }
            if (pads & (1u << p)) {
                if (rumble_test_on[p]) {
                    pads_rumble(p, 200, 200);
                } else {
                    pads_rumble(p, s_rumble[p][0], s_rumble[p][1]);
                }
            }
        }
        xinput_poll();
        pads_poll();

        for (uint8_t p = 0; p < XINPUT_MAX_PLAYERS; p++) {
            if (!xinput_ready(p)) {
                have_last[p] = false;
                continue;
            }
            xinput_gamepad_t pad;
            memset(&pad, 0, sizeof(pad));
            int64_t pad_us = 0;
            if (pads & (1u << p)) {
                portENTER_CRITICAL(&s_pad_lock);
                pad = s_pad_state[p];
                pad_us = s_pad_state_us[p];
                portEXIT_CRITICAL(&s_pad_lock);
            } else if (s_pattern_mask & (1u << p)) {
                test_pattern(p, ms, &pad);
            } else if (s_pattern_mask & (0x10u << p)) {
                pad.buttons = XINPUT_A;   // `bridge.py press`: hold A, e.g. to join every player in a game
            }
            if (have_last[p] && memcmp(&pad, &last[p], sizeof(pad)) == 0) {
                continue;   // only send changes
            }
            if (xinput_send(p, &pad)) {
                last[p] = pad;
                have_last[p] = true;
                sent[p]++;
                if (pad_us) {
                    const int64_t lat = esp_timer_get_time() - pad_us;
                    lat_sum_us += lat;
                    lat_count++;
                    if (lat > lat_max_us) {
                        lat_max_us = lat;
                    }
                }
            }
        }

        // BOOT held 5 s: forget all pads. The LED blinks fast while it is held, then stays off for 1 s.
        const bool boot_pressed = gpio_get_level(BOOT_GPIO) == 0;
        if (!boot_pressed) {
            boot_armed = true;   // count a long press only after the button has been seen released
        }
        if (boot_pressed && boot_armed) {
            if (!boot_down) {
                boot_down = true;
                boot_since_ms = ms;
                boot_done = false;
            } else if (!boot_done && ms - boot_since_ms >= FORGET_HOLD_MS) {
                boot_done = true;
                ESP_LOGI(TAG, "BOOT held %d s: forgetting all pads", FORGET_HOLD_MS / 1000);
                pads_forget_all();
                led_off_until_ms = ms + 1000;
            }
        } else {
            boot_down = false;
        }

        // LED: on while any pad is connected; fast blink while BOOT is held.
        if (boot_down && !boot_done) {
            gpio_set_level(LED_GPIO, ((ms / 100) % 2) ? 0 : 1);
        } else if ((int32_t)(led_off_until_ms - ms) > 0) {
            gpio_set_level(LED_GPIO, 1);
        } else {
            gpio_set_level(LED_GPIO, pads ? 0 : 1);
        }

        if (ms - last_log_ms >= 15000) {
            last_log_ms = ms;
            uint32_t heard;
            int8_t rssi;
            pads_scan_stats(&heard, &rssi);
            ESP_LOGI(TAG, "pads 0x%x, reports sent %" PRIu32 "/%" PRIu32 "/%" PRIu32 "/%" PRIu32
                     ", BLE devices heard %" PRIu32 " (best RSSI %d dBm)", pads, sent[0], sent[1], sent[2], sent[3],
                     heard, rssi);
            if (lat_count) {
                ESP_LOGI(TAG, "input -> USB: %" PRIu32 " reports, avg %" PRId64 " us, max %" PRId64 " us", lat_count,
                         lat_sum_us / lat_count, lat_max_us);
                lat_sum_us = lat_max_us = 0;
                lat_count = 0;
            }
        }
    }
}
