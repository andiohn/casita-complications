/*
 * Casita Complications — a Casita reskin with plugin-API complication slots.
 *
 * Top to bottom:
 *   - a top band: three complication slots, one full-width slot, or nothing
 *   - the clock, drawn as vector digits scaled to fill the width, with optional
 *     seconds in the accent colour
 *   - a bottom band: the same three choices
 *
 * PebbleKit JS fills the slots from the user's preferred complications
 * (preferences/complications), from a plugin source the user picked, or from a
 * Home Assistant entity. The watch only draws what it is sent and keeps the
 * last values in persistent storage, so a face opened away from the phone
 * still shows something.
 *
 * Performance:
 *   - one Layer, one update proc; nothing runs between ticks
 *   - seconds off  -> MINUTE_UNIT only
 *   - seconds on   -> one app_timer armed for the next 5 s / 15 s boundary,
 *                     never a per-second wake
 *   - AppMessages write flash and redraw only when a value actually changed
 *   - the clock is a few dozen thick lines, not a font blit per glyph
 */
#include <pebble.h>

#include "digits.h"

// ---------------------------------------------------------------------------
// Tunables
// ---------------------------------------------------------------------------

#define SLOT_COUNT 6
#define SLOT_TEXT_MAX 12
#define SLOT_LABEL_MAX 16
#define NO_FILL (-1)

// 4 bpp, so a square of this side is IMAGE_SIZE_MAX * IMAGE_SIZE_MAX / 2 bytes.
#define IMAGE_SIZE_MAX 64

#define PERSIST_SETTINGS 1
#define PERSIST_SLOTS 2

enum { BAND_THREE = 0, BAND_ONE = 1, BAND_OFF = 2 };
enum { SECONDS_OFF = 0, SECONDS_5 = 1, SECONDS_15 = 2 };

typedef struct {
  bool is_image;
  char text[SLOT_TEXT_MAX];
  char label[SLOT_LABEL_MAX];
  int fill;  // 0..100 for a gauge, NO_FILL for none
} Slot;

typedef struct {
  uint8_t seconds_mode;
  uint8_t top_mode;
  uint8_t bottom_mode;
  uint8_t theme;   // 0 dark, 1 light
  uint8_t accent;  // index into ACCENTS
} Settings;

typedef struct {
  GRect top[3];
  int top_count;
  GRect bottom[3];
  int bottom_count;
  GRect time;
  int label_h;
  int slot_size;
} Layout;

_Static_assert(sizeof(Slot) * SLOT_COUNT <= PERSIST_DATA_MAX_LENGTH, "slots must fit a persist");

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

static Window *s_window;
static Layer *s_canvas;
static Settings s_settings;
static Slot s_slots[SLOT_COUNT];
static GBitmap *s_images[SLOT_COUNT];
static AppTimer *s_seconds_timer;
static char s_time[8];
static char s_seconds[4];
static char s_date[16];

#ifdef PBL_COLOR
static const GColor ACCENTS[] = {
    GColorChromeYellow, GColorOrange,       GColorVividCerulean, GColorIslamicGreen,
    GColorRed,          GColorShockingPink, GColorPurple,        GColorWhite,
};
#define ACCENT_COUNT ((int)(sizeof(ACCENTS) / sizeof(ACCENTS[0])))
#else
#define ACCENT_COUNT 1
#endif

static GColor ink(void) { return s_settings.theme ? GColorBlack : GColorWhite; }
static GColor muted(void) {
  if (s_settings.theme) return GColorDarkGray;
  return PBL_IF_COLOR_ELSE(GColorLightGray, GColorWhite);
}
static GColor accent(void) {
#ifdef PBL_COLOR
  int i = s_settings.accent;
  if (i < 0 || i >= ACCENT_COUNT) i = 0;
  return ACCENTS[i];
#else
  return ink();
#endif
}
static GColor background(void) { return s_settings.theme ? GColorWhite : GColorBlack; }

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

static int band_height(int mode, int h) {
  if (mode == BAND_OFF) return 0;
  return mode == BAND_ONE ? h * 26 / 100 : h * 22 / 100;
}

static void fill_band(GRect band, int mode, GRect *out, int *count, int gap) {
  *count = 0;
  if (mode == BAND_OFF) return;
  if (mode == BAND_ONE) {
    out[0] = band;
    *count = 1;
    return;
  }
  const int w = (band.size.w - gap * 2) / 3;
  for (int i = 0; i < 3; i++) {
    out[i] = GRect(band.origin.x + i * (w + gap), band.origin.y, w, band.size.h);
  }
  out[2].size.w = band.origin.x + band.size.w - out[2].origin.x;
  *count = 3;
}

static Layout layout_for(GRect bounds, int top_mode, int bottom_mode) {
  Layout L;
  memset(&L, 0, sizeof(L));
  const int w = bounds.size.w;
  const int h = bounds.size.h;
  const int margin = PBL_IF_ROUND_ELSE(w / 10, w / 24);
  const int gap = w / 40;
  const int edge = PBL_IF_ROUND_ELSE(h / 14, h / 40);

  L.label_h = h / 15;
  if (L.label_h < 12) L.label_h = 12;
  if (L.label_h > 18) L.label_h = 18;

  const int top_h = band_height(top_mode, h);
  const int bot_h = band_height(bottom_mode, h);

  const GRect top_band = GRect(bounds.origin.x + margin, bounds.origin.y + edge, w - margin * 2,
                               top_h > L.label_h ? top_h - L.label_h : top_h);
  const GRect bot_band = GRect(bounds.origin.x + margin, bounds.origin.y + h - edge - bot_h,
                               w - margin * 2, bot_h > L.label_h ? bot_h - L.label_h : bot_h);

  fill_band(top_band, top_mode, L.top, &L.top_count, gap);
  fill_band(bot_band, bottom_mode, L.bottom, &L.bottom_count, gap);

  // Bitmaps are square, so the slot's shorter side is what the phone should send.
  L.slot_size = 0;
  for (int i = 0; i < L.top_count; i++) {
    const int side = L.top[i].size.w < L.top[i].size.h ? L.top[i].size.w : L.top[i].size.h;
    if (L.slot_size == 0 || side < L.slot_size) L.slot_size = side;
  }
  for (int i = 0; i < L.bottom_count; i++) {
    const int side = L.bottom[i].size.w < L.bottom[i].size.h ? L.bottom[i].size.w : L.bottom[i].size.h;
    if (L.slot_size == 0 || side < L.slot_size) L.slot_size = side;
  }
  if (L.slot_size > IMAGE_SIZE_MAX) L.slot_size = IMAGE_SIZE_MAX;
  if (L.slot_size < 16) L.slot_size = 16;

  const int time_top = bounds.origin.y + edge + top_h;
  const int time_bottom = bounds.origin.y + h - edge - bot_h;
  L.time = GRect(bounds.origin.x + margin, time_top, w - margin * 2,
                 time_bottom > time_top ? time_bottom - time_top : h / 3);
  return L;
}

// ---------------------------------------------------------------------------
// Vector clock
// ---------------------------------------------------------------------------

static const DigitGlyph *glyph_for(char ch) {
  for (int i = 0; i < DIGIT_GLYPH_COUNT; i++) {
    if (DIGIT_GLYPHS[i].ch == ch) return &DIGIT_GLYPHS[i];
  }
  return NULL;
}

/** Width of `text` at cap height h, including the tracking between glyphs. */
static int clock_width(const char *text, int h, int tracking) {
  int n = 0;
  for (const char *p = text; *p; p++) n++;
  if (n <= 0) return 0;
  return (int)(n * h * DIGIT_ADVANCE) + (n - 1) * tracking;
}

/** Draws `text` with its cap height h, top-left at (x, y).
 *
 *  Each stroke is one thick line plus a dot at every joint, so the corners come
 *  out round instead of notched. The stroke width is set once for the whole
 *  string and nothing is allocated. */
static void draw_clock(GContext *ctx, const char *text, int x, int y, int h, int tracking,
                       GColor color) {
  graphics_context_set_stroke_color(ctx, color);
  graphics_context_set_fill_color(ctx, color);
  int thickness = (int)(h * DIGIT_STROKE);
  if (thickness < 2) thickness = 2;
  graphics_context_set_stroke_width(ctx, thickness);
  const int radius = thickness / 2;

  int pen = x;
  for (const char *p = text; *p; p++) {
    const DigitGlyph *glyph = glyph_for(*p);
    if (glyph) {
      for (int i = 0; i < glyph->count; i++) {
        const DigitPolyline *line = &DIGIT_POLYLINES[glyph->first + i];
        if (line->count == 1) {
          const DigitPoint *dot = &DIGIT_POINTS[line->first];
          graphics_fill_circle(ctx, GPoint(pen + (int)(dot->x * h), y + (int)(dot->y * h)),
                               radius);
          continue;
        }
        for (int j = 0; j + 1 < line->count; j++) {
          const DigitPoint *p0 = &DIGIT_POINTS[line->first + j];
          const DigitPoint *p1 = &DIGIT_POINTS[line->first + j + 1];
          const GPoint a = GPoint(pen + (int)(p0->x * h), y + (int)(p0->y * h));
          const GPoint b = GPoint(pen + (int)(p1->x * h), y + (int)(p1->y * h));
          graphics_draw_line(ctx, a, b);
          graphics_fill_circle(ctx, a, radius);
          graphics_fill_circle(ctx, b, radius);
        }
      }
    }
    pen += (int)(h * DIGIT_ADVANCE) + tracking;
  }
  graphics_context_set_stroke_width(ctx, 1);
}

// ---------------------------------------------------------------------------
// Complication slots
// ---------------------------------------------------------------------------

static void draw_label(GContext *ctx, GRect slot, int label_h, const char *label) {
  if (!label || !label[0]) return;
  graphics_context_set_text_color(ctx, muted());
  graphics_draw_text(ctx, label, fonts_get_system_font(FONT_KEY_GOTHIC_14),
                     GRect(slot.origin.x - 4, slot.origin.y + slot.size.h, slot.size.w + 8,
                           label_h),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
}

/** The largest square centred in `rect`. Rings and gauges are drawn in one, so
 *  a slot that is wider than it is tall still gets a circle, not an ellipse. */
static GRect square_in(GRect rect) {
  const int side = rect.size.w < rect.size.h ? rect.size.w : rect.size.h;
  return GRect(rect.origin.x + (rect.size.w - side) / 2, rect.origin.y + (rect.size.h - side) / 2,
               side, side);
}

static void draw_ring(GContext *ctx, GRect slot) {
  GRect disc = square_in(slot);
  graphics_context_set_stroke_color(ctx, muted());
  graphics_draw_circle(ctx, grect_center_point(&disc), disc.size.w / 2 - 1);
}

static void draw_gauge(GContext *ctx, GRect slot, int fill) {
  const GRect disc = square_in(slot);
  const int thickness = disc.size.w / 10 + 1;
  graphics_context_set_fill_color(ctx, s_settings.theme ? GColorLightGray : GColorDarkGray);
  graphics_fill_radial(ctx, disc, GOvalScaleModeFitCircle, thickness, 0, TRIG_MAX_ANGLE);
  graphics_context_set_fill_color(ctx, accent());
  graphics_fill_radial(ctx, disc, GOvalScaleModeFitCircle, thickness, 0,
                       TRIG_MAX_ANGLE * fill / 100);
}

static void draw_value(GContext *ctx, GRect slot, int label_h, const Slot *value) {
  if (value->fill >= 0) {
    draw_gauge(ctx, slot, value->fill);
  } else {
    draw_ring(ctx, slot);
  }
  const GRect disc = square_in(slot);
  const int thickness = disc.size.w / 10 + 1;
  const bool big = disc.size.w >= 56;
  graphics_context_set_text_color(ctx, ink());
  graphics_draw_text(ctx, value->text,
                     fonts_get_system_font(big ? FONT_KEY_GOTHIC_24_BOLD : FONT_KEY_GOTHIC_18_BOLD),
                     GRect(disc.origin.x + thickness, disc.origin.y + disc.size.h / 2 - (big ? 17 : 13),
                           disc.size.w - thickness * 2, big ? 28 : 22),
                     GTextOverflowModeFill, GTextAlignmentCenter, NULL);
  draw_label(ctx, slot, label_h, value->label);
}

static void draw_image(GContext *ctx, GRect slot, int label_h, GBitmap *image, const char *label) {
  draw_ring(ctx, slot);
  if (image) {
    const GRect disc = square_in(slot);
    const GSize size = gbitmap_get_bounds(image).size;
    const GRect frame = GRect(disc.origin.x + (disc.size.w - size.w) / 2,
                              disc.origin.y + (disc.size.h - size.h) / 2, size.w, size.h);
    // GCompOpAssign would paint the bitmap's transparent ground as black.
    graphics_context_set_compositing_mode(ctx, GCompOpSet);
    graphics_draw_bitmap_in_rect(ctx, image, frame);
    graphics_context_set_compositing_mode(ctx, GCompOpAssign);
  }
  draw_label(ctx, slot, label_h, label);
}

/** The full-width form: a ring on the left, the value and label beside it, and
 *  a gauge bar along the bottom so the wide slot is not mostly empty. */
static void draw_wide(GContext *ctx, GRect box, int label_h, const Slot *value, GBitmap *image) {
  const int bar_h = 4;
  const int disc = box.size.h - bar_h - 2;
  const GRect disc_box = GRect(box.origin.x, box.origin.y, disc, disc);
  const int text_x = disc_box.origin.x + disc + 8;
  const int text_w = box.origin.x + box.size.w - text_x;

  if (image) {
    draw_image(ctx, disc_box, 0, image, NULL);
  } else if (value->fill >= 0) {
    draw_gauge(ctx, disc_box, value->fill);
  } else {
    draw_ring(ctx, disc_box);
  }

  if (!image && value->text[0]) {
    graphics_context_set_text_color(ctx, ink());
    graphics_draw_text(ctx, value->text, fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD),
                       GRect(text_x, box.origin.y + disc / 2 - 20, text_w, 30),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  }
  if (value->label[0]) {
    graphics_context_set_text_color(ctx, muted());
    graphics_draw_text(ctx, value->label, fonts_get_system_font(FONT_KEY_GOTHIC_14),
                       GRect(text_x, box.origin.y + disc / 2 + 8, text_w, label_h),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
  }

  if (value->fill >= 0) {
    const GRect track = GRect(box.origin.x, box.origin.y + box.size.h - bar_h, box.size.w, bar_h);
    graphics_context_set_fill_color(ctx, s_settings.theme ? GColorLightGray : GColorDarkGray);
    graphics_fill_rect(ctx, track, 0, GCornerNone);
    graphics_context_set_fill_color(ctx, accent());
    graphics_fill_rect(ctx,
                       GRect(track.origin.x, track.origin.y, track.size.w * value->fill / 100, bar_h),
                       0, GCornerNone);
  }
}

static void draw_slot(GContext *ctx, GRect rect, int label_h, int index, bool wide) {
  const Slot *slot = &s_slots[index];
  if (wide) {
    draw_wide(ctx, rect, label_h, slot, slot->is_image ? s_images[index] : NULL);
    return;
  }
  if (slot->is_image) {
    draw_image(ctx, rect, label_h, s_images[index], slot->label);
  } else if (slot->text[0] || slot->label[0]) {
    draw_value(ctx, rect, label_h, slot);
  }
}

// ---------------------------------------------------------------------------
// Face
// ---------------------------------------------------------------------------

static void update_face(Layer *layer, GContext *ctx) {
  const GRect bounds = layer_get_bounds(layer);
  const bool seconds_on = s_settings.seconds_mode != SECONDS_OFF;
  const Layout L = layout_for(bounds, s_settings.top_mode, s_settings.bottom_mode);
  graphics_context_set_antialiased(ctx, true);

  for (int i = 0; i < L.top_count; i++) {
    draw_slot(ctx, L.top[i], L.label_h, i, L.top_count == 1);
  }
  for (int i = 0; i < L.bottom_count; i++) {
    draw_slot(ctx, L.bottom[i], L.label_h, 3 + i, L.bottom_count == 1);
  }

  // Clock: scale the vector digits so the whole string fills the band width,
  // then centre the block vertically. The date sits under it.
  const int date_h = L.time.size.h >= 70 ? 18 : 14;
  const int clock_band = L.time.size.h - date_h;
  char full[12];
  snprintf(full, sizeof(full), "%s%s", s_time, seconds_on ? s_seconds : "");
  const int tracking = 2;
  int h = clock_band;
  // Shrink until the string fits the band width (the colon is narrower, so the
  // estimate is refined by measuring the real string).
  while (h > 8 && clock_width(full, h, tracking) > L.time.size.w) h--;
  if (h < 8) h = 8;
  const int width = clock_width(full, h, tracking);
  const int x = L.time.origin.x + (L.time.size.w - width) / 2;
  const int y = L.time.origin.y + (clock_band - h) / 2;

  if (seconds_on) {
    draw_clock(ctx, s_time, x, y, h, tracking, ink());
    draw_clock(ctx, s_seconds, x + clock_width(s_time, h, tracking) + tracking, y, h, tracking,
               accent());
  } else {
    draw_clock(ctx, s_time, x, y, h, tracking, ink());
  }

  graphics_context_set_text_color(ctx, muted());
  graphics_draw_text(ctx, s_date, fonts_get_system_font(FONT_KEY_GOTHIC_14),
                     GRect(L.time.origin.x, L.time.origin.y + L.time.size.h - date_h,
                           L.time.size.w, date_h),
                     GTextOverflowModeFill, GTextAlignmentCenter, NULL);
}

// ---------------------------------------------------------------------------
// Time
// ---------------------------------------------------------------------------

static void set_time(struct tm *now) {
  strftime(s_time, sizeof(s_time), clock_is_24h_style() ? "%H:%M" : "%I:%M", now);
  strftime(s_seconds, sizeof(s_seconds), "%S", now);
  strftime(s_date, sizeof(s_date), "%a %d %b", now);
}

static int seconds_step(void) {
  if (s_settings.seconds_mode == SECONDS_5) return 5;
  if (s_settings.seconds_mode == SECONDS_15) return 15;
  return 0;
}

static void seconds_timer_cb(void *data) {
  (void)data;
  s_seconds_timer = NULL;
  const int step = seconds_step();
  if (step == 0) return;
  const time_t now = time(NULL);
  set_time(localtime(&now));
  if (s_canvas) layer_mark_dirty(s_canvas);
  // Re-arm for the next boundary rather than waking every second.
  int wait = (step - (int)(now % step)) * 1000;
  if (wait <= 0) wait = step * 1000;
  s_seconds_timer = app_timer_register(wait, seconds_timer_cb, NULL);
}

static void seconds_timer_restart(void) {
  if (s_seconds_timer) {
    app_timer_cancel(s_seconds_timer);
    s_seconds_timer = NULL;
  }
  const int step = seconds_step();
  if (step == 0) return;
  const time_t now = time(NULL);
  int wait = (step - (int)(now % step)) * 1000;
  if (wait <= 0) wait = step * 1000;
  s_seconds_timer = app_timer_register(wait, seconds_timer_cb, NULL);
}

static void tick(struct tm *now, TimeUnits units_changed) {
  (void)units_changed;
  set_time(now);
  if (s_canvas) layer_mark_dirty(s_canvas);
}

// ---------------------------------------------------------------------------
// Settings + messages
// ---------------------------------------------------------------------------

static void settings_defaults(void) {
  s_settings.seconds_mode = SECONDS_OFF;
  s_settings.top_mode = BAND_THREE;
  s_settings.bottom_mode = BAND_THREE;
  s_settings.theme = 0;
  s_settings.accent = 0;
}

static void settings_load(void) {
  settings_defaults();
  if (persist_exists(PERSIST_SETTINGS) &&
      persist_get_size(PERSIST_SETTINGS) == (int)sizeof(Settings)) {
    persist_read_data(PERSIST_SETTINGS, &s_settings, sizeof(Settings));
  }
  if (persist_exists(PERSIST_SLOTS) && persist_get_size(PERSIST_SLOTS) == (int)sizeof(s_slots)) {
    persist_read_data(PERSIST_SLOTS, s_slots, sizeof(s_slots));
  }
}

static int tuple_int(const Tuple *t) {
  switch (t->type) {
    case TUPLE_INT:
      if (t->length == 1) return t->value->int8;
      if (t->length == 2) return t->value->int16;
      return (int)t->value->int32;
    case TUPLE_UINT:
      if (t->length == 1) return t->value->uint8;
      if (t->length == 2) return t->value->uint16;
      return (int)t->value->uint32;
    case TUPLE_CSTRING: {
      const char *s = t->value->cstring;
      const bool negative = *s == '-';
      if (negative) s++;
      int value = 0;
      while (*s >= '0' && *s <= '9') value = value * 10 + (*s++ - '0');
      return negative ? -value : value;
    }
    default:
      return 0;
  }
}

static void copy_field(DictionaryIterator *iter, uint32_t key, char *out, size_t size) {
  Tuple *tuple = dict_find(iter, key);
  if (tuple && tuple->type == TUPLE_CSTRING) snprintf(out, size, "%s", tuple->value->cstring);
}

static void clear_image(int slot) {
  if (s_images[slot]) {
    gbitmap_destroy(s_images[slot]);
    s_images[slot] = NULL;
  }
}

static void set_image(int slot, const Tuple *width, const Tuple *height, const Tuple *palette,
                      const Tuple *pixels) {
  const GSize size = GSize(width->value->int32, height->value->int32);
  if (size.w <= 0 || size.h <= 0 || size.w > IMAGE_SIZE_MAX || size.h > IMAGE_SIZE_MAX) return;
  clear_image(slot);
  // The palette outlives the call, so the bitmap owns a copy of it.
  uint8_t *owned_palette = malloc(palette->length);
  if (!owned_palette) return;
  memcpy(owned_palette, palette->value->data, palette->length);
  GBitmap *bitmap =
      gbitmap_create_blank_with_palette(size, GBitmapFormat4BitPalette, (GColor *)owned_palette, true);
  if (!bitmap) {
    free(owned_palette);
    return;
  }
  // Rows are padded to ceil(width / 2) on the wire, but to whatever the watch wants in memory.
  const uint16_t wire_stride = (size.w + 1) / 2;
  const uint16_t stride = gbitmap_get_bytes_per_row(bitmap);
  uint8_t *data = gbitmap_get_data(bitmap);
  for (int row = 0; row < size.h; row++) {
    const uint32_t offset = row * wire_stride;
    if (offset + wire_stride > pixels->length) break;
    memcpy(data + row * stride, pixels->value->data + offset, wire_stride);
  }
  s_images[slot] = bitmap;
}

static void send_image_size(void) {
  const Layout L = layout_for(layer_get_bounds(s_canvas), s_settings.top_mode,
                              s_settings.bottom_mode);
  int size = L.slot_size;
  if (size <= 0) size = 40;
  DictionaryIterator *out;
  if (app_message_outbox_begin(&out) != APP_MSG_OK) return;
  dict_write_int(out, MESSAGE_KEY_IMAGE_SIZE, &size, sizeof(int), true);
  // Also nudge the phone to re-read its Home Assistant entities.
  dict_write_uint8(out, MESSAGE_KEY_REFRESH, 1);
  app_message_outbox_send();
}

static void inbox_received(DictionaryIterator *iter, void *context) {
  (void)context;
  // PKJS is restarted whenever the phone reconnects, and comes back not knowing the slot size.
  if (dict_find(iter, MESSAGE_KEY_HELLO)) {
    send_image_size();
    return;
  }

  bool changed = false;
  Tuple *t = dict_find(iter, MESSAGE_KEY_SECONDS_MODE);
  if (t) {
    uint8_t v = (uint8_t)tuple_int(t);
    if (v > SECONDS_15) v = SECONDS_OFF;
    if (v != s_settings.seconds_mode) {
      s_settings.seconds_mode = v;
      changed = true;
      seconds_timer_restart();
    }
  }
  t = dict_find(iter, MESSAGE_KEY_TOP_MODE);
  if (t) {
    uint8_t v = (uint8_t)tuple_int(t);
    if (v > BAND_OFF) v = BAND_THREE;
    if (v != s_settings.top_mode) {
      s_settings.top_mode = v;
      changed = true;
    }
  }
  t = dict_find(iter, MESSAGE_KEY_BOTTOM_MODE);
  if (t) {
    uint8_t v = (uint8_t)tuple_int(t);
    if (v > BAND_OFF) v = BAND_THREE;
    if (v != s_settings.bottom_mode) {
      s_settings.bottom_mode = v;
      changed = true;
    }
  }
  t = dict_find(iter, MESSAGE_KEY_THEME);
  if (t) {
    const uint8_t v = (uint8_t)tuple_int(t);
    if (v != s_settings.theme) {
      s_settings.theme = v;
      changed = true;
      window_set_background_color(s_window, background());
    }
  }
  t = dict_find(iter, MESSAGE_KEY_ACCENT);
  if (t) {
    const uint8_t v = (uint8_t)tuple_int(t);
    if (v != s_settings.accent) {
      s_settings.accent = v;
      changed = true;
    }
  }

  Tuple *slot_tuple = dict_find(iter, MESSAGE_KEY_SLOT_INDEX);
  if (slot_tuple) {
    const int index = tuple_int(slot_tuple);
    if (index >= 0 && index < SLOT_COUNT) {
      Slot *slot = &s_slots[index];
      Tuple *pixels = dict_find(iter, MESSAGE_KEY_ICON_PIXELS);
      if (pixels) {
        Tuple *width = dict_find(iter, MESSAGE_KEY_ICON_WIDTH);
        Tuple *height = dict_find(iter, MESSAGE_KEY_ICON_HEIGHT);
        Tuple *palette = dict_find(iter, MESSAGE_KEY_ICON_PALETTE);
        if (width && height && palette) set_image(index, width, height, palette, pixels);
        slot->is_image = true;
        copy_field(iter, MESSAGE_KEY_SLOT_LABEL, slot->label, sizeof(slot->label));
      } else {
        clear_image(index);
        slot->is_image = false;
        Tuple *fill = dict_find(iter, MESSAGE_KEY_SLOT_FILL);
        slot->fill = fill ? tuple_int(fill) : NO_FILL;
        if (slot->fill < NO_FILL) slot->fill = NO_FILL;
        if (slot->fill > 100) slot->fill = 100;
        copy_field(iter, MESSAGE_KEY_SLOT_TEXT, slot->text, sizeof(slot->text));
        copy_field(iter, MESSAGE_KEY_SLOT_LABEL, slot->label, sizeof(slot->label));
      }
      changed = true;
    }
  }

  if (changed) {
    persist_write_data(PERSIST_SETTINGS, &s_settings, sizeof(Settings));
    persist_write_data(PERSIST_SLOTS, s_slots, sizeof(s_slots));
    if (s_canvas) layer_mark_dirty(s_canvas);
  }
}

// ---------------------------------------------------------------------------
// App
// ---------------------------------------------------------------------------

static void window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_canvas = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_canvas, update_face);
  layer_add_child(root, s_canvas);
  send_image_size();
}

static void window_unload(Window *window) {
  (void)window;
  layer_destroy(s_canvas);
  s_canvas = NULL;
  for (int i = 0; i < SLOT_COUNT; i++) clear_image(i);
}

static void init(void) {
  settings_load();
  s_window = window_create();
  window_set_background_color(s_window, background());
  window_set_window_handlers(s_window, (WindowHandlers){
                                          .load = window_load,
                                          .unload = window_unload,
                                      });
  app_message_register_inbox_received(inbox_received);
  // A 64 px bitmap is 2 KB of pixels; the watch only sends small messages back.
  app_message_open(app_message_inbox_size_maximum(), 256);
  tick_timer_service_subscribe(MINUTE_UNIT, tick);
  const time_t now = time(NULL);
  set_time(localtime(&now));
  window_stack_push(s_window, true);
  seconds_timer_restart();
}

static void deinit(void) {
  if (s_seconds_timer) app_timer_cancel(s_seconds_timer);
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
