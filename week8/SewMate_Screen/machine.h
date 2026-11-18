// ------------------------------------------------------------
// The sewing machine's state, ported from week7/Project/src/machine.js.
// machine_apply() = fakeDevice(): (old state, command) -> new state.
// machine_tick()  = the 'tick' command, called every frame with elapsed time.
// Plain C, no LVGL: the hardware (START button, pattern dial, speed slider)
// will call the same commands later.
// ------------------------------------------------------------
#ifndef MACHINE_H
#define MACHINE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BATTERY_FULL        5      // the level a fresh start begins with (as in the design)
#define SECONDS_PER_PERCENT 10.0f  // 1% battery for every 10 s of sewing
#define SLOWEST             1.5f   // stitches per second just above zero
#define FASTEST             12.0f  // stitches per second at full speed
#define MIN_SIZE            0.6f   // stitch size limits
#define MAX_SIZE            1.8f
#define HOLD_TIME_MS        1000   // START held this long = power on/off (shorter = start/pause)

typedef enum { PATTERN_STRAIGHT = 0, PATTERN_ZIGZAG = 1, PATTERN_BUTTON = 2 } pattern_t;
typedef enum { RUN_IDLE = 0, RUN_RUNNING = 1, RUN_PAUSED = 2 } run_mode_t;
typedef enum { WARNING_NONE = 0, WARNING_SELECT_SPEED = 1, WARNING_BATTERY_EMPTY = 2 } warning_t;

typedef struct {
  bool       is_on;
  pattern_t  pattern;
  float      stitch_size;     // 1 = size in the design; pinch changes it
  run_mode_t mode;            // idle (not started yet) / running / paused
  warning_t  warning;
  float      speed;           // 0 = stopped ... 1 = fastest, stepless
  float      stitches_sewn;   // counted up while sewing or previewing a speed
  int        battery;         // percent
  float      sewing_seconds;  // sewing time since the last 1% drop
  uint32_t   pattern_locked;  // goes up each time a pattern change is refused
} machine_t;

typedef enum {
  CMD_POWER,            // hold START 1 s
  CMD_START_PAUSE,      // short press START
  CMD_SET_STITCH_SIZE,  // value = size
  CMD_SET_SPEED,        // value = 0..1
  CMD_SET_PATTERN       // pattern = PATTERN_*
} command_type_t;

typedef struct {
  command_type_t type;
  float          value;
  pattern_t      pattern;
} machine_command_t;

void        machine_init(machine_t *m);
void        machine_apply(machine_t *m, machine_command_t cmd);
void        machine_tick(machine_t *m, float seconds);
bool        machine_is_sewing(const machine_t *m);      // really sewing: shakes, uses battery
bool        machine_is_previewing(const machine_t *m);  // on, not started, speed > 0
const char *machine_status_text(const machine_t *m);    // STITCHING / HEMMING / BUTTON
const char *machine_pattern_name(pattern_t p);          // straight / zigzag / button

#ifdef __cplusplus
}
#endif

#endif
