// The flight's times on the glass (trip.h): a box along the bottom, where an aircraft card opens, with the flight's
// name and route, when it was meant to leave and when it took off, and when it was meant to arrive and when it is now
// expected or landed. It shows while the flight is followed and for a while after it lands (Times after landing); a tap
// dismisses it, and a key low on the left, with the keys of following, brings it back for a while after that (Last
// flight key), as the menu's Last flight does at any time. The last flight is kept in flash across a restart.
#include "skyscope.h"

#include "colors.h"
#include "glass.h"
#include "swipe.h"
#include "ui.h"
#include "widgets.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

#include <cmath>
#include <cstring>
#include <ctime>
#include <memory>

namespace esphome::skyscope {
static const char *const TAG = "skyscope.trip";

using namespace widgets;

namespace {
// The last flight as kept in flash (trip.h to_json).
struct StoredTrip {
  char json[640];
};
constexpr uint32_t TRIP_PREF_HASH = 0x7219B0C1;
// No times before the clock is set: they are Unix seconds.
constexpr int64_t CLOCK_SET = 1600000000;
}  // namespace

void Skyscope::load_trip_() {
  trip_loaded_ = true;
  // Sent to a test's mock (/api/test divert), the Skyscope neither shows the last flight it keeps nor keeps a test's:
  // the restart that ends the test brings the real one back.
  if (!divert_.empty()) return;
  trip_pref_ = global_preferences->make_preference<StoredTrip>(TRIP_PREF_HASH);
  auto stored = std::make_unique<StoredTrip>();
  if (!trip_pref_.load(stored.get())) return;
  stored->json[sizeof(stored->json) - 1] = 0;
  JsonDocument doc;
  if (deserializeJson(doc, stored->json) ||
      !trip::from_json(doc.as<JsonObjectConst>(), trip_, trip_showing_)) {
    ESP_LOGW(TAG, "The last flight kept could not be read");
    return;
  }
  trip_saved_ = stored->json;
  // A flight still followed when the Skyscope stopped goes on where it was; any other follow begins a new one.
  trip_follow_ = trip_.end == trip::FLYING ? trip_.asked : "";
  ESP_LOGI(TAG, "The last flight kept: %s, %s", trip_.shown_name().c_str(), trip::ENDS[trip_.end]);
}

void Skyscope::save_trip_() {
  if (!trip_loaded_ || resetting_ || !trip_.any() || !divert_.empty()) return;
  // Its ETA left out: it changes with every report, and flash is not worn for it.
  trip::Trip kept = trip_;
  kept.eta = 0;
  JsonDocument doc;
  trip::to_json(kept, trip_showing_, doc.to<JsonObject>());
  std::string json;
  serializeJson(doc, json);
  if (json == trip_saved_) return;
  auto stored = std::make_unique<StoredTrip>();
  if (json.size() >= sizeof(stored->json)) {
    ESP_LOGW(TAG, "The last flight is too long to keep (%u bytes)", (unsigned) json.size());
    return;
  }
  std::memcpy(stored->json, json.c_str(), json.size() + 1);
  trip_pref_.save(stored.get());
  global_preferences->sync();
  trip_saved_ = json;
}

void Skyscope::trip_tick_(uint32_t now_ms) {
  const int64_t now = ::time(nullptr);
  if (now < CLOCK_SET || resetting_) return;
  const bool was_flying = trip_.any() && trip_.end == trip::FLYING;
  // Brought up to date from the reports of it; ended only once the Skyscope has been awake on its network long enough
  // to have asked for it again (as follow_tick_ waits before taking a landing): a follower from before a sleep is
  // stale.
  const bool settled = follow_asking_since_ && now_ms - follow_asking_since_ >= 2 * follow::HEX_EVERY_MS;
  if (was_flying && trip_.asked == settings_.follow && follower_for_ == settings_.follow)
    trip::update(trip_, follower_, route_, now_ms, now, settled);
  // Another follow: the flight before stopped where it still flew, and a new one begun.
  if (settings_.follow != trip_follow_) {
    trip_follow_ = settings_.follow;
    if (trip_.any() && trip_.end == trip::FLYING && trip_.asked != settings_.follow) trip::stop(trip_, now);
    if (!settings_.follow.empty() && !(trip_.asked == settings_.follow && trip_.end == trip::FLYING)) {
      // The calendar's times, for the leg the calendar began (calendar_last is when it was to leave).
      int64_t out = 0, in = 0;
      if (settings_.calendar_follow == settings_.follow) {
        for (const calendar::Leg &leg : legs_)
          if (leg.flight == settings_.follow && leg.departs == (int64_t) settings_.calendar_last) {
            out = leg.departs;
            in = leg.arrives;
          }
      }
      trip_ = trip::begin(settings_.follow, out, in);
      trip::on_begin(trip_showing_);
      ESP_LOGI(TAG, "Times of %s from now%s", settings_.follow.c_str(), out ? ", the calendar's planned ones too" : "");
    }
  }
  if (was_flying && trip_.end != trip::FLYING) {
    trip::on_end(trip_showing_, trip_, now, settings_.flight_box_min, settings_.flight_key_min);
    ESP_LOGI(TAG, "%s %s", trip_.shown_name().c_str(), trip::ENDS[trip_.end]);
  }
  trip::tick(trip_showing_, now, settings_.flight_key_min);
  refresh_trip_();
  save_trip_();
}

void Skyscope::recall_trip_() {
  const int64_t now = ::time(nullptr);
  if (!trip_.any() || now < CLOCK_SET) return;
  const bool following = trip_.end == trip::FLYING && trip_.asked == settings_.follow;
  trip::recall(trip_showing_, now, following, settings_.flight_box_min);
  refresh_trip_();
  save_trip_();
}

void Skyscope::dismiss_trip_() {
  const int64_t now = ::time(nullptr);
  if (now < CLOCK_SET) return;
  trip::dismiss(trip_showing_, now, settings_.flight_key_min);
  refresh_trip_();
  save_trip_();
}

std::string Skyscope::last_flight() {
  const int64_t now = ::time(nullptr);
  if (!trip_.any() || now < CLOCK_SET) return "";
  schedule::Zone home;
  schedule::parse(settings_.timezone, home);
  const trip::Lines l = trip::lines(trip_, now, home);
  return l.title + ". " + l.out + ". " + l.in;
}

void Skyscope::refresh_trip_() {
  const int64_t now = ::time(nullptr);
  const bool following = trip_.end == trip::FLYING && trip_.asked == settings_.follow && !settings_.follow.empty();
  trip::Lines l;
  if (trip_.any() && now >= CLOCK_SET) {
    schedule::Zone home;
    schedule::parse(settings_.timezone, home);
    l = trip::lines(trip_, now, home);
  }
  const bool box = trip_.any() && now >= CLOCK_SET && trip_showing_.box(now);
  const bool key = trip_.any() && now >= CLOCK_SET && trip_showing_.key(now, following);
  {
    std::lock_guard<std::mutex> guard(lock_);
    shared_.trip.trip = trip_;
    shared_.trip.lines = l;
    shared_.trip.box = box;
    shared_.trip.key = key;
  }
  trip_key_shown_ = key;
  if (!trip_box_) return;
  // Not over an aircraft card or the menu, which have the same place.
  const bool shown = box && !menu_ && lv_obj_has_flag(card_, LV_OBJ_FLAG_HIDDEN);
  if (shown) {
    // As wide as its longest line, where the glass has the room; a line wider still is broken between what was meant
    // and what happened. In steps, or the box would change its width with every digit.
    const int most = glass::page_width(ui::shape, ui::px(8)), step = ui::mm(3);
    const int edges = 2 * (ui::mm(1.2f) + std::max(1, ui::px(1))) + 1;
    int need = ui::text_width(l.title, ui::fonts.title);
    for (std::string *line : {&l.out, &l.in}) {
      if (ui::text_width(*line, ui::fonts.label) + edges > most) *line = trip::folded(*line);
      need = std::max(need, ui::text_width(*line, ui::fonts.label));
    }
    const int wide = std::min(most, std::max(ui::mm(60), (need + edges + step - 1) / step * step));
    if (lv_obj_get_style_width(trip_box_, LV_PART_MAIN) != wide) lv_obj_set_width(trip_box_, wide);
    set_label(trip_title_, l.title);
    set_label(trip_out_, l.out);
    set_label(trip_in_, l.in);
  }
  set_hidden(trip_box_, !shown);
  trip_box_top_ = 0;
  if (shown) {
    lv_obj_update_layout(trip_box_);
    place_over_credit_(trip_box_);
    lv_obj_update_layout(trip_box_);
    trip_box_top_ = height_ - lv_obj_get_y(trip_box_);
  }
  refresh_follow_keys_();
}

// Low on the left, `bottom` up from the foot of the glass; on round glass in from the edge as far as the circle needs
// at that height.
void Skyscope::place_follow_keys_(int bottom) {
  if (bottom == follow_keys_bottom_) return;
  follow_keys_bottom_ = bottom;
  int left = ui::mm(1.5f);
  if (ui::shape.round) {
    const double r = width_ / 2.0, below = height_ - bottom - r;  // the keys' foot below the circle's middle
    left = (int) std::ceil(r - std::sqrt(std::max(0.0, r * r - below * below))) + ui::mm(1);
  }
  lv_obj_align(follow_keys_, LV_ALIGN_BOTTOM_LEFT, left, -bottom);
}

// The last flight's key: a clock face, its hands at three o'clock.
void Skyscope::draw_trip_symbol_(lv_obj_t *key, int side) {
  lv_obj_t *box = widgets::plain(key);
  lv_obj_set_size(box, side, side);
  lv_obj_center(box);
  lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
  const int stroke = std::max(2, (int) std::lround(side / 13.0));
  const float c = side / 2.0f, r = side * 0.4f;
  lv_obj_t *face = widgets::plain(box);
  const int d = (int) std::lround(2 * r);
  lv_obj_set_size(face, d, d);
  lv_obj_set_pos(face, (int) std::lround(c - r), (int) std::lround(c - r));
  lv_obj_set_style_radius(face, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(face, stroke, 0);
  lv_obj_set_style_bg_opa(face, LV_OPA_TRANSP, 0);
  lv_obj_remove_flag(face, LV_OBJ_FLAG_CLICKABLE);
  trip_hands_[0] = {(lv_value_precise_t) c, (lv_value_precise_t) (c - r * 0.6f)};
  trip_hands_[1] = {(lv_value_precise_t) c, (lv_value_precise_t) c};
  trip_hands_[2] = {(lv_value_precise_t) (c + r * 0.45f), (lv_value_precise_t) c};
  lv_obj_t *hands = lv_line_create(box);
  lv_line_set_points_mutable(hands, trip_hands_, 3);
  lv_obj_set_size(hands, lv_pct(100), lv_pct(100));
  lv_obj_set_pos(hands, 0, 0);
  lv_obj_set_style_line_width(hands, stroke, 0);
  lv_obj_set_style_line_rounded(hands, true, 0);
  lv_obj_remove_flag(hands, LV_OBJ_FLAG_CLICKABLE);
}

// The box, made with the rest of the glass (build_ui_), after the aircraft card and before the keys of following.
void Skyscope::build_trip_box_(lv_obj_t *screen) {
  trip_box_ = plain(screen);
  lv_obj_set_style_bg_color(trip_box_, lv_color_hex(colors::CARD), 0);
  lv_obj_set_style_radius(trip_box_, ui::px(8), 0);
  lv_obj_set_width(trip_box_, std::min(glass::page_width(ui::shape, ui::px(8)), ui::mm(60)));
  lv_obj_set_height(trip_box_, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(trip_box_, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(trip_box_, ui::px(2), 0);
  keep_over_credit_(trip_box_);
  lv_obj_set_style_bg_opa(trip_box_, (lv_opa_t) 244, 0);
  lv_obj_set_style_pad_all(trip_box_, ui::mm(1.2f), 0);
  trip_title_ = text(trip_box_, ui::fonts.title, colors::INK, "");
  lv_label_set_long_mode(trip_title_, LV_LABEL_LONG_DOT);
  lv_obj_set_width(trip_title_, lv_pct(100));
  for (lv_obj_t **row : {&trip_out_, &trip_in_}) {
    *row = text(trip_box_, ui::fonts.label, colors::INK, "");
    lv_label_set_long_mode(*row, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(*row, lv_pct(100));
  }
  lv_obj_add_flag(trip_box_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(trip_box_, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(trip_box_, [](lv_event_t *e) {
    auto *self = static_cast<Skyscope *>(lv_event_get_user_data(e));
    self->defer([self]() { self->dismiss_trip_(); });
  }, LV_EVENT_CLICKED, this);
}
}  // namespace esphome::skyscope
