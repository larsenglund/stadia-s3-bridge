// Build-time choices for the bridge.
#pragma once

// How the players appear to Windows:
//   0  four wired Xbox 360 controllers (compatible ID XUSB10): all four always exist in Windows, and an
//      absent Stadia pad is a controller that sends neutral input.
//   1  an Xbox 360 wireless receiver (compatible ID XUSB20): a player exists in Windows only while its
//      pad is connected, like a real wireless controller, and Windows can turn a pad off.
// Receiver is the default (again since 2026-12-16): only it reports battery and lets Windows turn a pad off.
// Unity games started from Steam with Steam Input on for Xbox controllers see each receiver pad twice
// (Unity bug ISXB-1615; a real Microsoft receiver does the same): turn Steam Input off for that game.
// Wired mode avoids that because Steam doesn't treat 303A:81F0 as an Xbox pad. See PLAN.md.
#ifndef BRIDGE_RECEIVER_MODE
#define BRIDGE_RECEIVER_MODE 1
#endif
