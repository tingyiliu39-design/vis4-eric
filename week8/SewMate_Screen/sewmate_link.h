// WiFi + WebSocket link between the SewMate device and the React interface.
//
// The device is the real machine, so it owns the state:
//   device -> screen  {"state": {"isOn": true, "mode": "running", "stitchPattern": "zigzag",
//                      "speed": 0.4, "stitchSize": 1.2, "battery": 4, "warning": null,
//                      "patternLocked": 3}}
//                     sent whenever something changes, and once a second as a heartbeat
//   screen -> device  {"command": "power"}            hold START on screen
//                     {"command": "startPause"}       short press START on screen
//                     {"command": "setPattern", "value": "zigzag"}
//                     {"command": "setSpeed", "value": 0.4}
//                     {"command": "setStitchSize", "value": 1.2}
//                     {"command": "getState"}         asks for the state right away
// Both go through the WebSocket server on the laptop (week7/WSServer).
#ifndef SEWMATE_LINK_H
#define SEWMATE_LINK_H

// Starts WiFi and the WebSocket client in their own task, so a slow connection
// never blocks the START button or the screen.
void network_start();

// true while the device is connected to the WebSocket server
bool network_connected();

// Called when the screen changes the pattern (defined in SewMate_Screen.ino):
// the pattern dial then stops waiting to apply its own position.
void network_on_remote_pattern();

#endif
