// ------------------------------------------------------------
// SewMate screen: the black frame of the design, on the ESP32-S3-Touch-LCD-3.49.
//
// The panel is 172 x 640 (portrait). LVGL rotates it, so this file draws on a
// landscape canvas of 640 x 172 with upright text. Held on the machine, the
// screen reads top to bottom, exactly like the design:
//
//   x = 0 ........................................................ x = 640
//   [stitch preview]   [ STATUS BADGE ]   [04 battery %]   -> towards START
//
// Same behaviour as the React interface (week7/Project):
//   - status badge: stitch name, or a blinking two-line warning
//   - battery readout: two digits, battery icon, % sign
//   - stitch preview: drawn stitches, sewn one by one while sewing or
//     previewing a speed; pinch (or drag) on it to change the stitch size
//   - pinch hint: a two-finger icon next to the stitches, shown each time the
//     machine turns on, gone after the first touch
//   - everything fades in when the machine turns on
//   - sewing no longer shakes the screen: the vibration motor buzzes instead
//     (see handleVibration() in SewMate_Screen.ino)
// START, pattern and speed are hardware: they arrive as commands
// (sewing_power(), sewing_set_speed(), ...).
// ------------------------------------------------------------
#include <math.h>
#include <stdio.h>
#include "lvgl.h"
#include "lvgl_port.h"
#include "sewing_ui.h"

LV_FONT_DECLARE(font_stitch_light_45);   // status badge: Stitch Text light
LV_FONT_DECLARE(font_stitch_light_22);   // two-line warnings
LV_FONT_DECLARE(font_stitch_thin_84);    // battery digits: Stitch Text thin
LV_IMAGE_DECLARE(pinch_hint_icon);       // pinch hint (pinch_hint_icon.c)

// touch points written by the touch driver in lvgl_port.c (portrait pixels)
extern volatile uint8_t g_touch_count;
extern volatile int16_t g_touch_x[2];
extern volatile int16_t g_touch_y[2];

// ---------- layout (landscape pixels, 640 x 172) ----------
#define SCREEN_W      640
#define SCREEN_H      172
#define MID_Y         86        // centre line of the screen

// stitch preview: centre of the row; the row runs along y (across the screen)
#define ROW_X         60
#define ROW_Y         MID_Y
#define ROW_SCALE     1.45f     // design pixels -> screen pixels
#define ROW_MAX_DASH  164.0f    // dashes fit in this length
#define ROW_MAX_ZIG   168.0f    // zigzags fit in this length
#define PREVIEW_W     210       // touch area for pinch / drag (x < 210)

// pinch hint icon (55 x 57), next to the stitches, centred on the middle line
#define HINT_X        82
#define HINT_Y        (MID_Y - 28)

// status badge
#define BADGE_W       240
#define BADGE_H       44
#define BADGE_CX      336

// battery readout: design coordinates (BatteryReadout.jsx) scaled by BAT_S
// (smaller than before: the digits are as tall as the inside of the status badge,
// centred on its middle line; digits, % and battery icon end at x = 581)
#define BAT_S         1.0f
#define BAT_LEFT      484.0f    // where the digits start
#define BAT_OX        (BAT_LEFT - 40.92f * BAT_S)
#define BAT_OY        (MID_Y - 317.8f * BAT_S)
#define DIGIT_SPACE   (-6)      // letter spacing of the two digits (tighter, as in the design)
#define BX(x)         (bat_dx + (int32_t)lroundf(BAT_OX + (x) * BAT_S))
#define BY(y)         (bat_dy + (int32_t)lroundf(BAT_OY + (y) * BAT_S))
static int32_t bat_dx = 0, bat_dy = 0;   // where the battery layer is on screen (it shakes too)

#define INK           lv_color_white()   // the screen is black, marks are white

// ---------- state ----------
static machine_t m;

static lv_obj_t *display_obj;    // everything that shows only while the machine is on
static lv_obj_t *stitch_obj;
static lv_obj_t *badge_obj;
static lv_obj_t *badge_label;
static lv_obj_t *digits_label;
static lv_obj_t *battery_obj;
static lv_obj_t *hint_img;       // pinch hint icon
static bool      hint_shown = true;
static bool      was_on = false;

static float    display_opa   = 0;   // 0..255, fades with power
static int      shown_visible = -1;  // stitches drawn last frame
static int      shown_battery = -1;
static int      shown_status  = -1;  // pattern + 10 * warning
static uint32_t last_tick     = 0;
static float    blink_time    = 0;
static int      shown_opa     = -1;  // display opacity last set
static int      shown_badge_opa = -1;
static float    shown_size    = -1;
static int      shown_pattern = -1;

// set styles only when they change: every style change redraws the screen
static void set_display_opa(int opa) {
  if (opa == shown_opa) return;
  shown_opa = opa;
  lv_obj_set_style_opa(display_obj, (lv_opa_t)opa, 0);
}

static void set_badge_opa(int opa) {
  if (opa == shown_badge_opa) return;
  shown_badge_opa = opa;
  lv_obj_set_style_opa(badge_obj, (lv_opa_t)opa, 0);
}

// ---------- stitch shapes (port of stitches.js) ----------
// u = along the row (sewing order), v = across (+ = towards the badge).
typedef struct {
  bool  circle;
  bool  butt;
  float u1, v1, u2, v2;   // line ends, or centre in u1/v1 for a circle
  float width;            // line width, or radius for a circle
} shape_t;

#define MAX_SHAPES 24
#define WEIGHT     1.3f   // drawn a little bolder, as in StitchCanvas.jsx

static int add_line(shape_t *s, int n, float u1, float v1, float u2, float v2, float w, bool butt) {
  if (n >= MAX_SHAPES) return n;
  s[n].circle = false; s[n].butt = butt;
  s[n].u1 = u1; s[n].v1 = v1; s[n].u2 = u2; s[n].v2 = v2; s[n].width = w;
  return n + 1;
}

static int stitch_shapes(shape_t *s, pattern_t pattern, float size) {
  const float k = ROW_SCALE;
  int n = 0;

  if (pattern == PATTERN_STRAIGHT) {
    // as many whole dashes as fit, centred on the row
    float length = 17.4f * size * k;
    float step   = 21.96f * size * k;
    float width  = 1.5f * size * k * WEIGHT;
    int count = (int)floorf((ROW_MAX_DASH - length) / step + 0.001f) + 1;
    if (count < 1) count = 1;
    float total = (count - 1) * step + length;
    for (int i = 0; i < count; i++) {
      float u = -total / 2 + i * step;
      n = add_line(s, n, u, 0, u + length, 0, width, true);
    }
    return n;
  }

  if (pattern == PATTERN_ZIGZAG) {
    // whole zigzags; the edge nearest the badge stays put, so a bigger
    // stitch grows away from the badge (like the React version)
    float h      = 11.53f * size * k;
    float bottom = (425.27f - 414.7f) * k;
    float top    = bottom - h;
    float lean   = 0.512f * h;
    float gap    = 0.29f * h;
    float period = 1.604f * h;
    float oneZig = 1.314f * h;
    float width  = 1.3f * size * k * WEIGHT;
    int count = (int)floorf((ROW_MAX_ZIG - oneZig) / period + 0.001f) + 1;
    if (count < 1) count = 1;
    float total = (count - 1) * period + oneZig;
    for (int i = 0; i < count; i++) {
      float u = -total / 2 + i * period;
      n = add_line(s, n, u, bottom, u + lean, top, width, false);
      n = add_line(s, n, u + lean + gap, top, u + 2 * lean + gap, bottom, width, false);
    }
    return n;
  }

  // button: 2 x 2 dots, sewn top-left, top-right, bottom-left, bottom-right
  float half = 3.95f * size * k;
  float r    = 1.4f * size * k * WEIGHT;
  float vc   = (414.13f - 414.7f) * k;
  const float du[4] = { -half, half, -half, half };
  const float dv[4] = { -half, -half, half, half };
  for (int i = 0; i < 4; i++) {
    s[n].circle = true; s[n].butt = false;
    s[n].u1 = du[i]; s[n].v1 = vc + dv[i]; s[n].width = r;
    n++;
  }
  return n;
}

static int visible_stitches(int total) {
  bool animating = machine_is_sewing(&m) || machine_is_previewing(&m);
  // sewing / previewing: stitches appear one by one, then the row starts again.
  // paused / stopped: the whole pattern is shown
  return animating ? ((int)floorf(m.stitches_sewn) % total) + 1 : total;
}

// row coordinates -> screen: u runs from the bottom of the screen to the top
// (left to right on the device), v runs towards the badge
static int32_t sx(lv_obj_t *obj, float v) { lv_area_t a; lv_obj_get_coords(obj, &a); return a.x1 + ROW_X + (int32_t)lroundf(v); }
static int32_t sy(lv_obj_t *obj, float u) { lv_area_t a; lv_obj_get_coords(obj, &a); return a.y1 + ROW_Y - (int32_t)lroundf(u); }

static void stitch_draw_cb(lv_event_t *e) {
  lv_obj_t *obj = (lv_obj_t *)lv_event_get_target(e);
  lv_layer_t *layer = lv_event_get_layer(e);

  shape_t shapes[MAX_SHAPES];
  int total = stitch_shapes(shapes, m.pattern, m.stitch_size);
  int visible = visible_stitches(total);

  for (int i = 0; i < visible; i++) {
    shape_t *s = &shapes[i];
    if (s->circle) {
      int32_t cx = sx(obj, s->v1), cy = sy(obj, s->u1);
      int32_t r = (int32_t)lroundf(s->width);
      if (r < 1) r = 1;
      lv_area_t a = { cx - r, cy - r, cx + r, cy + r };
      lv_draw_rect_dsc_t d;
      lv_draw_rect_dsc_init(&d);
      d.bg_color = INK;
      d.bg_opa = LV_OPA_COVER;
      d.radius = LV_RADIUS_CIRCLE;
      lv_draw_rect(layer, &d, &a);
    } else {
      lv_draw_line_dsc_t d;
      lv_draw_line_dsc_init(&d);
      d.color = INK;
      d.width = (int32_t)lroundf(s->width);
      if (d.width < 1) d.width = 1;
      d.round_start = !s->butt;
      d.round_end = !s->butt;
      d.p1.x = sx(obj, s->v1); d.p1.y = sy(obj, s->u1);
      d.p2.x = sx(obj, s->v2); d.p2.y = sy(obj, s->u2);
      lv_draw_line(layer, &d);
    }
  }
  shown_visible = visible;
}

// ---------- battery icon and % sign (BatteryReadout.jsx) ----------
static void draw_outline_rect(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t radius) {
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_opa = LV_OPA_TRANSP;
  d.border_color = INK;
  d.border_width = 1;
  d.border_opa = LV_OPA_COVER;
  d.radius = radius;
  lv_area_t a = { x1, y1, x2, y2 };
  lv_draw_rect(layer, &d, &a);
}

static void draw_fill_rect(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t radius) {
  lv_draw_rect_dsc_t d;
  lv_draw_rect_dsc_init(&d);
  d.bg_color = INK;
  d.bg_opa = LV_OPA_COVER;
  d.radius = radius;
  lv_area_t a = { x1, y1, x2, y2 };
  lv_draw_rect(layer, &d, &a);
}

static void draw_ring(lv_layer_t *layer, float cx, float cy, float r) {
  lv_draw_arc_dsc_t d;
  lv_draw_arc_dsc_init(&d);
  d.color = INK;
  d.width = 1;
  d.center.x = BX(cx);
  d.center.y = BY(cy);
  d.radius = (uint16_t)lroundf(r * BAT_S);
  d.start_angle = 0;
  d.end_angle = 360;
  lv_draw_arc(layer, &d);
}

static void battery_draw_cb(lv_event_t *e) {
  lv_layer_t *layer = lv_event_get_layer(e);
  lv_area_t area;
  lv_obj_get_coords((lv_obj_t *)lv_event_get_target(e), &area);
  bat_dx = area.x1;
  bat_dy = area.y1;

  // icon: outline + cap + charge level, in proportion to the battery
  // (99% = full bar, 50% = half, 0% = empty battery)
  draw_outline_rect(layer, BX(125.35f), BY(300.56f), BX(136.35f), BY(308.96f), 2);
  draw_fill_rect(layer, BX(137.1f), BY(302.8f), BX(138.8f), BY(306.7f), 1);
  if (m.battery > 0) {
    float level = 7.9f * (m.battery >= 99 ? 1.0f : m.battery / 99.0f);
    draw_fill_rect(layer, BX(126.9f), BY(302.1f), BX(126.9f + level), BY(307.4f), 1);
  }

  // % sign: two rings and a slash
  draw_ring(layer, 125.36f, 325.22f, 2.8f);
  draw_ring(layer, 135.72f, 332.78f, 3.1f);
  lv_draw_line_dsc_t d;
  lv_draw_line_dsc_init(&d);
  d.color = INK;
  d.width = 1;
  d.round_start = 1;
  d.round_end = 1;
  d.p1.x = BX(123.7f); d.p1.y = BY(334.7f);
  d.p2.x = BX(137.1f); d.p2.y = BY(323.0f);
  lv_draw_line(layer, &d);

  shown_battery = m.battery;
  bat_dx = 0;
  bat_dy = 0;
}

// ---------- status badge ----------
static void update_badge(void) {
  int status = (int)m.pattern + 10 * (int)m.warning;
  if (status == shown_status) return;
  shown_status = status;

  if (m.warning == WARNING_NONE) {
    lv_obj_set_style_text_font(badge_label, &font_stitch_light_45, 0);
    lv_obj_set_style_text_line_space(badge_label, 0, 0);
    lv_label_set_text(badge_label, machine_status_text(&m));
  } else {
    // two-line warning in smaller letters, lines close together (0.79 line height)
    const lv_font_t *f = &font_stitch_light_22;
    lv_obj_set_style_text_font(badge_label, f, 0);
    lv_obj_set_style_text_line_space(badge_label, (int32_t)lroundf(22 * 0.79f) - f->line_height, 0);
    lv_label_set_text(badge_label, m.warning == WARNING_SELECT_SPEED
                                     ? "PLEASE SELECT\nA STITCH SPEED"
                                     : "BATTERY EMPTY\nRESTART TO RECHARGE");
  }
  lv_obj_center(badge_label);
}

static void update_digits(void) {
  char text[4];
  int b = m.battery < 0 ? 0 : (m.battery > 99 ? 99 : m.battery);
  snprintf(text, sizeof(text), "%02d", b);
  lv_label_set_text(digits_label, text);
}

// ---------- touch: pinch or drag on the stitch preview = stitch size ----------
static bool  pinching = false;
static float pinch_start_distance = 0;
static float gesture_start_size = 1;
static bool  dragging = false;
static int32_t drag_start_x = 0;

static void handle_touch(void) {
  lv_indev_t *indev = lv_indev_get_next(NULL);
  if (!indev) return;
  bool pressed = lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED;
  lv_point_t p;
  lv_indev_get_point(indev, &p);

  if (!pressed || !m.is_on) {
    pinching = false;
    dragging = false;
    return;
  }

  // first touch since the machine turned on: the pinch hint has done its job
  if (hint_shown) {
    hint_shown = false;
    lv_obj_add_flag(hint_img, LV_OBJ_FLAG_HIDDEN);
  }

  // two fingers: spread = bigger stitch, pinch = smaller (like ZoomArea.jsx)
  if (g_touch_count >= 2) {
    float dx = (float)(g_touch_x[0] - g_touch_x[1]);
    float dy = (float)(g_touch_y[0] - g_touch_y[1]);
    float distance = sqrtf(dx * dx + dy * dy);
    if (!pinching) {
      pinching = true;
      dragging = false;
      pinch_start_distance = distance;
      gesture_start_size = m.stitch_size;
    } else if (pinch_start_distance > 10) {
      machine_command_t c = { CMD_SET_STITCH_SIZE, gesture_start_size * distance / pinch_start_distance, PATTERN_STRAIGHT };
      machine_apply(&m, c);
    }
    return;
  }
  if (pinching) return;   // one finger lifted: wait until both are off

  // one finger on the preview: drag away from the badge = bigger, towards it = smaller
  if (!dragging) {
    if (p.x < PREVIEW_W) {
      dragging = true;
      drag_start_x = p.x;
      gesture_start_size = m.stitch_size;
    }
    return;
  }
  float size = gesture_start_size * expf(-(float)(p.x - drag_start_x) * 0.008f);
  machine_command_t c = { CMD_SET_STITCH_SIZE, size, PATTERN_STRAIGHT };
  machine_apply(&m, c);
}

// ---------- every frame ----------
static void frame_cb(lv_timer_t *t) {
  (void)t;
  uint32_t elapsed = lv_tick_elaps(last_tick);
  last_tick = lv_tick_get();
  float seconds = elapsed / 1000.0f;
  if (seconds > 0.25f) seconds = 0.25f;   // after a stall, don't jump ahead

  // machine turned on: show the pinch hint again (until the next touch)
  if (m.is_on && !was_on && !hint_shown) {
    hint_shown = true;
    lv_obj_remove_flag(hint_img, LV_OBJ_FLAG_HIDDEN);
  }
  was_on = m.is_on;

  handle_touch();
  machine_tick(&m, seconds);

  // power: fade everything in / out in 0.3 s
  float target = m.is_on ? 255.0f : 0.0f;
  float step = 255.0f * seconds / 0.3f;
  if (display_opa < target) display_opa = fminf(target, display_opa + step);
  if (display_opa > target) display_opa = fmaxf(target, display_opa - step);
  set_display_opa((int)display_opa);

  // sewing: no screen shake any more, the vibration motor gives the feedback
  // (SewMate_Screen.ino, handleVibration())

  // warning: the badge blinks (0.9 s, down to 15%)
  if (m.is_on && m.warning != WARNING_NONE) {
    blink_time = fmodf(blink_time + seconds, 0.9f);
    float wave = 0.5f + 0.5f * cosf(2.0f * 3.14159265f * blink_time / 0.9f);
    // 32 steps are smooth enough and keep redraws down
    int opa = (int)(255 * (0.15f + 0.85f * wave)) & ~7;
    set_badge_opa(opa);
  } else {
    blink_time = 0;
    set_badge_opa(LV_OPA_COVER);
  }

  // pattern change refused while sewing: no badge shake any more
  // (the dial's choice is applied once sewing pauses, see SewMate_Screen.ino)

  update_badge();
  if (m.battery != shown_battery) {
    update_digits();
    lv_obj_invalidate(battery_obj);
  }

  // redraw the stitches only when something visible changed
  shape_t shapes[MAX_SHAPES];
  int total = stitch_shapes(shapes, m.pattern, m.stitch_size);
  if (visible_stitches(total) != shown_visible || m.stitch_size != shown_size ||
      (int)m.pattern != shown_pattern) {
    shown_size = m.stitch_size;
    shown_pattern = (int)m.pattern;
    lv_obj_invalidate(stitch_obj);
  }
}

// ---------- build the screen ----------
static lv_obj_t *plain_obj(lv_obj_t *parent) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}

void sewing_ui_init(void) {
  machine_init(&m);
#if SEWING_START_ON
  m.is_on = true;            // for testing without the START button
  display_opa = 255;
#endif

  lv_obj_t *scr = lv_screen_active();
  lv_obj_remove_style_all(scr);
  lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  display_obj = plain_obj(scr);
  lv_obj_set_size(display_obj, SCREEN_W, SCREEN_H);
  set_display_opa((int)display_opa);

  // stitch preview
  stitch_obj = plain_obj(display_obj);
  lv_obj_set_pos(stitch_obj, 0, 0);
  lv_obj_set_size(stitch_obj, PREVIEW_W, SCREEN_H);
  lv_obj_add_event_cb(stitch_obj, stitch_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

  // pinch hint: next to the stitches until the first touch
  hint_img = lv_image_create(display_obj);
  lv_image_set_src(hint_img, &pinch_hint_icon);
  lv_obj_remove_flag(hint_img, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(hint_img, HINT_X, HINT_Y);

  // status badge: white pill, black letters
  badge_obj = plain_obj(display_obj);
  lv_obj_set_size(badge_obj, BADGE_W, BADGE_H);
  lv_obj_set_pos(badge_obj, BADGE_CX - BADGE_W / 2, MID_Y - BADGE_H / 2);
  lv_obj_set_style_bg_color(badge_obj, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(badge_obj, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(badge_obj, LV_RADIUS_CIRCLE, 0);

  badge_label = lv_label_create(badge_obj);
  lv_obj_set_style_text_color(badge_label, lv_color_black(), 0);
  lv_obj_set_style_text_align(badge_label, LV_TEXT_ALIGN_CENTER, 0);

  // battery digits: placed on the design's baseline
  digits_label = lv_label_create(display_obj);
  lv_obj_set_style_text_font(digits_label, &font_stitch_thin_84, 0);
  lv_obj_set_style_text_color(digits_label, INK, 0);
  lv_obj_set_style_text_letter_space(digits_label, DIGIT_SPACE, 0);
  const lv_font_t *df = &font_stitch_thin_84;
  lv_obj_set_pos(digits_label, BX(37.24f), BY(336.42f) - (df->line_height - df->base_line));

  // battery icon and % sign
  battery_obj = plain_obj(display_obj);
  lv_obj_set_pos(battery_obj, 0, 0);
  lv_obj_set_size(battery_obj, SCREEN_W, SCREEN_H);
  lv_obj_add_event_cb(battery_obj, battery_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

  update_badge();
  update_digits();

  last_tick = lv_tick_get();
  lv_timer_create(frame_cb, 16, NULL);
}

// ---------- commands from outside (loop() runs in another task: lock LVGL) ----------
static void send(machine_command_t c) {
  if (lvgl_port_lock(-1)) {
    machine_apply(&m, c);
    lvgl_port_unlock();
  }
}

void sewing_power(void)               { machine_command_t c = { CMD_POWER, 0, PATTERN_STRAIGHT }; send(c); }
void sewing_start_pause(void)         { machine_command_t c = { CMD_START_PAUSE, 0, PATTERN_STRAIGHT }; send(c); }
void sewing_set_pattern(pattern_t p)  { machine_command_t c = { CMD_SET_PATTERN, 0, p }; send(c); }
void sewing_set_speed(float speed)    { machine_command_t c = { CMD_SET_SPEED, speed, PATTERN_STRAIGHT }; send(c); }
void sewing_set_size(float size)      { machine_command_t c = { CMD_SET_STITCH_SIZE, size, PATTERN_STRAIGHT }; send(c); }

void sewing_get_state(machine_t *out) {
  if (lvgl_port_lock(-1)) {
    *out = m;
    lvgl_port_unlock();
  }
}
