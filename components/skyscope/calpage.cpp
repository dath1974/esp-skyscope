// The calendar on the glass: the events the worker read from the calendar's address (calendar.h entries), a day's, a
// week's or a month's at a time. A page of its own opens from the menu (Calendar) or a tap on the status line, where
// the calendar's next flight shows; on a big glass (settings.h big_glass) it can stay beside the map instead
// (calendar_panel), along the bottom standing up and down the right lying down, put there by a tap on the status
// line and taken away by its Close. Flights are in the accent, the one
// followed says so, and events over are dimmed. Keys step a day, a week or a month back and on; the title goes back
// to today; a day of the month's grid opens that day. A line parts one day from the next and a fainter one the
// events of a day, and the flight followed lies on the accent.
#include "skyscope.h"

#include "colors.h"
#include "ui.h"
#include "widgets.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cstring>
#include <ctime>

namespace esphome::skyscope {
static const char *const TAG = "skyscope.calendar";
using namespace widgets;

namespace {
constexpr int64_t CLOCK_SET = 1600000000;
// What a key does, in its user data; the panel's have PANEL_BIT too. A day of the month's grid is CELL and its place.
enum : int { TAB_DAY = 0, TAB_WEEK = 1, TAB_MONTH = 2, BACK = 3, ON = 4, TODAY = 5, CLOSE = 6, CELL = 1000 };
constexpr intptr_t PANEL_BIT = 1 << 20;
constexpr size_t MOST_ROWS = 80;  // a day's or a week's rows drawn at most: past that the glass is full anyway
constexpr const char *SHORT_DAYS[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
}  // namespace

void Skyscope::calendar_key_(lv_obj_t *key, const CalendarView &v, int code) {
  lv_obj_set_user_data(key, (void *) ((intptr_t) code | (v.panel ? PANEL_BIT : 0)));
  lv_obj_add_flag(key, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(key, [](lv_event_t *e) {
    auto *self = static_cast<Skyscope *>(lv_event_get_user_data(e));
    const intptr_t code = (intptr_t) lv_obj_get_user_data(lv_event_get_current_target_obj(e));
    self->defer([self, code]() { self->calendar_action_(code); });
  }, LV_EVENT_CLICKED, this);
}

// The keys along the top (Close; back, the title, on), the views' tabs, and the body the view is drawn in.
void Skyscope::build_calendar_(CalendarView &v, lv_obj_t *box) {
  const Chrome c = chrome_();
  const int tall = ui::mm(8);
  make_arrows(ui::mm(2.6f), std::max(2, ui::mm(0.55f)));  // the arrows' chevrons, as the menu's (menu.cpp)
  v.box = box;
  v.card = c.card;
  v.ink = c.ink;
  lv_obj_set_style_bg_color(box, lv_color_hex(c.card), 0);
  lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(box, ui::mm(0.8f), 0);
  lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);  // nothing under it is touched

  lv_obj_t *head = plain(box);
  lv_obj_set_size(head, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(head, ui::mm(1), 0);
  v.close = button_(head, "Close", LV_SIZE_CONTENT, tall);
  calendar_key_(v.close, v, CLOSE);
  calendar_key_(button_(head, nullptr, tall, tall, widgets::ARROW_LEFT), v, BACK);
  // The title: what is shown. A tap goes back to today.
  v.title = text(head, ui::fonts.title, c.ink, "");
  lv_obj_set_flex_grow(v.title, 1);
  lv_obj_set_style_text_align(v.title, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(v.title, LV_LABEL_LONG_DOT);
  lv_obj_set_ext_click_area(v.title, ui::mm(1.5f));
  calendar_key_(v.title, v, TODAY);
  calendar_key_(button_(head, nullptr, tall, tall, widgets::ARROW_RIGHT), v, ON);

  lv_obj_t *tabs = plain(box);
  lv_obj_set_size(tabs, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(tabs, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(tabs, ui::mm(1), 0);
  const char *names[3] = {"Day", "Week", "Month"};
  for (int i = 0; i < 3; ++i) {
    v.tabs[i] = button_(tabs, names[i], 0, ui::mm(7));
    lv_obj_set_flex_grow(v.tabs[i], 1);
    calendar_key_(v.tabs[i], v, TAB_DAY + i);
  }

  // What is amiss, over the view, which is drawn all the same (draw_calendar_): on a ground of the warning's color.
  v.notice = text(box, ui::fonts.small, c.ink, "");
  lv_obj_set_width(v.notice, lv_pct(100));
  lv_label_set_long_mode(v.notice, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_bg_color(v.notice, lv_color_hex(colors::WARNING), 0);
  lv_obj_set_style_bg_opa(v.notice, LV_OPA_20, 0);
  lv_obj_set_style_radius(v.notice, ui::px(4), 0);
  lv_obj_set_style_pad_all(v.notice, ui::mm(0.8f), 0);
  lv_obj_add_flag(v.notice, LV_OBJ_FLAG_HIDDEN);

  v.body = lv_obj_create(box);
  lv_obj_remove_style_all(v.body);
  lv_obj_set_width(v.body, lv_pct(100));
  lv_obj_set_flex_grow(v.body, 1);
  lv_obj_set_scroll_dir(v.body, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(v.body, LV_SCROLLBAR_MODE_ACTIVE);
  v.drawn.clear();
  draw_calendar_(v);
}

void Skyscope::open_calendar_() {
  if (cal_page_.box) return;
  menu_settings_ = menu_ ? menu_settings_ : settings_;  // the keys' colors (menu.cpp button_)
  lv_obj_t *box = plain(lv_screen_active());
  lv_obj_set_size(box, width_, height_);
  ui::pad_page(box, ui::mm(1));
  cal_page_.panel = false;
  cal_page_.day = 0;
  build_calendar_(cal_page_, box);
  ESP_LOGD(TAG, "Opened");
}

void Skyscope::close_calendar_() {
  if (!cal_page_.box) return;
  lv_obj_delete(cal_page_.box);
  const int view = cal_page_.view;
  cal_page_ = CalendarView{};
  cal_page_.view = view;  // opened again as it was left
  ESP_LOGD(TAG, "Closed");
}

void Skyscope::build_calendar_panel_() {
  lv_obj_t *box = plain(lv_screen_active());
  // Along the bottom standing up, down the right lying down: wherever the map leaves room.
  const bool below = height_ < screen_height_;
  lv_obj_set_size(box, below ? screen_width_ : screen_width_ - width_, below ? screen_height_ - height_ : screen_height_);
  lv_obj_set_pos(box, below ? 0 : width_, below ? height_ : 0);
  lv_obj_set_style_pad_all(box, ui::mm(1.5f), 0);
  // A line between it and the map.
  lv_obj_set_style_border_side(box, below ? LV_BORDER_SIDE_TOP : LV_BORDER_SIDE_LEFT, 0);
  lv_obj_set_style_border_width(box, std::max(1, ui::px(1)), 0);
  lv_obj_set_style_border_color(box, lv_color_hex(chrome_().muted), 0);
  lv_obj_set_style_border_opa(box, LV_OPA_50, 0);
  menu_settings_ = settings_;  // the keys' colors (menu.cpp button_)
  cal_panel_.panel = true;
  cal_panel_.view = std::max(0, (int) settings_.calendar_panel - 1);
  build_calendar_(cal_panel_, box);
}

void Skyscope::calendar_action_(intptr_t code) {
  CalendarView &v = (code & PANEL_BIT) ? cal_panel_ : cal_page_;
  const int what = (int) (code & ~PANEL_BIT);
  if (!v.box) return;
  if (what == CLOSE) {
    if (!v.panel) {
      close_calendar_();
      return;
    }
    // Beside the map: a setting, kept over a restart (calendar_panel_tick_ gives the map the whole glass again).
    Settings s = settings_;
    s.calendar_panel = PANEL_OFF;
    use_settings_(s);
    return;
  }
  const int64_t now = ::time(nullptr);
  schedule::Zone home;
  schedule::parse(settings_.timezone, home);
  const int64_t today = now >= CLOCK_SET ? calendar::day_of(now, home) : 0;
  const int64_t shown = v.day ? v.day : today;
  if (what >= CELL) {
    // A day of the month: that day.
    v.view = 0;
    v.day = v.grid_first + (what - CELL);
  } else if (what <= TAB_MONTH) {
    v.view = what;
    // The panel's view is a setting, kept over a restart.
    if (v.panel && settings_.calendar_panel != (CalendarPanel) (PANEL_DAY + what)) {
      Settings s = settings_;
      s.calendar_panel = (CalendarPanel) (PANEL_DAY + what);
      use_settings_(s);
    }
  } else if (what == BACK || what == ON) {
    const int step = what == ON ? 1 : -1;
    v.day = v.view == 0 ? shown + step : v.view == 1 ? shown + 7 * step : calendar::month_of(shown, step);
  } else if (what == TODAY) {
    v.day = 0;
  }
  if (v.day == today) v.day = 0;  // today stays today as the days go by
  v.drawn.clear();
  draw_calendar_(v);
}

void Skyscope::refresh_calendar_() {
  if (cal_page_.box) draw_calendar_(cal_page_);
  if (!cal_panel_.box) return;
  // Another appearance or the radar: its keys are made in the colors they have, so it is built again, where it was.
  const Chrome c = chrome_();
  if ((c.card != cal_panel_.card || c.ink != cal_panel_.ink) && !menu_) {
    const int view = cal_panel_.view;
    const int64_t day = cal_panel_.day;
    lv_obj_delete(cal_panel_.box);
    cal_panel_ = CalendarView{};
    cal_panel_.day = day;
    build_calendar_panel_();
    if (cal_panel_.view != view) {
      cal_panel_.view = view;  // a day opened from the month, which the setting does not have
      draw_calendar_(cal_panel_);
    }
    return;
  }
  draw_calendar_(cal_panel_);
}

void Skyscope::draw_calendar_(CalendarView &v) {
  if (!v.box) return;
  const int64_t now = ::time(nullptr);
  schedule::Zone home;
  schedule::parse(settings_.timezone, home);
  const int64_t today = now >= CLOCK_SET ? calendar::day_of(now, home) : 0;
  const int64_t shown = v.day ? v.day : today;
  // Drawn again only when something it shows changes: the events, the day, the view, what is followed, and every
  // five minutes, as events end and dim.
  const Chrome c = chrome_();
  // When the flight the calendar began was to leave: of one that repeats, only that day's is followed.
  const int64_t begun = settings_.calendar_follow == settings_.follow ? (int64_t) settings_.calendar_last : 0;
  // Without a calendar the days are drawn all the same, under where to give the Skyscope one: its own web page.
  std::string notice;
  if (now >= CLOCK_SET && settings_.calendar_url.empty()) {
    const std::string address = own_address();
    // The address on a line of its own, never broken in two.
    notice = "No calendar configured. Add one under Follow an aircraft " +
             (address.empty() ? std::string("on the Skyscope's web page.") : "at\nhttp://" + address + "/");
  } else if (now >= CLOCK_SET && !calendar_read_at_) {
    notice = calendar_error_.empty() ? "The calendar hasn't been read yet."
                                     : "The calendar could not be read: " + calendar_error_ + ".";
  }
  const std::string key = std::to_string(entries_rev_) + "/" + std::to_string(v.view) + "/" + std::to_string(shown) +
                          "/" + std::to_string(today) + "/" + std::to_string(now / 300) + "/" + settings_.follow +
                          "/" + std::to_string(begun) + "/" + (settings_.calendar_url.empty() ? "-" : "+") + "/" +
                          settings_.timezone + "/" +
                          std::to_string(c.card) + "/" + std::to_string(c.accent) + "/" + notice;
  if (key == v.drawn) return;
  v.drawn = key;
  // In the colors of now (another theme since it was made).
  lv_obj_set_style_bg_color(v.box, lv_color_hex(c.card), 0);
  set_color(v.title, c.ink);
  set_color(v.notice, c.ink);
  set_label(v.notice, notice);
  set_hidden(v.notice, notice.empty());
  for (int i = 0; i < 3; ++i) {
    lv_obj_t *label = lv_obj_get_child(v.tabs[i], 0);
    if (label) set_color(label, i == v.view ? c.accent : c.ink);
  }
  if (v.view == 0) set_label(v.title, (shown == today ? std::string("Today, ") : std::string()) +
                                          (shown == today ? calendar::short_date(shown) : calendar::day_title(shown)));
  else if (v.view == 1) set_label(v.title, calendar::week_title(shown));
  else set_label(v.title, calendar::month_title(shown));
  lv_obj_clean(v.body);
  lv_obj_scroll_to_y(v.body, 0, LV_ANIM_OFF);

  // A line of words across the body: a day with nothing in it, or no clock to tell the day by.
  auto note = [&](lv_obj_t *parent, const std::string &words) {
    lv_obj_t *l = text(parent, ui::fonts.small, c.muted, words.c_str());
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
  };
  lv_obj_set_flex_flow(v.body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(v.body, ui::mm(0.6f), 0);
  lv_obj_set_style_pad_column(v.body, 0, 0);
  lv_obj_add_flag(v.body, LV_OBJ_FLAG_SCROLLABLE);
  if (now < CLOCK_SET) {
    set_label(v.title, "Calendar");
    note(v.body, "The clock is not set yet.");
    return;
  }

  // A line across the body: between two days, or fainter between two events of a day.
  auto rule = [&](lv_opa_t opa) {
    lv_obj_t *l = plain(v.body);
    lv_obj_set_size(l, lv_pct(100), std::max(1, ui::px(1)));
    lv_obj_set_style_bg_color(l, lv_color_hex(c.muted), 0);
    lv_obj_set_style_bg_opa(l, opa, 0);
  };
  constexpr lv_opa_t DAYS_APART = LV_OPA_60, EVENTS_APART = LV_OPA_20;
  // One event's row: its time, then its title on the same line of writing; a flight in the accent, the one followed on
  // a ground of it and saying so, one over dimmed.
  auto baseline = [](const lv_font_t *f) { return f ? lv_font_get_line_height(f) - f->base_line : 0; };
  const int lower = std::max(0, (int) (baseline(ui::fonts.label) - baseline(ui::fonts.small)));
  const int inset = ui::mm(0.8f);
  size_t rows = 0;
  auto row = [&](lv_obj_t *parent, const calendar::Entry &en, int64_t day) {
    if (rows++ >= MOST_ROWS) return;
    lv_obj_t *r = plain(parent);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(r, ui::mm(1.5f), 0);
    lv_obj_set_style_pad_hor(r, inset, 0);
    lv_obj_set_style_pad_ver(r, ui::mm(0.3f), 0);
    const bool over = en.end < now && !(en.end == en.start && en.start >= now - 60);
    const bool followed = calendar::followed(en, settings_.follow, begun, now);
    if (followed) {
      lv_obj_set_style_bg_color(r, lv_color_hex(c.accent), 0);
      lv_obj_set_style_bg_opa(r, LV_OPA_20, 0);
      lv_obj_set_style_radius(r, ui::px(4), 0);
    }
    lv_obj_t *when = text(r, ui::fonts.small, followed ? c.ink : c.muted, calendar::span_on(en, day, home).c_str());
    lv_obj_set_style_pad_top(when, lower, 0);
    lv_obj_set_width(when, ui::mm(19));
    std::string words = en.title;
    if (followed) words += "  (following)";
    lv_obj_t *what = text(r, ui::fonts.label, followed ? c.ink : over ? c.muted : en.flight[0] ? c.accent : c.ink,
                          words.c_str());
    lv_obj_set_flex_grow(what, 1);
    lv_label_set_long_mode(what, LV_LABEL_LONG_WRAP);
  };

  auto day_rows = [&](const std::vector<size_t> &on, int64_t day) {
    for (size_t k = 0; k < on.size() && rows < MOST_ROWS; ++k) {
      if (k) rule(EVENTS_APART);
      row(v.body, entries_[on[k]], day);
    }
  };

  if (v.view == 0) {
    const std::vector<size_t> on = calendar::on_day(entries_, shown, home);
    day_rows(on, shown);
    if (on.empty()) note(v.body, "Nothing on this day.");
    return;
  }
  if (v.view == 1) {
    const int64_t first = calendar::week_of(shown);
    for (int64_t d = first; d < first + 7; ++d) {
      const std::string head = std::string(SHORT_DAYS[calendar::weekday(d)]) + " " + calendar::short_date(d);
      if (d != first) rule(DAYS_APART);
      lv_obj_t *h = text(v.body, ui::fonts.small, d == today ? c.accent : c.ink, head.c_str());
      lv_obj_set_style_pad_left(h, inset, 0);
      const std::vector<size_t> on = calendar::on_day(entries_, d, home);
      day_rows(on, d);
      if (on.empty()) lv_obj_set_style_pad_left(note(v.body, "Nothing"), inset, 0);
    }
    return;
  }

  // The month: a grid of its weeks, Sunday first, each day its number and as many of its events as fit.
  lv_obj_remove_flag(v.body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(v.body, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_row(v.body, 0, 0);
  lv_obj_update_layout(v.box);
  const int wide = lv_obj_get_content_width(v.body), high = lv_obj_get_content_height(v.body);
  const int64_t month = calendar::month_of(shown), next = calendar::month_of(shown, 1);
  v.grid_first = calendar::week_of(month);
  const int weeks = (int) ((calendar::week_of(next - 1) - v.grid_first) / 7 + 1);
  const int line = ui::fonts.small ? lv_font_get_line_height(ui::fonts.small) : ui::px(14);
  const int cell_w = wide / 7, cell_h = std::max(line, (high - line) / weeks);
  for (int i = 0; i < 7; ++i) {
    lv_obj_t *h = text(v.body, ui::fonts.small, c.muted, SHORT_DAYS[i]);
    lv_obj_set_size(h, cell_w, line);
    lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
  }
  const int lines = std::max(0, (cell_h - line - ui::px(4)) / line);  // events that fit under a day's number
  for (int i = 0; i < weeks * 7; ++i) {
    const int64_t d = v.grid_first + i;
    const bool in_month = d >= month && d < next;
    lv_obj_t *cell = plain(v.body);
    lv_obj_set_size(cell, cell_w, cell_h);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(cell, std::max(1, ui::px(3)), 0);
    lv_obj_set_style_pad_row(cell, 0, 0);
    // A line over each week, and one between a day and the next.
    lv_obj_set_style_border_side(cell, (lv_border_side_t) (LV_BORDER_SIDE_TOP | (i % 7 ? LV_BORDER_SIDE_LEFT : 0)), 0);
    lv_obj_set_style_border_width(cell, 1, 0);
    lv_obj_set_style_border_color(cell, lv_color_hex(c.muted), 0);
    lv_obj_set_style_border_opa(cell, LV_OPA_30, 0);
    if (d == today) {
      lv_obj_set_style_bg_color(cell, lv_color_hex(c.accent), 0);
      lv_obj_set_style_bg_opa(cell, LV_OPA_20, 0);
    }
    calendar_key_(cell, v, CELL + i);
    int y, m, dd;
    calendar::civil_from_days(d, y, m, dd);
    text(cell, ui::fonts.small, d == today ? c.accent : in_month ? c.ink : c.muted, std::to_string(dd).c_str());
    const std::vector<size_t> on = calendar::on_day(entries_, d, home);
    if (on.empty()) continue;
    if (lines == 0) {
      // No room for words: a mark that there is something, in the accent for a flight.
      bool flight = false;
      for (size_t k : on) flight = flight || entries_[k].flight[0];
      lv_obj_t *mark = plain(cell);
      lv_obj_set_size(mark, std::max(3, ui::px(5)), std::max(3, ui::px(5)));
      lv_obj_set_style_radius(mark, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_bg_color(mark, lv_color_hex(flight ? c.accent : c.muted), 0);
      lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, 0);
      continue;
    }
    const size_t room = (size_t) lines, shown_n = on.size() <= room ? on.size() : room - 1;
    for (size_t k = 0; k < shown_n; ++k) {
      const calendar::Entry &en = entries_[on[k]];
      lv_obj_t *l = text(cell, ui::fonts.small, en.flight[0] ? c.accent : in_month ? c.ink : c.muted, en.title);
      lv_obj_set_width(l, lv_pct(100));
      lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
      if (calendar::followed(en, settings_.follow, begun, now)) {
        // On the accent itself: today's square has a ground of it already.
        set_color(l, c.card);
        lv_obj_set_style_bg_color(l, lv_color_hex(c.accent), 0);
        lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(l, ui::px(2), 0);
      }
    }
    if (shown_n < on.size()) text(cell, ui::fonts.small, c.muted, ("+" + std::to_string(on.size() - shown_n)).c_str());
  }
}
}  // namespace esphome::skyscope
