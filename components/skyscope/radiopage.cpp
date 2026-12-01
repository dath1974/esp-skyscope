// The radio's page on the glass (hearing.h, spectrum.h): how well the Skyscope's own radio hears, for setting up a
// stick and its antenna with something to go by, and for trying one antenna or place against another. The menu's Radio
// opens it, on a Skyscope with a radio; while it is open the screen stays on, so it can be watched while the stick is
// moved about.
//
// - Its head: Close, and Mark, which keeps what came before to set against what comes after. A new gain marks too.
// - The gain, on every tab: down, up, or the tuner's own, heard at once and kept as the setting.
// - Hearing: messages a second, the noise floor and the aircraft heard of those an exchange lists nearby; the last
//   minute of messages and of the noise as charts, with the marks on them; and before and since the mark side by side.
// - Spectrum: the 2 MHz around 1090 MHz as a line and a waterfall (interference stands out as a narrow line, noise from
//   everywhere as a lifted floor), and how loud the samples are, with how many hit the stick's ends.
// - Details: everything else the radio counts.
//
// Each chart is one object that draws itself: a new second or line tells LVGL of that one box, not of a bar each.
#include "skyscope.h"

#include "colors.h"
#include "hearing.h"
#include "spectrum.h"
#include "ui.h"
#include "widgets.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <esp_heap_caps.h>

#include <cmath>
#include <cstring>

namespace esphome::skyscope {
static const char *const TAG = "skyscope.radiopage";
using namespace widgets;

#ifdef USE_SKYSCOPE_RADIO
namespace {
namespace h = sky::hearing;
namespace sp = sky::spectrum;
constexpr uint32_t REFRESH_MS = 1000;  // a second on the charts
const char *const TAB_NAMES[Skyscope::RADIO_TABS] = {"Hearing", "Spectrum", "Details"};
// The Details tab's small tiles, three to a row, in order; their values are set by refresh_radio_page_.
const char *const ROWS[] = {"Loudest, minute",    "Above the noise", "Messages, minute",
                            "Starts a second",    "Failed a second", "Unknown a second",
                            "Positions",          "Bad positions",   "Farthest, minute",
                            "Heard within 25 NM", "Within 50 NM",    "Within 100 NM",
                            "Samples a second",   "Dropped",         "USB errors"};
constexpr size_t ROW_COUNT = sizeof(ROWS) / sizeof(ROWS[0]);
static_assert(ROW_COUNT <= Skyscope::RADIO_ROWS, "room for every row");
// The spectrum line's scale, about its floor: a little under it to this far over it.
constexpr float LINE_UNDER_DB = 4.0f, LINE_OVER_DB = 30.0f;

// A chart's bars, drawn over its object: the newest at the right, `slots` across; a mark as a thin line in the ink.
void draw_bars(lv_event_t *e) {
  const auto *bars = static_cast<const Skyscope::RadioBars *>(lv_event_get_user_data(e));
  lv_obj_t *obj = lv_event_get_current_target_obj(e);
  lv_layer_t *layer = lv_event_get_layer(e);
  lv_area_t box;
  lv_obj_get_content_coords(obj, &box);
  const int wide = lv_area_get_width(&box), slots = std::max(1, bars->slots);
  const int gap = slots <= 64 ? std::max(1, ui::px(2)) : 0;
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.bg_color = lv_color_hex(bars->color);
  dsc.radius = slots <= 64 ? std::max(1, ui::px(1)) : 0;
  lv_draw_rect_dsc_t mark;
  lv_draw_rect_dsc_init(&mark);
  mark.bg_color = lv_color_hex(bars->mark_color);
  mark.bg_opa = LV_OPA_COVER;
  const size_t n = bars->tall.size();
  for (size_t i = 0; i < n; ++i) {
    const int slot = slots - (int) (n - i);
    const int x1 = box.x1 + slot * wide / slots, x2 = box.x1 + (slot + 1) * wide / slots - 1 - gap;
    if (i < bars->marks.size() && bars->marks[i]) {
      lv_area_t line{x1, box.y1, x1 + std::max(0, ui::px(1)), box.y2};
      lv_draw_rect(layer, &mark, &line);
    }
    if (bars->tall[i] <= 0) continue;
    lv_area_t bar{x1, box.y2 - bars->tall[i] + 1, std::max(x1, x2), box.y2};
    dsc.bg_opa = bars->opa[i];
    lv_draw_rect(layer, &dsc, &bar);
  }
}
}  // namespace
#endif

void Skyscope::open_radio_page_() {
#ifdef USE_SKYSCOPE_RADIO
  if (radio_page_ || !radio_) return;
  menu_settings_ = menu_ ? menu_settings_ : settings_;  // the keys' colors (menu.cpp button_)
  const Chrome c = chrome_for_(menu_settings_);
  const int tall = ui::mm(7.5f);
  radio_page_ = plain(lv_screen_active());
  lv_obj_set_size(radio_page_, width_, height_);
  lv_obj_set_style_bg_color(radio_page_, lv_color_hex(c.card), 0);
  lv_obj_set_style_bg_opa(radio_page_, LV_OPA_COVER, 0);
  ui::pad_page(radio_page_, ui::mm(1));
  lv_obj_set_flex_flow(radio_page_, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(radio_page_, ui::mm(0.6f), 0);
  lv_obj_add_flag(radio_page_, LV_OBJ_FLAG_CLICKABLE);  // nothing under it is touched
  auto on_tap = [this](lv_obj_t *key, int what) {
    lv_obj_set_user_data(key, (void *) (intptr_t) what);
    lv_obj_add_event_cb(key, [](lv_event_t *e) {
      auto *self = static_cast<Skyscope *>(lv_event_get_user_data(e));
      const int what = (int) (intptr_t) lv_obj_get_user_data(lv_event_get_current_target_obj(e));
      self->defer([self, what]() { self->radio_key_(what); });
    }, LV_EVENT_CLICKED, this);
  };
  auto row_of = [&](lv_obj_t *parent) {
    lv_obj_t *row = plain(parent);
    lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, ui::mm(1), 0);
    return row;
  };

  // Close, the title, Mark.
  lv_obj_t *head = row_of(radio_page_);
  on_tap(button_(head, "Close", LV_SIZE_CONTENT, tall), RADIO_CLOSE);
  lv_obj_t *title = text(head, ui::fonts.title, c.ink, "Radio");
  lv_obj_set_flex_grow(title, 1);
  lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
  radio_mark_ = button_(head, "Mark", LV_SIZE_CONTENT, tall);
  on_tap(radio_mark_, RADIO_MARK);

  // The tabs, an equal share each.
  lv_obj_t *tabs = row_of(radio_page_);
  lv_obj_set_style_pad_column(tabs, ui::mm(0.8f), 0);
  for (int t = 0; t < RADIO_TABS; ++t) {
    radio_tabs_[t] = button_(tabs, TAB_NAMES[t], 0, ui::mm(6.5f));
    lv_obj_set_flex_grow(radio_tabs_[t], 1);
    on_tap(radio_tabs_[t], RADIO_TAB + t);
  }

  // The gain: down, what it is, up, and the tuner's own.
  lv_obj_t *gain = row_of(radio_page_);
  on_tap(button_(gain, nullptr, tall, tall, ARROW_LEFT), RADIO_DOWN);
  radio_gain_ = text(gain, ui::fonts.label, c.ink, "");
  lv_obj_set_flex_grow(radio_gain_, 1);
  lv_obj_set_style_text_align(radio_gain_, LV_TEXT_ALIGN_CENTER, 0);
  on_tap(button_(gain, nullptr, tall, tall, ARROW_RIGHT), RADIO_UP);
  on_tap(button_(gain, "Automatic", LV_SIZE_CONTENT, tall), RADIO_AUTO);

  // The tabs' bodies, one shown at a time, each the rest of the page.
  for (lv_obj_t *&body : radio_bodies_) {
    body = lv_obj_create(radio_page_);
    lv_obj_remove_style_all(body);
    lv_obj_set_width(body, lv_pct(100));
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body, ui::mm(0.6f), 0);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_ACTIVE);
  }
  lv_obj_update_layout(radio_page_);
  const int content = lv_obj_get_content_width(radio_page_);
  auto small_line = [&](lv_obj_t *parent, uint32_t color) {
    lv_obj_t *l = text(parent, ui::fonts.small, color, "");
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    return l;
  };
  // A chart: what it shows over it, and the object that draws it.
  auto chart = [&](lv_obj_t *parent, lv_obj_t *&caption, RadioBars &bars, uint32_t color, int slots, float high_mm) {
    lv_obj_t *box_of = plain(parent);
    lv_obj_set_size(box_of, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(box_of, 1);
    lv_obj_set_flex_flow(box_of, LV_FLEX_FLOW_COLUMN);
    caption = small_line(box_of, c.muted);
    lv_obj_t *box = plain(box_of);
    lv_obj_set_size(box, lv_pct(100), ui::mm(high_mm));
    bars = RadioBars{};
    bars.color = color;
    bars.mark_color = c.ink;
    bars.slots = slots;
    lv_obj_add_event_cb(box, draw_bars, LV_EVENT_DRAW_MAIN, &bars);
    return box;
  };

  // ---- Hearing.
  lv_obj_t *hearing = radio_bodies_[0];
  radio_line_ = small_line(hearing, c.muted);
  lv_obj_set_style_text_align(radio_line_, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_t *tiles = row_of(hearing);
  lv_obj_set_style_pad_column(tiles, ui::mm(0.8f), 0);
  for (size_t i = 0; i < 3; ++i) {
    lv_obj_t *tile = plain(tiles);
    lv_obj_set_size(tile, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(tile, 1);
    lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(tile, lv_color_hex(c.ink), 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_10, 0);
    lv_obj_set_style_radius(tile, ui::mm(1.4f), 0);
    lv_obj_set_style_pad_ver(tile, ui::mm(0.6f), 0);
    radio_values_[i] = text(tile, ui::fonts.title, i == 0 ? c.accent : c.ink, "");
    radio_captions_[i] = text(tile, ui::fonts.small, c.muted, "");
  }
  lv_obj_t *charts = row_of(hearing);
  lv_obj_set_style_pad_column(charts, ui::mm(1.5f), 0);
  radio_msg_chart_ = chart(charts, radio_msg_caption_, radio_msg_bars_, c.accent, (int) h::History::SECONDS, 8);
  radio_noise_chart_ = chart(charts, radio_noise_caption_, radio_noise_bars_, c.ink, (int) h::History::SECONDS, 8);
  // Before and since the mark: a line saying which, then a table of a heading row and a row each.
  radio_compare_ = small_line(hearing, c.muted);
  const int label_wide = content * 18 / 100, cell_wide = (content - label_wide) / h::COLUMNS;
  for (int r = 0; r < 3; ++r) {
    lv_obj_t *row = row_of(hearing);
    lv_obj_set_style_pad_column(row, 0, 0);
    for (int col = 0; col <= h::COLUMNS; ++col) {
      lv_obj_t *cell = text(row, r == 0 ? ui::fonts.small : ui::fonts.label, r == 0 || col == 0 ? c.muted : c.ink, "");
      lv_obj_set_width(cell, col == 0 ? label_wide : cell_wide);
      lv_obj_set_style_text_align(cell, col == 0 ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER, 0);
      lv_label_set_long_mode(cell, LV_LABEL_LONG_DOT);
      if (r == 0 && col > 0) lv_label_set_text(cell, h::COLUMN_NAMES[col - 1]);
      radio_cells_[r][col] = cell;
    }
  }

  // ---- Spectrum.
  lv_obj_t *spectrum = radio_bodies_[1];
  radio_spectrum_ = chart(spectrum, radio_spectrum_caption_, radio_spectrum_bars_, c.accent, sp::BINS, 10);
  lv_obj_set_width(lv_obj_get_parent(radio_spectrum_), lv_pct(100));
  // The waterfall: the newest line at the top, a pixel row each, as wide as the page.
  radio_fall_wide_ = content;
  radio_fall_tall_ = ui::mm(16);
  const size_t pixels = (size_t) radio_fall_wide_ * radio_fall_tall_;
  radio_fall_pixels_ = static_cast<uint16_t *>(heap_caps_malloc(pixels * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (radio_fall_pixels_) {
    const uint16_t ground = lv_color_to_u16(lv_color_hex(c.card));
    for (size_t i = 0; i < pixels; ++i) radio_fall_pixels_[i] = ground;
    radio_fall_ = lv_canvas_create(spectrum);
    lv_canvas_set_buffer(radio_fall_, radio_fall_pixels_, radio_fall_wide_, radio_fall_tall_, LV_COLOR_FORMAT_RGB565);
  }
  lv_obj_t *ends = row_of(spectrum);
  lv_obj_set_flex_align(ends, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  for (const char *mhz : {"1089 MHz", "1090", "1091 MHz"}) text(ends, ui::fonts.small, c.muted, mhz);
  radio_levels_ = chart(spectrum, radio_levels_caption_, radio_level_bars_, c.ink, sp::LEVELS, 7);
  lv_obj_set_width(lv_obj_get_parent(radio_levels_), lv_pct(100));
  radio_levels_hint_ = small_line(spectrum, c.muted);
  lv_label_set_long_mode(radio_levels_hint_, LV_LABEL_LONG_WRAP);

  // ---- Details: small tiles, three to a row, the value over what it is. A third of the width each, less the gaps:
  // a share by percent or by growing kept them all on one line.
  lv_obj_t *details = radio_bodies_[2];
  lv_obj_set_flex_flow(details, LV_FLEX_FLOW_ROW_WRAP);
  const int gap = ui::mm(0.6f), third = (content - 2 * gap) / 3;
  lv_obj_set_style_pad_column(details, gap - 1, 0);  // a pixel spare for rounding
  for (size_t i = 0; i < ROW_COUNT; ++i) {
    lv_obj_t *cell = plain(details);
    lv_obj_set_size(cell, third, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(cell, lv_color_hex(c.ink), 0);
    lv_obj_set_style_bg_opa(cell, LV_OPA_10, 0);
    lv_obj_set_style_radius(cell, ui::mm(1), 0);
    lv_obj_set_style_pad_ver(cell, ui::mm(0.4f), 0);
    radio_rows_[i] = text(cell, ui::fonts.label, c.ink, "");
    text(cell, ui::fonts.small, c.muted, ROWS[i]);
  }

  radio_history_.clear();
  radio_trial_.clear();
  radio_mark_due_ = false;
  radio_snapshot_at_ = 0;
  radio_page_at_ = 0;
  radio_spectrum_seq_ = 0;
  {
    std::lock_guard<std::mutex> guard(lock_);
    shared_.radio_page = true;
  }
  show_radio_tab_(0);
  ESP_LOGD(TAG, "Opened");
#endif
}

void Skyscope::show_radio_tab_(int tab) {
#ifdef USE_SKYSCOPE_RADIO
  if (!radio_page_) return;
  radio_tab_ = tab;
  const Chrome c = chrome_for_(menu_settings_);
  for (int t = 0; t < RADIO_TABS; ++t) {
    // The tab shown filled with the accent, as a primary key.
    lv_obj_set_style_bg_color(radio_tabs_[t], lv_color_hex(t == tab ? c.accent : c.ink), 0);
    lv_obj_set_style_bg_opa(radio_tabs_[t], t == tab ? LV_OPA_COVER : LV_OPA_20, 0);
    set_color(lv_obj_get_child(radio_tabs_[t], 0), t == tab ? c.card : c.ink);
    set_hidden(radio_bodies_[t], t != tab);
  }
  // The spectrum costs the demodulator a little: worked out only while it is shown.
  radio_->set_analyzing(tab == 1);
  radio_page_at_ = 0;
  refresh_radio_page_();
#endif
}

// A key of the page (RadioKey): a tab, Mark, the gain a step down or up or the tuner's own, or Close.
void Skyscope::radio_key_(int what) {
#ifdef USE_SKYSCOPE_RADIO
  if (!radio_page_) return;
  if (what == RADIO_CLOSE) {
    close_radio_page_();
    return;
  }
  if (what >= RADIO_TAB) {
    show_radio_tab_(what - RADIO_TAB);
    return;
  }
  if (what == RADIO_MARK) {
    radio_mark_due_ = true;
    ESP_LOGI(TAG, "Marked");
    return;
  }
  Settings s = settings_;
  s.radio_gain = what == RADIO_AUTO ? sky::hearing::AUTO : sky::hearing::stepped(settings_.radio_gain, what);
  if (s.radio_gain == settings_.radio_gain) return;
  ESP_LOGI(TAG, "Gain %s, from the radio's page", sky::hearing::gain_words(s.radio_gain).c_str());
  use_settings_(s);
  // A menu open under the page would put the old gain back with its Save: it has the new one too.
  if (menu_) {
    menu_settings_.radio_gain = s.radio_gain;
    refresh_menu_();
  }
  set_label(radio_gain_, "Gain " + sky::hearing::gain_words(s.radio_gain));
  // A new gain is a change to compare, as Mark is.
  radio_mark_due_ = true;
#endif
}

void Skyscope::refresh_radio_page_() {
#ifdef USE_SKYSCOPE_RADIO
  if (!radio_page_) return;
  const uint32_t now = millis();
  if (radio_tab_ == 1) refresh_radio_spectrum_();
  if (radio_page_at_ && now - radio_page_at_ < REFRESH_MS) return;
  radio_page_at_ = now | 1;
  const Chrome c = chrome_for_(menu_settings_);
  const Radio::Stats st = radio_->stats();
  h::Snapshot snap;
  snap.ms = now;
  snap.samples = st.samples;
  snap.preambles = st.preambles;
  snap.messages = st.messages;
  snap.rejected = st.rejected;
  snap.unknown = st.unknown;
  snap.noise = st.noise;
  snap.peak = st.signal_peak;
  snap.mean = st.signal_mean;

  // The aircraft heard set against those an exchange lists nearby, and the farthest placed.
  std::vector<h::Online> online;
  uint32_t online_at;
  {
    std::lock_guard<std::mutex> guard(lock_);
    online = shared_.online_near;
    online_at = shared_.online_at;
  }
  // A list over two asks old says nothing of now.
  const bool listed = online_at && now - online_at < 2 * h::ASK_EVERY_MS + 10000;
  const h::Coverage cover = h::cover(listed ? online : std::vector<h::Online>{}, radio_->heard());
  float farthest = -1;
  if (settings_.located)
    for (const feed::Flight &f : radio_->flights(now))
      farthest = std::max(farthest, (float) (geo::meters_between(settings_.lat, settings_.lon, f.lat, f.lon) / 1852.0));

  // The first look only sets where the counting starts: a second needs two.
  if (radio_snapshot_at_) {
    h::Second s = h::between(radio_snapshot_, snap);
    s.gain = settings_.radio_gain;
    s.online = listed ? cover.online[h::BANDS - 1] : -1;
    s.online_heard = cover.heard[h::BANDS - 1];
    s.farthest_nm = farthest;
    if (radio_mark_due_) {
      radio_mark_due_ = false;
      s.mark = true;
      radio_trial_.mark();
    }
    radio_history_.add(s);
    radio_trial_.add(s);
  }
  radio_snapshot_ = snap;
  radio_snapshot_at_ = now | 1;
  const h::Second *last = radio_history_.last();
  set_label(radio_gain_, "Gain " + h::gain_words(settings_.radio_gain));

  // ---- Hearing. The line: what the radio is doing, and anything wrong with its stream.
  std::string line = st.state;
  if (st.streaming) line += std::string(" \xC2\xB7 ") + st.tuner;
  if (st.dropped_bytes) line += " \xC2\xB7 " + std::to_string(st.dropped_bytes / 1024) + " KB dropped";
  if (st.transfer_errors) line += " \xC2\xB7 " + std::to_string(st.transfer_errors) + " USB errors";
  set_label(radio_line_, line);
  const bool listening = st.streaming && last;
  set_label(radio_values_[0], listening ? h::rate_words(last->messages) : "-");
  set_label(radio_captions_[0], "Messages a second");
  set_label(radio_values_[1], listening ? h::db_words(last->noise_db) : "-");
  set_label(radio_captions_[1], "Noise floor");
  if (listed) {
    set_label(radio_values_[2], h::of_words(cover.heard[h::BANDS - 1], cover.online[h::BANDS - 1]));
    set_label(radio_captions_[2], "Heard of those online");
  } else {
    set_label(radio_values_[2], std::to_string(st.planes));
    set_label(radio_captions_[2], "Aircraft heard");
  }
  // The charts: messages a second against the minute's most (at least one, so a quiet minute stays low), and the
  // noise floor between the minute's lowest and highest. A mark shows on both.
  const int room = std::max(1, (int) lv_obj_get_content_height(radio_msg_chart_));
  const float most = std::max(1.0f, radio_history_.most_messages());
  float low, high;
  radio_history_.noise_range(low, high);
  for (RadioBars *b : {&radio_msg_bars_, &radio_noise_bars_}) {
    b->tall.clear();
    b->opa.clear();
    b->marks.clear();
  }
  for (size_t i = 0; i < radio_history_.size(); ++i) {
    const h::Second &s = radio_history_.at(i);
    const bool newest = i + 1 == radio_history_.size();
    const int msg = s.messages > 0 ? std::max(ui::px(3), (int) std::lround(room * s.messages / most)) : 1;
    radio_msg_bars_.tall.push_back((int16_t) std::min(room, msg));
    radio_msg_bars_.opa.push_back(newest ? LV_OPA_COVER : s.messages > 0 ? LV_OPA_60 : LV_OPA_20);
    radio_noise_bars_.tall.push_back((int16_t) h::noise_bar(s.noise_db, low, high, room));
    radio_noise_bars_.opa.push_back(newest ? LV_OPA_COVER : LV_OPA_40);
    radio_msg_bars_.marks.push_back(s.mark);
    radio_noise_bars_.marks.push_back(s.mark);
  }
  if (radio_tab_ == 0) {
    lv_obj_invalidate(radio_msg_chart_);
    lv_obj_invalidate(radio_noise_chart_);
  }
  set_label(radio_msg_caption_, "Messages a second, most " + h::rate_words(radio_history_.most_messages()));
  set_label(radio_noise_caption_,
            radio_history_.size() ? "Noise, " + h::range_words(low, high) : std::string("Noise floor"));
  // Before and since the mark.
  const h::Tally &before = radio_trial_.before(), &since = radio_trial_.now();
  if (radio_trial_.marked())
    set_label(radio_compare_, "Before the mark, " + h::duration_words(before.seconds) + "; since, " +
                                  h::duration_words(since.seconds) + "; better in color");
  else
    set_label(radio_compare_, "Mark, then change one thing, to see before and after");
  const h::Cells was = h::cells(before), is = h::cells(since, radio_trial_.marked() ? &before : nullptr);
  set_label(radio_cells_[1][0], radio_trial_.marked() ? "Before" : "");
  set_label(radio_cells_[2][0], radio_trial_.marked() ? "Since" : "So far");
  for (int col = 0; col < h::COLUMNS; ++col) {
    set_label(radio_cells_[1][col + 1], radio_trial_.marked() ? was.text[col] : "");
    set_label(radio_cells_[2][col + 1], is.text[col]);
    set_color(radio_cells_[2][col + 1], is.better[col] ? c.accent : c.ink);
  }

  // ---- Details, in ROWS's order.
  float loudest = h::QUIETEST_DB;
  const bool heard = radio_history_.loudest(loudest);
  float farthest_minute = -1;
  for (size_t i = 0; i < radio_history_.size(); ++i)
    farthest_minute = std::max(farthest_minute, radio_history_.at(i).farthest_nm);
  char t[48];
  std::string values[ROW_COUNT];
  values[0] = heard ? h::db_words(loudest) : "None";
  values[1] = heard && last ? h::over_words(loudest - last->noise_db) : "-";
  values[2] = std::to_string((long) std::lround(radio_history_.messages()));
  values[3] = last ? h::rate_words(last->preambles) : "-";
  values[4] = last ? h::rate_words(last->rejected) : "-";
  values[5] = last ? h::rate_words(last->unknown) : "-";
  values[6] = std::to_string(st.positions);
  values[7] = std::to_string(st.bad_positions);
  if (farthest_minute >= 0) std::snprintf(t, sizeof(t), "%d NM", (int) std::lround(farthest_minute));
  values[8] = farthest_minute >= 0 ? t : "-";
  for (int b = 0; b < h::BANDS; ++b) values[9 + b] = listed ? h::of_words(cover.heard[b], cover.online[b]) : "-";
  std::snprintf(t, sizeof(t), "%.2f M", last ? last->samples / 1e6f : 0.0f);
  values[12] = t;
  std::snprintf(t, sizeof(t), "%llu KB", (unsigned long long) (st.dropped_bytes / 1024));
  values[13] = t;
  values[14] = std::to_string(st.transfer_errors);
  for (size_t i = 0; i < ROW_COUNT; ++i) set_label(radio_rows_[i], values[i]);

  // ---- Spectrum: the samples' levels, a second's worth.
  if (radio_tab_ == 1) {
    const sp::Levels lv = radio_->levels();
    uint64_t most_count = 0;
    for (uint64_t n : lv.bins) most_count = std::max(most_count, n);
    const int level_room = std::max(1, (int) lv_obj_get_content_height(radio_levels_));
    radio_level_bars_.tall.clear();
    radio_level_bars_.opa.clear();
    for (int i = 0; i < sp::LEVELS; ++i) {
      radio_level_bars_.tall.push_back((int16_t) sp::level_bar(lv.bins[i], most_count, level_room));
      radio_level_bars_.opa.push_back(i == sp::LEVELS - 1 && lv.clipped ? LV_OPA_COVER : LV_OPA_60);
    }
    lv_obj_invalidate(radio_levels_);
    std::snprintf(t, sizeof(t), "%.3f", lv.clipped_percent());
    set_label(radio_levels_caption_, "Sample levels: typical " + std::to_string(lv.typical()) + " %, strongest " +
                                         std::to_string(lv.strongest()) + " %, clipped " + t + " %");
    set_label(radio_levels_hint_,
              lv.clipped_percent() > 0.1f ? "Many samples clip: lower the gain"
              : lv.strongest() < 25       ? "The samples use little of the stick's range: the gain could go up"
                                          : "Quiet to the left, loud to the right; the last bar is the stick's limit");
  }
#endif
}

// A new spectrum line, if the radio has one: the line chart drawn again, and a row added at the top of the waterfall.
void Skyscope::refresh_radio_spectrum_() {
#ifdef USE_SKYSCOPE_RADIO
  float line[sp::BINS];
  if (!radio_->spectrum(radio_spectrum_seq_, line)) return;
  const Chrome c = chrome_for_(menu_settings_);
  const float floor = sp::floor_of(line);
  const int room = std::max(1, (int) lv_obj_get_content_height(radio_spectrum_));
  radio_spectrum_bars_.tall.assign(sp::BINS, 0);
  radio_spectrum_bars_.opa.assign(sp::BINS, LV_OPA_80);
  radio_spectrum_bars_.marks.clear();
  for (int i = 0; i < sp::BINS; ++i) {
    const float share = (line[i] - floor + LINE_UNDER_DB) / (LINE_UNDER_DB + LINE_OVER_DB);
    radio_spectrum_bars_.tall[i] = (int16_t) std::max(1, std::min(room, (int) std::lround(share * room)));
  }
  lv_obj_invalidate(radio_spectrum_);
  const sp::Spur spur = sp::strongest_spur(line, floor);
  char t[96];
  std::snprintf(t, sizeof(t), "Floor %s a bin; peak +%.1f dB at %.3f MHz", h::db_words(floor).c_str(), spur.over_db,
                sp::mhz_of(spur.bin));
  set_label(radio_spectrum_caption_, t);
  if (!radio_fall_pixels_) return;
  // The waterfall a row down, and the new line along the top: each pixel the bin under it.
  const int w = radio_fall_wide_;
  std::memmove(radio_fall_pixels_ + w, radio_fall_pixels_, (size_t) w * (radio_fall_tall_ - 1) * 2);
  for (int x = 0; x < w; ++x) {
    const int bin = std::min(sp::BINS - 1, x * sp::BINS / w);
    radio_fall_pixels_[x] = lv_color_to_u16(lv_color_hex(sp::heat(line[bin] - floor, c.card, c.accent)));
  }
  lv_obj_invalidate(radio_fall_);
#endif
}

void Skyscope::close_radio_page_() {
  if (!radio_page_) return;
#ifdef USE_SKYSCOPE_RADIO
  if (radio_) radio_->set_analyzing(false);
#endif
  {
    std::lock_guard<std::mutex> guard(lock_);
    shared_.radio_page = false;
  }
  lv_obj_delete(radio_page_);
  if (radio_fall_pixels_) heap_caps_free(radio_fall_pixels_);
  radio_fall_pixels_ = nullptr;
  radio_page_ = radio_line_ = radio_gain_ = radio_mark_ = radio_compare_ = nullptr;
  radio_msg_chart_ = radio_noise_chart_ = radio_msg_caption_ = radio_noise_caption_ = nullptr;
  radio_spectrum_ = radio_spectrum_caption_ = radio_fall_ = radio_levels_ = radio_levels_caption_ = nullptr;
  radio_levels_hint_ = nullptr;
  for (auto &v : radio_values_) v = nullptr;
  for (auto &v : radio_captions_) v = nullptr;
  for (auto &r : radio_rows_) r = nullptr;
  for (auto &t : radio_tabs_) t = nullptr;
  for (auto &b : radio_bodies_) b = nullptr;
  for (auto &row : radio_cells_)
    for (auto &cell : row) cell = nullptr;
  ESP_LOGD(TAG, "Closed");
}
}  // namespace esphome::skyscope
