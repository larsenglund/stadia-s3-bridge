// USB descriptors. See usb_desc.h.
//
// Layout in receiver mode: players 1..4 on interfaces 0, 2, 4, 6 (one interrupt IN + OUT each), each
// followed by an empty placeholder on 1, 3, 5, 7, then the debug interface on 8 (no endpoints, see
// debug_if.h). A real Xbox 360 wireless receiver has a headset interface after each pad's interface, and
// xusb22 names each pad's HID device IG_<interface number>; with players on 0..3 Steam showed pad 1 twice,
// pad 2 twice and pads 3 and 4 not at all, which fits Steam taking IG / 2 as the pad number.
// The placeholders keep the numbering real. In wired mode the players sit on 0..3, debug on 4.
//
// The ESP32-S3 has 5 IN endpoints including EP0, so the four players take every IN endpoint there is;
// that is why logs moved off CDC onto the debug interface.
//
// Windows only fetches MS OS descriptors once per VID/PID/bcdDevice and caches the answer
// (HKLM\SYSTEM\CurrentControlSet\Control\usbflags\<VID><PID><REV>). Bump BRIDGE_BCD_DEVICE whenever
// the interface layout or the MS OS descriptor set changes, or Windows keeps using the old result.

#include "usb_desc.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "debug_if.h"
#include "device/usbd_pvt.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "xinput.h"

static const char *TAG = "usb_desc";

// Espressif's VID with a PID from its test range: fine for a personal device, not for selling.
#define BRIDGE_VID 0x303A
#define BRIDGE_PID 0x81F0
// 0x0100: M3 (1 player + CDC). 0x0200: 4 wired players + debug. 0x0300: 4 receiver players + debug.
// 0x0301: SystemWakeEnabled added. 0x0400: receiver players on even interfaces with placeholders.
#if BRIDGE_RECEIVER_MODE
#define BRIDGE_BCD_DEVICE 0x0400
#define ITF_STRIDE 2   // player, placeholder, player, ...
#define XINPUT_COMPAT_ID "XUSB20"
#else
#define BRIDGE_BCD_DEVICE 0x0200
#define ITF_STRIDE 1
#define XINPUT_COMPAT_ID "XUSB10"
#endif

#define VENDOR_CODE_MS_OS_20 0x01

// Device interface GUID for the debug interface (WinUSB needs one for user-mode access).
#define DEBUG_ITF_GUID "{C400004F-09E0-4ED2-96A3-91263AF7ACAC}"

#define ITF_PLAYER(_n) ((_n) * ITF_STRIDE)
enum { ITF_DEBUG = XINPUT_MAX_PLAYERS * ITF_STRIDE, ITF_COUNT };
enum { STR_LANGID = 0, STR_MANUFACTURER, STR_PRODUCT, STR_SERIAL, STR_PLAYER_0, STR_COUNT = STR_PLAYER_0 + XINPUT_MAX_PLAYERS };
_Static_assert(STR_COUNT <= 8, "esp_tinyusb serves at most 8 string descriptors");

// --- Device ------------------------------------------------------------------------------------

static const tusb_desc_device_t s_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0210,   // >= 2.01 so Windows asks for the BOS descriptor (MS OS 2.0)
    .bDeviceClass = 0x00,   // class per interface
    .bDeviceSubClass = 0x00,
    .bDeviceProtocol = 0x00,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = BRIDGE_VID,
    .idProduct = BRIDGE_PID,
    .bcdDevice = BRIDGE_BCD_DEVICE,
    .iManufacturer = STR_MANUFACTURER,
    .iProduct = STR_PRODUCT,
    .iSerialNumber = STR_SERIAL,
    .bNumConfigurations = 1,
};

// --- Configuration -----------------------------------------------------------------------------

// Xbox 360 controller interface: vendor class 0xFF/0x5D, protocol 0x01 (wired) or 0x81 (one pad slot of
// the wireless receiver), the undocumented class-specific descriptor the real device carries (copied,
// endpoint addresses patched in), then IN and OUT.
#if BRIDGE_RECEIVER_MODE
#define XINPUT_CS_DESC_LEN 20
#define XINPUT_CS_DESCRIPTOR(_ep_in, _ep_out) \
    20, 0x22, 0x00, 0x01, 0x13, _ep_in, 0x1D, 0x00, 0x17, 0x01, 0x02, 0x08, 0x13, _ep_out, 0x0C, 0x00, 0x0C, 0x01, 0x02, 0x08
#define XINPUT_PROTOCOL 0x81
#else
#define XINPUT_CS_DESC_LEN 17
#define XINPUT_CS_DESCRIPTOR(_ep_in, _ep_out) \
    17, 0x21, 0x00, 0x01, 0x01, 0x25, _ep_in, 0x14, 0x00, 0x00, 0x00, 0x00, 0x13, _ep_out, 0x08, 0x00, 0x00
#define XINPUT_PROTOCOL 0x01
#endif
#define XINPUT_DESC_LEN (9 + XINPUT_CS_DESC_LEN + 7 + 7)
#define XINPUT_DESCRIPTOR(_itf, _stridx, _ep_in, _ep_out)                      \
    9, TUSB_DESC_INTERFACE, _itf, 0, 2, 0xFF, 0x5D, XINPUT_PROTOCOL, _stridx, \
    XINPUT_CS_DESCRIPTOR(_ep_in, _ep_out),                                    \
    7, TUSB_DESC_ENDPOINT, _ep_in, TUSB_XFER_INTERRUPT, 32, 0, 1,             \
    7, TUSB_DESC_ENDPOINT, _ep_out, TUSB_XFER_INTERRUPT, 32, 0, 8

// Receiver mode: an empty interface after each player where the real receiver has the headset
// (FF/5D/82, no endpoints; xinput.c claims it). Windows binds WinUSB to it, see build_ms_os_20().
#if BRIDGE_RECEIVER_MODE
#define PLACEHOLDER_DESC_LEN 9
#define PLACEHOLDER(_n) , 9, TUSB_DESC_INTERFACE, ITF_PLAYER(_n) + 1, 0, 0, 0xFF, 0x5D, XINPUT_PLACEHOLDER_PROTOCOL, 0
#else
#define PLACEHOLDER_DESC_LEN 0
#define PLACEHOLDER(_n)
#endif

#define PLAYER(_n) XINPUT_DESCRIPTOR(ITF_PLAYER(_n), STR_PLAYER_0 + (_n), 0x81 + (_n), 0x01 + (_n)) PLACEHOLDER(_n)

#define DEBUG_DESC_LEN 9
#define CONFIG_TOTAL_LEN \
    (TUD_CONFIG_DESC_LEN + XINPUT_MAX_PLAYERS * (XINPUT_DESC_LEN + PLACEHOLDER_DESC_LEN) + DEBUG_DESC_LEN)

static const uint8_t s_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, CONFIG_TOTAL_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 500),
    PLAYER(0), PLAYER(1), PLAYER(2), PLAYER(3),
    9, TUSB_DESC_INTERFACE, ITF_DEBUG, 0, 0, TUSB_CLASS_VENDOR_SPECIFIC, 0x00, 0x00, 0,
};
_Static_assert(XINPUT_MAX_PLAYERS == 4, "s_config lists four PLAYER() entries");
_Static_assert(sizeof(s_config) == CONFIG_TOTAL_LEN, "config descriptor length");

// --- Strings (esp_tinyusb serves at most 8, ASCII only) -----------------------------------------

static char s_serial[13];
static const char *s_strings[STR_COUNT] = {
    [STR_LANGID] = (const char[]){0x09, 0x04},
    [STR_MANUFACTURER] = "stadia-s3-bridge",
    [STR_PRODUCT] = "Stadia S3 Bridge",
    [STR_SERIAL] = s_serial,
    [STR_PLAYER_0 + 0] = "Bridge player 1",
    [STR_PLAYER_0 + 1] = "Bridge player 2",
    [STR_PLAYER_0 + 2] = "Bridge player 3",
    [STR_PLAYER_0 + 3] = "Bridge player 4",
};

// --- BOS + MS OS 2.0 (built at startup) -----------------------------------------------------------

static uint8_t s_ms_os_20[512];
static uint16_t s_ms_os_20_len;
static uint8_t s_bos[TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN];
static uint8_t *s_p;

static void put8(uint8_t v) { *s_p++ = v; }
static void put16(uint16_t v) { put8(v & 0xFF); put8(v >> 8); }
static void put32(uint32_t v) { put16(v & 0xFFFF); put16(v >> 16); }
static void set16(uint8_t *at, uint16_t v) { at[0] = v & 0xFF; at[1] = v >> 8; }
static void put_utf16z(const char *s) { do { put16((uint8_t)*s); } while (*s++); }

static void put_compatible_id(const char *id)
{
    put16(20);
    put16(MS_OS_20_FEATURE_COMPATBLE_ID);
    for (int i = 0; i < 16; i++) {   // CompatibleID[8] + SubCompatibleID[8]
        put8(i < 8 && i < (int)strlen(id) ? (uint8_t)id[i] : 0);
    }
}

static uint8_t *begin_function(uint8_t itf)
{
    uint8_t *start = s_p;
    put16(8);
    put16(MS_OS_20_SUBSET_HEADER_FUNCTION);
    put8(itf);
    put8(0);
    put16(0);   // wSubsetLength, patched by end_function()
    return start;
}

static void end_function(uint8_t *start) { set16(start + 6, (uint16_t)(s_p - start)); }

static void build_ms_os_20(void)
{
    s_p = s_ms_os_20;
    put16(10);
    put16(MS_OS_20_SET_HEADER_DESCRIPTOR);
    put32(0x06030000);   // Windows 8.1+
    put16(0);            // wTotalLength, patched below
    uint8_t *cfg = s_p;
    put16(8);
    put16(MS_OS_20_SUBSET_HEADER_CONFIGURATION);
    put8(0);             // configuration index
    put8(0);
    put16(0);            // wTotalLength of the configuration subset, patched below

    for (uint8_t i = 0; i < XINPUT_MAX_PLAYERS; i++) {
        uint8_t *f = begin_function(ITF_PLAYER(i));
        put_compatible_id(XINPUT_COMPAT_ID);
        end_function(f);
#if BRIDGE_RECEIVER_MODE
        // The placeholder gets WinUSB without a device interface GUID: a driver, so no "unknown device"
        // in Device Manager, and nothing any program opens.
        f = begin_function(ITF_PLAYER(i) + 1);
        put_compatible_id("WINUSB");
        end_function(f);
#endif
    }

    uint8_t *f = begin_function(ITF_DEBUG);
    put_compatible_id("WINUSB");
    // Registry property DeviceInterfaceGUIDs (REG_MULTI_SZ), so user mode can open it through WinUSB.
    uint8_t *prop = s_p;
    put16(0);   // wLength, patched below
    put16(MS_OS_20_FEATURE_REG_PROPERTY);
    put16(7);   // REG_MULTI_SZ
    put16((uint16_t)((strlen("DeviceInterfaceGUIDs") + 1) * 2));
    put_utf16z("DeviceInterfaceGUIDs");
    put16((uint16_t)((strlen(DEBUG_ITF_GUID) + 2) * 2));
    put_utf16z(DEBUG_ITF_GUID);
    put16(0);   // second terminator ends the multi-string
    set16(prop, (uint16_t)(s_p - prop));
    // SystemWakeEnabled (REG_DWORD 1): WinUSB arms remote wakeup for this function, which is what lets
    // the composite device wake the PC (xusb22 never arms it). Windows shows "Allow this device to wake
    // the computer" on the "Stadia S3 Bridge" device.
    prop = s_p;
    put16(0);
    put16(MS_OS_20_FEATURE_REG_PROPERTY);
    put16(4);   // REG_DWORD_LITTLE_ENDIAN
    put16((uint16_t)((strlen("SystemWakeEnabled") + 1) * 2));
    put_utf16z("SystemWakeEnabled");
    put16(4);
    put32(1);
    set16(prop, (uint16_t)(s_p - prop));
    end_function(f);

    s_ms_os_20_len = (uint16_t)(s_p - s_ms_os_20);
    set16(s_ms_os_20 + 8, s_ms_os_20_len);
    set16(cfg + 6, (uint16_t)(s_p - cfg));
    assert(s_ms_os_20_len <= sizeof(s_ms_os_20));

    const uint8_t bos[] = {
        TUD_BOS_DESCRIPTOR(sizeof(s_bos), 1),
        TUD_BOS_MS_OS_20_DESCRIPTOR(s_ms_os_20_len, VENDOR_CODE_MS_OS_20),
    };
    _Static_assert(sizeof(bos) == sizeof(s_bos), "BOS length");
    memcpy(s_bos, bos, sizeof(s_bos));
}

uint8_t const *tud_descriptor_bos_cb(void)
{
    return s_bos;
}

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    if (request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_DEVICE &&
        request->bmRequestType_bit.direction == TUSB_DIR_IN && request->bRequest == VENDOR_CODE_MS_OS_20 &&
        request->wIndex == 7) {
        if (stage == CONTROL_STAGE_SETUP) {
            ESP_LOGI(TAG, "host read the MS OS 2.0 descriptor set (%u bytes)", s_ms_os_20_len);
            return tud_control_xfer(rhport, request, s_ms_os_20, s_ms_os_20_len);
        }
        return true;
    }
    if (debug_if_vendor_request(rhport, stage, request)) {
        return true;
    }
    if (stage == CONTROL_STAGE_SETUP) {
        // xusb22 probes a few vendor requests on the player interfaces; log what Windows asks for.
        ESP_LOGI(TAG, "vendor request stalled: bmRequestType 0x%02x bRequest 0x%02x wValue 0x%04x wIndex 0x%04x wLength %u",
                 request->bmRequestType, request->bRequest, request->wValue, request->wIndex, request->wLength);
    }
    return false;
}

// --- Application class drivers -------------------------------------------------------------------

extern const usbd_class_driver_t xinput_class_driver;
extern const usbd_class_driver_t debug_if_class_driver;
static usbd_class_driver_t s_drivers[2];

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    s_drivers[0] = xinput_class_driver;
    s_drivers[1] = debug_if_class_driver;
    *driver_count = 2;
    return s_drivers;
}

uint8_t usb_desc_debug_itf(void)
{
    return ITF_DEBUG;
}

void usb_desc_fill(tinyusb_desc_config_t *desc)
{
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);
    build_ms_os_20();

    desc->device = &s_device;
    desc->full_speed_config = s_config;
    desc->string = s_strings;
    desc->string_count = STR_COUNT;
}
