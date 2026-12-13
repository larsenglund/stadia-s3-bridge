// Reboot into ROM download mode over USB. Port of the sequence the Arduino-ESP32 core uses for its
// 1200-baud reset on the ESP32-S3 (esp32-hal-tinyusb.c: usb_switch_to_cdc_jtag + usb_persist_restart),
// which is proven on this chip with ESP-IDF 5.5.

#include "download_mode.h"

#include "driver/gpio.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hal/clk_gate_ll.h"
#include "hal/usb_serial_jtag_ll.h"
#include "soc/periph_defs.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/usb_pins.h"
#include "soc/usb_serial_jtag_reg.h"
#include "tinyusb.h"

#if defined __has_include && __has_include("hal/usb_fsls_phy_ll.h")
#include "hal/usb_fsls_phy_ll.h"
#define HAVE_FSLS_PHY_LL 1
#elif defined __has_include && __has_include("hal/usb_phy_ll.h")
#include "hal/usb_phy_ll.h"
#define HAVE_PHY_LL 1
#endif

static const char *TAG = "dlmode";

static void bus_reset_isr(void *arg)
{
    BaseType_t woken = pdFALSE;
    uint32_t status = usb_serial_jtag_ll_get_intsts_mask();
    usb_serial_jtag_ll_clr_intsts_mask(status);
    if (status & USB_SERIAL_JTAG_INTR_BUS_RESET) {
        xSemaphoreGiveFromISR((SemaphoreHandle_t)arg, &woken);
    }
    if (woken) {
        portYIELD_FROM_ISR();
    }
}

void download_mode_reboot(void)
{
    ESP_LOGW(TAG, "rebooting into ROM download mode");
    vTaskDelay(pdMS_TO_TICKS(50));  // let the log line leave

    // 1. Stop TinyUSB and hold the USB-OTG block in reset.
    tinyusb_driver_uninstall();
    periph_ll_reset(PERIPH_USB_MODULE);
    periph_ll_disable_clk_set_rst(PERIPH_USB_MODULE);

    // 2. Route the internal PHY back to USB-Serial/JTAG (not OTG, not an external PHY), pads released.
    CLEAR_PERI_REG_MASK(RTC_CNTL_USB_CONF_REG,
                        RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL | RTC_CNTL_USB_PAD_ENABLE);
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_PHY_SEL);
    CLEAR_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);

    // 3. Drive D- and D+ low (SE0) so the host sees a disconnect and re-enumerates.
    const gpio_config_t se0 = {
        .pin_bit_mask = BIT64(USBPHY_DM_NUM) | BIT64(USBPHY_DP_NUM),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&se0);
    gpio_set_level(USBPHY_DM_NUM, 0);
    gpio_set_level(USBPHY_DP_NUM, 0);

    // 4. Prepare USB-Serial/JTAG and listen for the host's bus reset.
#if defined HAVE_FSLS_PHY_LL
    usb_fsls_phy_ll_int_jtag_enable(&USB_SERIAL_JTAG);
#elif defined HAVE_PHY_LL
    usb_phy_ll_int_jtag_enable(&USB_SERIAL_JTAG);
#else
    const usb_serial_jtag_pull_override_vals_t pulls = {.dp_pu = 1, .dm_pu = 0, .dp_pd = 0, .dm_pd = 0};
    usb_serial_jtag_ll_phy_enable_pull_override(&pulls);
    usb_serial_jtag_ll_phy_disable_pull_override();
#endif
    usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_LL_INTR_MASK);
    usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_LL_INTR_MASK);
    usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_BUS_RESET);

    SemaphoreHandle_t reset_sem = xSemaphoreCreateBinary();
    intr_handle_t intr = NULL;
    if (reset_sem && esp_intr_alloc(ETS_USB_SERIAL_JTAG_INTR_SOURCE, 0, bus_reset_isr, reset_sem, &intr) != ESP_OK) {
        vSemaphoreDelete(reset_sem);
        reset_sem = NULL;
    }

    // 5. Connect the pads to USB-Serial/JTAG and wait (up to 1 s) for the host to reset the bus.
    SET_PERI_REG_MASK(USB_SERIAL_JTAG_CONF0_REG, USB_SERIAL_JTAG_USB_PAD_ENABLE);
    if (reset_sem) {
        xSemaphoreTake(reset_sem, pdMS_TO_TICKS(1000));
        usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_LL_INTR_MASK);
        esp_intr_free(intr);
        vSemaphoreDelete(reset_sem);
    }

    // 6. Restart into the ROM bootloader's download mode.
    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
    esp_restart();
}
