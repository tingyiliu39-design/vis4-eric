#ifndef LVGL_PORT_H
#define LVGL_PORT_H



#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif


void lvgl_port_init(void);

// Battery power latch (SYS_EN = TCA9554 EXIO6). On battery, pressing PWR only
// powers the board while the button is held; the program must set SYS_EN high
// to keep the power on. Call board_power_hold(true) first thing in setup(),
// right after i2c_master_Init(). board_power_hold(false) cuts the battery power
// (no effect while USB is plugged in).
void board_power_hold(bool on);

// Lock LVGL before changing the screen from another task (e.g. Arduino loop()).
bool lvgl_port_lock(int timeout_ms);
void lvgl_port_unlock(void);


#ifdef __cplusplus
}
#endif



#endif










