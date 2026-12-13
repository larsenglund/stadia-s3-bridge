// stadia-s3-bridge
// Milestone M1: present the ESP32-S3 to the PC as a generic USB HID gamepad.
//
// This stage has no Bluetooth yet. It drives a test pattern (left stick sweeps a
// circle, button 1 toggles once a second) so the device is clearly visible and
// "alive" in Windows' Game Controllers panel (joy.cpl) and in Steam. Once this is
// confirmed, M2 adds Bluepad32 and real Stadia input replaces the test pattern.

#include <Arduino.h>
#include <math.h>
#include "USB.h"
#include "USBHIDGamepad.h"

USBHIDGamepad Gamepad;

static uint32_t lastButtonToggle = 0;
static bool button1 = false;
static float angle = 0.0f;

void setup() {
  Serial.begin(115200);
  Gamepad.begin();
  USB.begin();
  // Give the host a moment to enumerate the new USB device.
  delay(500);
  Serial.println("[stadia-s3-bridge] M1: USB HID gamepad up. Test pattern running.");
}

void loop() {
  uint32_t now = millis();

  // Toggle button 1 once per second.
  if (now - lastButtonToggle >= 1000) {
    lastButtonToggle = now;
    button1 = !button1;
    if (button1) {
      Gamepad.pressButton(0);   // button index 0 == "button 1" in joy.cpl
    } else {
      Gamepad.releaseButton(0);
    }
    Serial.printf("[M1] tick  button1=%d\n", button1);
  }

  // Sweep the left stick around a circle so the axes visibly move.
  angle += 0.08f;
  if (angle > 2.0f * (float)M_PI) angle -= 2.0f * (float)M_PI;
  int8_t x = (int8_t)(sinf(angle) * 100.0f);
  int8_t y = (int8_t)(cosf(angle) * 100.0f);
  Gamepad.leftStick(x, y);

  delay(20);  // ~50 Hz report rate for the test pattern
}
