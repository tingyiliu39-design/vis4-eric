// The SewMate screen (the black frame in the design) on the ESP32-S3 touch LCD.
#ifndef SEWING_UI_H
#define SEWING_UI_H

#include "machine.h"

// 0 = the machine starts off (dark screen): hold START 1 s to turn it on.
// 1 = already on at boot, for testing the screen without the START button.
#ifndef SEWING_START_ON
#define SEWING_START_ON 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Builds the screen. Called once from lvgl_port_init() while LVGL is locked.
void sewing_ui_init(void);

// Commands from outside the screen (Serial, BOOT button now; START button,
// pattern dial and speed slider later). Safe to call from loop():
// each one locks LVGL, changes the machine state and the screen follows.
void sewing_power(void);                // = hold START 1 s
void sewing_start_pause(void);          // = short press START
void sewing_set_pattern(pattern_t p);   // = pattern dial
void sewing_set_speed(float speed);     // = speed slider, 0..1
void sewing_set_size(float size);       // = pinch (also works on the touchscreen)

// Copy of the current state, e.g. to print it or send it to the React app.
void sewing_get_state(machine_t *out);

#ifdef __cplusplus
}
#endif

#endif
