// Build-time choices for the bridge.
#pragma once

// How the players appear to Windows:
//   0  four wired Xbox 360 controllers (compatible ID XUSB10): all four always exist in Windows, and an
//      absent Stadia pad is a controller that sends neutral input.
//   1  an Xbox 360 wireless receiver (compatible ID XUSB20): a player exists in Windows only while its
//      pad is connected, like a real wireless controller, and Windows can turn a pad off.
// Wired is the default since 2026-12-15: in receiver mode Unity games (Bopl Battle, Unity's Input System)
// read XInput slots 0, 0, 1, 1 for the four players, so two pads each joined twice and two not at all.
// Browsers, XInput itself and Steam's own controller list were fine in both modes. See PLAN.md.
#ifndef BRIDGE_RECEIVER_MODE
#define BRIDGE_RECEIVER_MODE 0
#endif
