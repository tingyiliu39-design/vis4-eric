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
//   - stitch preview: drawn stitches, sewn one by one at the live speed whenever
//     START is not held; still while sewing (START held). Pinch (or drag) on it
//     to change the stitch size
//   - pinch hint: two finger dots that spread apart next to the stitches, shown
//     each time the machine turns on, gone after the first touch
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

LV_FONT_DECLARE(font_stitch_bold_49);    // status badge: Stitch Text, bold (font_stitch_bold_49.c)
LV_FONT_DECLARE(font_stitch_bold_24);    // two-line warnings, bold
LV_FONT_DECLARE(font_stitch_regular_91); // battery digits: Stitch Text regular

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
#define PREVIEW_W     170       // touch area for pinch / drag (x < 170, stops before the badge)

// pinch hint: two finger dots that spread apart on a diagonal (= spread two fingers),
// drawn only in the empty band between the stitches (x < ~80) and the badge (x >= 174)
#define HINT_AREA_X   80        // the hint layer covers x 80..171
#define HINT_AREA_W   92
#define HINT_CX       126       // centre of the two dots
#define HINT_DOT_R    9         // filled dot radius
#define HINT_RING_R   14        // ring radius (grows 3 px as they spread)
#define HINT_PERIOD   2.4f      // one loop: fade in, spread, hold, fade out

// Badge and battery readout are 8 % larger than before, grown upwards on the device
// (towards the stitches) from a fixed bottom line: the end of the battery icon / % at x = 581.

// status badge (240 x 44 -> 259 x 48)
#define BADGE_W       259
#define BADGE_H       48
#define BADGE_CX      303       // left edge 174, right edge 433

// battery readout
#define BAT_END       581.0f    // bottom reference line: end of the battery icon and %
#define ICON_S        1.296f    // icon / % size: 1.08 x 1.2 (a little larger, drawn 2 px thick)
#define ICON_LINE     2         // line width of the icon outline and the % sign
#define DIGIT_TOP     65.0f     // top of the digits (= top of the battery icon)
#define DIGIT_BASE    107.0f    // baseline of the digits (= bottom of the %)
#define DIGIT_X       459       // where the digit text starts (ink ends 8 px before the icon)
#define DIGIT_SPACE   2         // letter spacing: the two digits never touch
// icon / % shapes are given in BatteryReadout.jsx design units (x 122.6..138.8)
#define IX(x)         (bat_dx + (int32_t)lroundf(BAT_END - (138.82f - (x)) * ICON_S))
#define IY(y)         (bat_dy + (int32_t)lroundf(DIGIT_TOP + ((y) - 300.56f) * ICON_S))    // icon: from the top
#define PY(y)         (bat_dy + (int32_t)lroundf(DIGIT_BASE - (335.88f - (y)) * ICON_S))   // %: from the bottom
static int32_t bat_dx = 0, bat_dy = 0;   // where the battery layer is on screen

#define INK           lv_color_white()   // the screen is black, marks are white

// ---------- state ----------
static machine_t m;

static lv_obj_t *display_obj;    // everything that shows only while the machine is on
static lv_obj_t *stitch_obj;
static lv_obj_t *badge_obj;
static lv_obj_t *badge_label;
static lv_obj_t *digits_label;
static lv_obj_t *battery_obj;
static lv_obj_t *hint_obj;       // pinch hint layer
static bool      hint_shown = true;
static float     hint_time = 0;   // animation clock, 0..HINT_PERIOD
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
  bool animating = machine_is_previewing(&m);
  // START not held: stitches appear one by one at the live speed, then the row starts again.
  // START held (sewing) or machine off: the whole pattern is shown, still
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
  d.border_width = ICON_LINE;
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
  d.width = ICON_LINE;
  d.center.x = IX(cx);
  d.center.y = PY(cy);
  d.radius = (uint16_t)lroundf(r * ICON_S + 0.5f);   // the ring is drawn inwards from the radius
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
  int32_t x1 = IX(125.35f), y1 = IY(300.56f), x2 = IX(136.35f), y2 = IY(308.96f);
  draw_outline_rect(layer, x1, y1, x2, y2, 3);
  draw_fill_rect(layer, IX(137.1f), IY(302.8f), IX(138.82f), IY(306.7f), 1);
  if (m.battery > 0) {
    // charge bar inside the outline, with a 1 px gap
    int32_t in1 = x1 + ICON_LINE + 1, in2 = x2 - ICON_LINE - 1;
    float level = (m.battery >= 99 ? 1.0f : m.battery / 99.0f);
    int32_t end = in1 + (int32_t)lroundf((in2 - in1) * level);
    if (end > in1) draw_fill_rect(layer, in1, y1 + ICON_LINE + 1, end, y2 - ICON_LINE - 1, 1);
  }

  // % sign: two rings and a slash
  draw_ring(layer, 125.36f, 325.22f, 2.8f);
  draw_ring(layer, 135.72f, 332.78f, 3.1f);
  lv_draw_line_dsc_t d;
  lv_draw_line_dsc_init(&d);
  d.color = INK;
  d.width = ICON_LINE;
  d.round_start = 1;
  d.round_end = 1;
  d.p1.x = IX(123.7f); d.p1.y = PY(334.7f);
  d.p2.x = IX(137.1f); d.p2.y = PY(323.0f);
  lv_draw_line(layer, &d);

  shown_battery = m.battery;
  bat_dx = 0;
  bat_dy = 0;
}

// ---------- pinch hint: two finger dots spreading apart ----------
static float ease_in_out(float t) {
  if (t <= 0) return 0;
  if (t >= 1) return 1;
  return 0.5f - 0.5f * cosf(3.14159265f * t);
}

static void hint_draw_cb(lv_event_t *e) {
  lv_layer_t *layer = lv_event_get_layer(e);
  lv_area_t a;
  lv_obj_get_coords((lv_obj_t *)lv_event_get_target(e), &a);

  // timeline (s): 0-0.35 fade in close together, 0.35-1.45 spread apart,
  // 1.45-1.85 hold, 1.85-2.4 fade out; then again
  float p = hint_time, spread, alpha;
  if (p < 0.35f)      { spread = 0; alpha = p / 0.35f; }
  else if (p < 1.45f) { spread = ease_in_out((p - 0.35f) / 1.1f); alpha = 1; }
  else if (p < 1.85f) { spread = 1; alpha = 1; }
  else                { spread = 1; alpha = 1 - ease_in_out((p - 1.85f) / 0.55f); }
  if (alpha <= 0.01f) return;

  // the two dots move apart on a diagonal; centres start 33 px apart so the rings never touch
  float dx = 7.5f + 14.5f * spread;
  float dy = 15.0f + 29.0f * spread;
  int32_t ring_r = HINT_RING_R + (int32_t)lroundf(3 * spread);
  for (int sgn = -1; sgn <= 1; sgn += 2) {
    int32_t cx = a.x1 + (HINT_CX - HINT_AREA_X) + (int32_t)lroundf(sgn * dx);
    int32_t cy = a.y1 + MID_Y + (int32_t)lroundf(sgn * dy);

    lv_draw_rect_dsc_t dot;                 // finger contact: filled dot
    lv_draw_rect_dsc_init(&dot);
    dot.bg_color = INK;
    dot.bg_opa = (lv_opa_t)(255 * alpha);
    dot.radius = LV_RADIUS_CIRCLE;
    lv_area_t da = { cx - HINT_DOT_R, cy - HINT_DOT_R, cx + HINT_DOT_R, cy + HINT_DOT_R };
    lv_draw_rect(layer, &dot, &da);

    lv_draw_arc_dsc_t ring;                 // soft ring around it
    lv_draw_arc_dsc_init(&ring);
    ring.color = INK;
    ring.opa = (lv_opa_t)(128 * alpha);
    ring.width = 2;
    ring.center.x = cx;
    ring.center.y = cy;
    ring.radius = (uint16_t)ring_r;
    ring.start_angle = 0;
    ring.end_angle = 360;
    lv_draw_arc(layer, &ring);
  }
}

// ---------- status badge ----------
static void update_badge(void) {
  int status = (int)m.pattern + 10 * (int)m.warning;
  if (status == shown_status) return;
  shown_status = status;

  if (m.warning == WARNING_NONE) {
    lv_obj_set_style_text_font(badge_label, &font_stitch_bold_49, 0);
    lv_obj_set_style_text_line_space(badge_label, 0, 0);
    lv_label_set_text(badge_label, machine_status_text(&m));
  } else {
    // two-line warning in smaller letters, lines close together (0.79 line height)
    const lv_font_t *f = &font_stitch_bold_24;
    lv_obj_set_style_text_font(badge_label, f, 0);
    lv_obj_set_style_text_line_space(badge_label, (int32_t)lroundf(24 * 0.79f) - f->line_height, 0);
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
    lv_obj_add_flag(hint_obj, LV_OBJ_FLAG_HIDDEN);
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
    hint_time = 0;                 // start the loop from the beginning
    lv_obj_remove_flag(hint_obj, LV_OBJ_FLAG_HIDDEN);
  }
  was_on = m.is_on;

  handle_touch();
  machine_tick(&m, seconds);

  // pinch hint: advance the loop and redraw the hint layer
  if (hint_shown && m.is_on) {
    hint_time = fmodf(hint_time + seconds, HINT_PERIOD);
    lv_obj_invalidate(hint_obj);
  }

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
  hint_obj = plain_obj(display_obj);
  lv_obj_set_pos(hint_obj, HINT_AREA_X, 0);
  lv_obj_set_size(hint_obj, HINT_AREA_W, SCREEN_H);
  lv_obj_add_event_cb(hint_obj, hint_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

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
  lv_obj_set_style_text_font(digits_label, &font_stitch_regular_91, 0);
  lv_obj_set_style_text_color(digits_label, INK, 0);
  lv_obj_set_style_text_letter_space(digits_label, DIGIT_SPACE, 0);
  const lv_font_t *df = &font_stitch_regular_91;
  lv_obj_set_pos(digits_label, DIGIT_X, (int32_t)DIGIT_BASE - (df->line_height - df->base_line));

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
