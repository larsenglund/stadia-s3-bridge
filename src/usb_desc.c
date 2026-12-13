// USB descriptors. See usb_desc.h.
//
// Windows only fetches MS OS descriptors once per VID/PID/bcdDevice and caches the answer
// (HKLM\SYSTEM\CurrentControlSet\Control\usbflags\<VID><PID><REV>). Bump BRIDGE_BCD_DEVICE whenever
// the interface layout or the MS OS descriptor set changes, or Windows keeps using the old result.

#include "usb_desc.h"

#include <stdio.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "xinput.h"

static const char *TAG = "usb_desc";

// Espressif's VID with a PID from its test range: fine for a personal device, not for selling.
#define BRIDGE_VID 0x303A
#define BRIDGE_PID 0x81F0
#define BRIDGE_BCD_DEVICE 0x0100

#define VENDOR_CODE_MS_OS_20 0x01

enum { ITF_XINPUT_0 = 0, ITF_CDC, ITF_CDC_DATA, ITF_COUNT };
enum { STR_LANGID = 0, STR_MANUFACTURER, STR_PRODUCT, STR_SERIAL, STR_CDC, STR_XINPUT_0, STR_COUNT };

#define EP_XINPUT0_IN 0x81
#define EP_XINPUT0_OUT 0x01
#define EP_CDC_NOTIF 0x82
#define EP_CDC_OUT 0x03
#define EP_CDC_IN 0x83

// --- Device ------------------------------------------------------------------------------------

static const tusb_desc_device_t s_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0210,   // >= 2.01 so Windows asks for the BOS descriptor (MS OS 2.0)
    .bDeviceClass = TUSB_CLASS_MISC,   // composite with an IAD (CDC)
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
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

// Xbox 360 wired controller interface: vendor class 0xFF/0x5D/0x01, an undocumented 0x21 descriptor
// that the real controller carries (copied verbatim, endpoint addresses patched in), IN and OUT.
#define XINPUT_DESC_LEN (9 + 17 + 7 + 7)
#define XINPUT_DESCRIPTOR(_itf, _stridx, _ep_in, _ep_out)                                                   \
    9, TUSB_DESC_INTERFACE, _itf, 0, 2, 0xFF, 0x5D, 0x01, _stridx,                                         \
    17, 0x21, 0x00, 0x01, 0x01, 0x25, _ep_in, 0x14, 0x00, 0x00, 0x00, 0x00, 0x13, _ep_out, 0x08, 0x00, 0x00, \
    7, TUSB_DESC_ENDPOINT, _ep_in, TUSB_XFER_INTERRUPT, 32, 0, 1,                                          \
    7, TUSB_DESC_ENDPOINT, _ep_out, TUSB_XFER_INTERRUPT, 32, 0, 8

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + XINPUT_DESC_LEN + TUD_CDC_DESC_LEN)

static const uint8_t s_config[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, CONFIG_TOTAL_LEN, 0x00, 500),
    XINPUT_DESCRIPTOR(ITF_XINPUT_0, STR_XINPUT_0, EP_XINPUT0_IN, EP_XINPUT0_OUT),
    TUD_CDC_DESCRIPTOR(ITF_CDC, STR_CDC, EP_CDC_NOTIF, 8, EP_CDC_OUT, EP_CDC_IN, 64),
};
_Static_assert(sizeof(s_config) == CONFIG_TOTAL_LEN, "config descriptor length");

// --- Strings (esp_tinyusb serves at most 8, ASCII only) -----------------------------------------

static char s_serial[13];
static const char *s_strings[STR_COUNT] = {
    [STR_LANGID] = (const char[]){0x09, 0x04},
    [STR_MANUFACTURER] = "stadia-s3-bridge",
    [STR_PRODUCT] = "Stadia S3 Bridge",
    [STR_SERIAL] = s_serial,
    [STR_CDC] = "Bridge log",
    [STR_XINPUT_0] = "Bridge player 1",
};

// --- BOS + MS OS 2.0 ---------------------------------------------------------------------------

#define MS_OS_20_FUNCTION_LEN (8 + 20)
#define MS_OS_20_DESC_LEN (10 + 8 + MS_OS_20_FUNCTION_LEN)

// One function subset per XInput interface, each with compatible ID "XUSB10".
#define MS_OS_20_XUSB_FUNCTION(_itf)                                                         \
    U16_TO_U8S_LE(8), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION), _itf, 0,               \
    U16_TO_U8S_LE(MS_OS_20_FUNCTION_LEN),                                                    \
    U16_TO_U8S_LE(20), U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),                         \
    'X', 'U', 'S', 'B', '1', '0', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0

static const uint8_t s_ms_os_20[] = {
    // Set header: length, type, Windows 8.1+, total length
    U16_TO_U8S_LE(10), U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR), U32_TO_U8S_LE(0x06030000),
    U16_TO_U8S_LE(MS_OS_20_DESC_LEN),
    // Configuration subset header: length, type, configuration index 0, reserved, subset length
    U16_TO_U8S_LE(8), U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_CONFIGURATION), 0, 0,
    U16_TO_U8S_LE(MS_OS_20_DESC_LEN - 10),
    MS_OS_20_XUSB_FUNCTION(ITF_XINPUT_0),
};
_Static_assert(sizeof(s_ms_os_20) == MS_OS_20_DESC_LEN, "MS OS 2.0 descriptor set length");

#define BOS_TOTAL_LEN (TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN)

static const uint8_t s_bos[] = {
    TUD_BOS_DESCRIPTOR(BOS_TOTAL_LEN, 1),
    TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_DESC_LEN, VENDOR_CODE_MS_OS_20),
};

uint8_t const *tud_descriptor_bos_cb(void)
{
    return s_bos;
}

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    if (stage != CONTROL_STAGE_SETUP) {
        return true;
    }
    if (request->bmRequestType_bit.direction == TUSB_DIR_IN && request->bRequest == VENDOR_CODE_MS_OS_20 &&
        request->wIndex == 7) {
        ESP_LOGI(TAG, "host read the MS OS 2.0 descriptor set");
        return tud_control_xfer(rhport, request, (void *)(uintptr_t)s_ms_os_20, sizeof(s_ms_os_20));
    }
    // Anything else (xusb22 probes a few vendor requests on the interface) is stalled; log it so we
    // can see what Windows asks for.
    ESP_LOGI(TAG, "vendor request stalled: bmRequestType 0x%02x bRequest 0x%02x wValue 0x%04x wIndex 0x%04x wLength %u",
             request->bmRequestType, request->bRequest, request->wValue, request->wIndex, request->wLength);
    return false;
}

void usb_desc_fill(tinyusb_desc_config_t *desc)
{
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(s_serial, sizeof(s_serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);

    desc->device = &s_device;
    desc->full_speed_config = s_config;
    desc->string = s_strings;
    desc->string_count = STR_COUNT;
}
