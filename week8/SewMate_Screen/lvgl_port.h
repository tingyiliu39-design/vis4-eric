#ifndef LVGL_PORT_H
#define LVGL_PORT_H



#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif


void lvgl_port_init(void);

// Lock LVGL before changing the screen from another task (e.g. Arduino loop()).
bool lvgl_port_lock(int timeout_ms);
void lvgl_port_unlock(void);


#ifdef __cplusplus
}
#endif



#endif










