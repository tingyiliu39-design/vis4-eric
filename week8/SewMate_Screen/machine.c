// The sewing machine's state and rules: a line-by-line port of fakeDevice()
// in week7/Project/src/machine.js. Same behaviour on the screen and in React.
#include "machine.h"

static float clampf(float v, float lo, float hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

void machine_init(machine_t *m) {
  m->is_on = false;
  m->pattern = PATTERN_STRAIGHT;
  m->stitch_size = 1.0f;
  m->mode = RUN_IDLE;
  m->warning = WARNING_NONE;
  m->speed = MIN_SPEED;          // starts slow, never "no speed"
  m->stitches_sewn = 0.0f;
  m->battery = BATTERY_FULL;
  m->sewing_seconds = 0.0f;
  m->pattern_locked = 0;
}

bool machine_is_sewing(const machine_t *m) {
  return m->is_on && m->mode == RUN_RUNNING && m->speed > 0.0f;
}

// on and START not held (idle or paused): the stitch preview shows the live speed
bool machine_is_previewing(const machine_t *m) {
  return m->is_on && m->mode != RUN_RUNNING && m->speed > 0.0f;
}

const char *machine_status_text(const machine_t *m) {
  switch (m->pattern) {
    case PATTERN_ZIGZAG: return "HEMMING";
    case PATTERN_BUTTON: return "BUTTON";
    default:             return "STITCHING";
  }
}

const char *machine_pattern_name(pattern_t p) {
  switch (p) {
    case PATTERN_ZIGZAG: return "zigzag";
    case PATTERN_BUTTON: return "button";
    default:             return "straight";
  }
}

void machine_apply(machine_t *m, machine_command_t cmd) {
  switch (cmd.type) {
    case CMD_POWER:
      m->is_on = !m->is_on;
      // on or off, the machine is not sewing; the slider settings are kept
      m->mode = RUN_IDLE;
      m->stitches_sewn = 0.0f;
      m->warning = WARNING_NONE;
      if (m->is_on) {
        // a fresh start: the (fake) battery is back to its starting level
        m->battery = BATTERY_FULL;
        m->sewing_seconds = 0.0f;
      }
      break;

    case CMD_START_PAUSE:
      if (!m->is_on) break;                       // only an "on" machine can start
      if (m->mode == RUN_RUNNING) {
        m->mode = RUN_PAUSED;
      } else if (m->battery <= 0) {
        m->warning = WARNING_BATTERY_EMPTY;       // can't start: battery flat
      } else {
        // (no "select a speed" warning any more: the speed is never 0)
        m->mode = RUN_RUNNING;                    // start / resume sewing
        m->warning = WARNING_NONE;
      }
      break;

    case CMD_SET_STITCH_SIZE:
      if (!m->is_on) break;
      m->stitch_size = clampf(cmd.value, MIN_SIZE, MAX_SIZE);
      break;

    case CMD_SET_SPEED:
      // nothing reacts while the machine is off (it takes the slider when it turns on)
      if (!m->is_on) break;
      // slider bottom (or 0 from the React screen) = slowest, not stopped
      m->speed = clampf(cmd.value, MIN_SPEED, 1.0f);
      if (m->warning == WARNING_SELECT_SPEED) m->warning = WARNING_NONE;
      if (m->mode == RUN_PAUSED) {
        m->mode = RUN_IDLE;                       // changing speed after a pause = preview
      }
      break;

    case CMD_SET_PATTERN:
      if (!m->is_on) break;                       // off: nothing reacts (the dial is read at power-on)
      if (cmd.pattern == m->pattern) break;
      // the pattern can be changed while on, but not while sewing
      if (m->mode == RUN_RUNNING) {
        m->pattern_locked++;                      // refused: the badge shakes "no"
        break;
      }
      m->pattern = cmd.pattern;
      m->stitches_sewn = 0.0f;                    // new pattern: start the row again
      break;
  }
}

void machine_tick(machine_t *m, float seconds) {
  bool sewing = machine_is_sewing(m);
  if (!sewing && !machine_is_previewing(m)) return;

  // the stitch preview runs at the live speed only while START is NOT held;
  // while sewing it stands still (the vibration motor shows the machine is running)
  if (!sewing) {
    float stitches_per_second = SLOWEST + (FASTEST - SLOWEST) * m->speed;
    m->stitches_sewn += stitches_per_second * seconds;
  }

  if (sewing) {
    // battery: 1% less for every SECONDS_PER_PERCENT (3 s) of sewing
    m->sewing_seconds += seconds;
    if (m->sewing_seconds >= SECONDS_PER_PERCENT) {
      m->sewing_seconds -= SECONDS_PER_PERCENT;
      m->battery = m->battery > 0 ? m->battery - 1 : 0;
      if (m->battery == 0) {
        m->mode = RUN_PAUSED;                     // flat battery stops the machine
        m->warning = WARNING_BATTERY_EMPTY;
      }
    }
  }
}
