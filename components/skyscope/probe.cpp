// Tests on a real Skyscope without a finger (tests/device_test.py), built in unless `test_api: false`:
//
//   POST /api/touch   {"gesture": "tap" | "hold" | "drag", "x", "y", ["x1", "y1"], ["ms"]}: a touch on the glass,
//                     at the screen's own coordinates (as LVGL takes them, the rotation applied); answers how long
//                     it takes
//   GET  /api/ui      what the glass shows: the status line, the aircraft's card, the brightness level, the menu (its
//                     rows, values and keys, where each key is), its keyboard (the text, the hint and every key) and
//                     the list over it (its line and items), the question it asks before a restart or a reset, the
//                     tour's card, the map a swipe went to, and where each aircraft is, to touch them by
//   GET  /api/screenshot  what the glass shows, as a picture: a BMP of the screen's own pixels (16-bit, top row first),
//                     the screen's way up, for docs/screens.md's pictures (tools/screenshots.py)
//
// A touch goes in as a second input device beside the touch panel: LVGL reads it as it reads a finger, so the same
// objects get the same events (a long press, a drag along the brightness strip, a click on a key). While the Skyscope
// is asleep a touch wakes it first, as a finger does (lvgl: resume_on_input). /api/ui is read on the loop, which owns
// LVGL; the web server's task waits for it.
#include "skyscope.h"

#ifdef SKYSCOPE_TEST_API
#include "menu_rows.h"
#include "touch.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <esp_heap_caps.h>
#include <freertos/semphr.h>

#include <cstring>
#include <memory>

namespace esphome::skyscope {
static const char *const TAG = "skyscope.probe";

namespace {
// The middle of an object on the glass, and whether a finger there reaches it: shown, and its middle inside every
// parent (a row scrolled out of the menu's list is not).
void place(JsonObject out, lv_obj_t *o) {
  lv_area_t a;
  lv_obj_get_coords(o, &a);
  const int x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2;
  out["x"] = x;
  out["y"] = y;
  bool reachable = !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN);
  for (lv_obj_t *p = lv_obj_get_parent(o); p && reachable; p = lv_obj_get_parent(p)) {
    lv_area_t pa;
    lv_obj_get_coords(p, &pa);
    reachable = !lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN) && x >= pa.x1 && x <= pa.x2 && y >= pa.y1 && y <= pa.y2;
  }
  out["reachable"] = reachable;
}
bool shown(lv_obj_t *o) { return o && !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN); }
const char *text_of(lv_obj_t *label) {
  return label && lv_obj_check_type(label, &lv_label_class) ? lv_label_get_text(label) : "";
}

// A BMP's header for 16-bit pixels in RGB565 (BI_BITFIELDS), its rows `stride` bytes apart and the top row first:
// 14 bytes of file header, 40 of the picture's, 12 of the three masks, and two to start the pixels on four bytes.
constexpr size_t BMP_HEADER = 68;
void put16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = v >> (8 * i); }
void bmp_header(uint8_t *h, int width, int height, uint32_t stride) {
  const uint32_t pixels = stride * height;
  std::memset(h, 0, BMP_HEADER);
  h[0] = 'B';
  h[1] = 'M';
  put32(h + 2, BMP_HEADER + pixels);
  put32(h + 10, BMP_HEADER);
  put32(h + 14, 40);
  put32(h + 18, width);
  put32(h + 22, (uint32_t) -height);  // a height below zero: the top row first, as LVGL keeps it
  put16(h + 26, 1);
  put16(h + 28, 16);
  put32(h + 30, 3);  // BI_BITFIELDS
  put32(h + 34, pixels);
  put32(h + 38, 2835);  // 72 dpi; nothing reads it
  put32(h + 42, 2835);
  put32(h + 54, 0xF800);
  put32(h + 58, 0x07E0);
  put32(h + 62, 0x001F);
}
}  // namespace

void Skyscope::make_probe_input_() {
  probe_input_ = lv_indev_create();
  lv_indev_set_type(probe_input_, LV_INDEV_TYPE_POINTER);
  lv_indev_set_display(probe_input_, lv_display_get_default());
  lv_indev_set_user_data(probe_input_, this);
  lv_indev_set_read_cb(probe_input_, [](lv_indev_t *indev, lv_indev_data_t *data) {
    auto *self = static_cast<Skyscope *>(lv_indev_get_user_data(indev));
    const touch::Step s = self->probe_touch_.at(millis());
    data->point.x = s.x;
    data->point.y = s.y;
    data->state = s.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  });
}

void Skyscope::probe_touch_start_(const touch::Script &s) {
  if (!probe_input_) return;
  // Asleep, LVGL reads no input: woken as a finger wakes it, and this touch is the one that wakes it.
  if (lvgl_ && lvgl_->is_paused()) {
    wake_asked_ = true;
    lvgl_->set_paused(false, false);
  }
  probe_touch_.play(s);
  ESP_LOGD(TAG, "Touch of %u ms", (unsigned) touch::length(s));
}

void Skyscope::describe_ui_(JsonObject out) {
  // Laid out first: a list filled in this very pass (the places Locate found) has no positions of its own until LVGL
  // draws it, and a test's tap would go where they are not.
  lv_obj_update_layout(lv_screen_active());
  out["width"] = width_;  // the map's part of the glass
  out["height"] = height_;
  out["screen_width"] = screen_width_;  // the whole glass, with the calendar beside the map
  out["screen_height"] = screen_height_;
  out["asleep"] = asleep_;
  out["woken_by_alert"] = woken_by_alert_;  // on for an alert, untouched since (asleep.h)
  // The alerts taken since the start (the one along the top is `alert`, below); the sounds played and the last.
  out["alerts"] = alerts_seen_;
#ifdef USE_SKYSCOPE_SPEAKER
  out["cues"] = cues_played_;
  if (cues_played_) out["cue"] = sound::CUE_NAMES[playing_cue_];
#endif
  out["splash"] = splash_ != nullptr;  // the emblem at the start, still over everything
  // The last one shown: a start that kept the loop busy shows few frames and a long wait.
  out["splash_frames"] = splash_last_frames_;
  out["splash_gap_ms"] = splash_last_gap_ms_;
  out["touching"] = probe_touch_.busy();  // a touch from /api/touch still being played
  out["status"] = text_of(status_);
  out["status_opens_calendar"] = lv_obj_has_flag(status_, LV_OBJ_FLAG_CLICKABLE);
  place(out["status_at"].to<JsonObject>(), status_);
  // The calendar's page and the one beside the map (calpage.cpp): the view, its title, and where its keys are.
  for (const CalendarView *v : {&cal_page_, &cal_panel_}) {
    if (!v->box) continue;
    JsonObject c = out[v->panel ? "calendar_panel" : "calendar"].to<JsonObject>();
    static const char *const VIEWS[] = {"day", "week", "month"};
    c["view"] = VIEWS[v->view];
    c["title"] = text_of(v->title);
    JsonArray tabs = c["tabs"].to<JsonArray>();
    for (lv_obj_t *t : v->tabs) place(tabs.add<JsonObject>(), t);
    place(c["today"].to<JsonObject>(), v->title);
    if (v->close) place(c["close"].to<JsonObject>(), v->close);
    c["rows"] = lv_obj_get_child_count(v->body);
    if (shown(v->notice)) c["notice"] = text_of(v->notice);
  }
  if (shown(setup_)) out["setup"] = text_of(setup_title_);
  out["brightness"] = drag_level_ >= 0 ? drag_level_ : settings_.brightness;
  out["volume"] = drag_volume_ >= 0 ? drag_volume_ : settings_.volume;
  if (shown(level_)) out["level"] = text_of(level_text_);
  out["picked"] = picked_;
  if (swipe_name_) out["swipe"] = text_of(swipe_name_);  // the map a swipe went to, until it is planned
  out["resetting"] = resetting_;  // a factory reset is under way
  if (tour_) {
    // The tour's card: the step it is at and whether its touch was made, its words, and its keys.
    JsonObject t = out["tour"].to<JsonObject>();
    t["step"] = tour::NAMES[tour_guide_.step()];
    t["done"] = tour_guide_.done();
    t["shown"] = shown(tour_);
    t["title"] = text_of(tour_title_);
    t["body"] = text_of(tour_body_);
    if (tour_end_) place(t["end"].to<JsonObject>(), tour_end_);
    place(t["next"].to<JsonObject>(), tour_next_);
  }
  if (wx_) {
    // The weather page: its title (the station and its category), its line, the tab shown and its lines, its keys.
    JsonObject wx = out["weather"].to<JsonObject>();
    wx["title"] = text_of(wx_title_);
    wx["line"] = text_of(wx_line_);
    wx["tab"] = wx_tab_;
    JsonArray lines = wx["lines"].to<JsonArray>();
    for (uint32_t i = 0; i < lv_obj_get_child_count(wx_list_); ++i) lines.add(text_of(lv_obj_get_child(wx_list_, i)));
    JsonArray tabs = wx["tabs"].to<JsonArray>();
    for (lv_obj_t *t : wx_tabs_) place(tabs.add<JsonObject>(), t);
    lv_obj_t *head = lv_obj_get_parent(wx_title_);
    place(wx["close"].to<JsonObject>(), lv_obj_get_child(head, 0));
    place(wx["refresh"].to<JsonObject>(), lv_obj_get_child(head, 2));
  }
  if (today_) {
    // The day's tally: its line, its lines, how tall each hour's bar is, and its Close key.
    JsonObject today = out["today"].to<JsonObject>();
    today["line"] = today_texts_.empty() ? "" : today_texts_[0];
    JsonArray lines = today["lines"].to<JsonArray>();
    for (size_t i = 1; i < today_texts_.size(); ++i) lines.add(today_texts_[i]);
    JsonArray stats = today["stats"].to<JsonArray>();
    for (lv_obj_t *value : today_stat_values_) stats.add(text_of(value));
    JsonArray bars = today["bars"].to<JsonArray>();
    for (lv_obj_t *bar : today_bars_) bars.add(lv_obj_get_height(bar));
    place(today["close"].to<JsonObject>(), lv_obj_get_child(lv_obj_get_child(today_, 0), 0));
  }
  if (radio_page_) {
    // The radio's page: the tab shown, its line, tiles and gain; the charts' captions and the messages chart's bars;
    // the table of before and since the mark; the spectrum's and the levels' captions; the Details tiles; its keys.
    JsonObject radio = out["radio_page"].to<JsonObject>();
    radio["tab"] = radio_tab_;
    radio["line"] = text_of(radio_line_);
    JsonArray tiles = radio["tiles"].to<JsonArray>();
    for (size_t i = 0; i < 3; ++i)
      tiles.add(std::string(text_of(radio_values_[i])) + " " + text_of(radio_captions_[i]));
    radio["gain"] = text_of(radio_gain_);
    radio["messages"] = text_of(radio_msg_caption_);
    radio["noise"] = text_of(radio_noise_caption_);
    JsonArray bars = radio["message_bars"].to<JsonArray>();
    for (int16_t tall : radio_msg_bars_.tall) bars.add(tall);
    radio["compare"] = text_of(radio_compare_);
    JsonArray table = radio["table"].to<JsonArray>();
    for (auto &row : radio_cells_) {
      std::string line;
      for (lv_obj_t *cell : row) line += std::string(line.empty() ? "" : " | ") + text_of(cell);
      table.add(line);
    }
    radio["spectrum"] = text_of(radio_spectrum_caption_);
    radio["levels"] = text_of(radio_levels_caption_);
    radio["levels_hint"] = text_of(radio_levels_hint_);
    radio["waterfall"] = radio_fall_pixels_ != nullptr;
    JsonArray rows = radio["rows"].to<JsonArray>();
    for (lv_obj_t *row : radio_rows_)
      if (row) rows.add(std::string(text_of(lv_obj_get_child(lv_obj_get_parent(row), 1))) + ": " + text_of(row));
    place(radio["close"].to<JsonObject>(), lv_obj_get_child(lv_obj_get_child(radio_page_, 0), 0));
    place(radio["mark"].to<JsonObject>(), radio_mark_);
    JsonArray tabs = radio["tabs"].to<JsonArray>();
    for (lv_obj_t *t : radio_tabs_) place(tabs.add<JsonObject>(), t);
    lv_obj_t *gain_row = lv_obj_get_parent(radio_gain_);
    place(radio["down"].to<JsonObject>(), lv_obj_get_child(gain_row, 0));
    place(radio["up"].to<JsonObject>(), lv_obj_get_child(gain_row, 2));
    place(radio["auto"].to<JsonObject>(), lv_obj_get_child(gain_row, 3));
  }
  if (shown(card_)) {
    JsonObject card = out["card"].to<JsonObject>();
    card["title"] = text_of(card_title_);
    JsonArray rows = card["rows"].to<JsonArray>();
    // The motion line as it reads: the altitude, the arrow drawn as "up" or "down", and what comes after it.
    const std::string arrow = shown(card_arrow_) ? (card_arrow_way_ > 0 ? " up " : " down ") : " ";
    rows.add(text_of(card_rows_[0]));
    rows.add(text_of(card_rows_[1]) + arrow + text_of(card_after_));
    rows.add(text_of(card_rows_[2]));
    rows.add(text_of(card_rows_[3]));
    // Its photo, as shown: its credit, and the QR code's place.
    if (shown(card_photo_)) {
      card["photo"] = text_of(card_photo_credit_);
      JsonObject qr = card["qr"].to<JsonObject>();
      place(qr, card_qr_);
      qr["size"] = lv_obj_get_width(card_qr_);
    }
    if (shown(card_follow_)) place(card["follow"].to<JsonObject>(), card_follow_);
  }
  // An alert along the top (sightings.h), and where to tap it.
  if (alert_ && shown(alert_)) {
    JsonObject alert = out["alert"].to<JsonObject>();
    alert["text"] = text_of(alert_text_);
    place(alert, alert_);
  }
  out["route_points"] = route_points_;  // the followed aircraft's route as drawn (follow.h route_on), 0 for none
  // The keys down the left edge while an aircraft is followed.
  if (follow_keys_ && shown(follow_keys_)) {
    JsonObject keys = out["follow_keys"].to<JsonObject>();
    if (shown(route_key_)) place(keys["route"].to<JsonObject>(), route_key_);
    if (shown(own_key_)) place(keys["own"].to<JsonObject>(), own_key_);
    place(keys["plane"].to<JsonObject>(), plane_key_);
  }
  JsonArray planes = out["planes"].to<JsonArray>();
  // Where a finger finds each now (view.h spots): on a sweeping scope, only the aircraft its beam has painted.
  for (const auto &p : view::spots(view_)) {
    if (p.x < 0 || p.y < 0 || p.x >= width_ || p.y >= height_) continue;
    JsonObject o = planes.add<JsonObject>();
    o["id"] = p.id;
    o["x"] = p.x;
    o["y"] = p.y;
    o["kind"] = shapes::NAMES[p.kind < shapes::KINDS ? p.kind : 0];
  }
  if (!menu_) return;
  JsonObject menu = out["menu"].to<JsonObject>();
  menu["scroll_y"] = lv_obj_get_scroll_y(menu_list_);
  JsonObject keys = menu["keys"].to<JsonObject>();
  const std::pair<const char *, lv_obj_t *> named[] = {
      {"cancel", menu_cancel_},  {"save", menu_save_},          {"up", menu_up_},           {"down", menu_down_},
      {"check", menu_fw_check_}, {"install", menu_fw_install_}, {"weather", menu_weather_}, {"today", menu_today_},
      {"radio", menu_radio_},
      {"tour", menu_tour_},      {"restart", menu_restart_},    {"reset", menu_reset_},
      {"card_mount", menu_card_.mount}, {"card_clear", menu_card_.clear}, {"card_format", menu_card_.format},
      {"card_stop", menu_card_.stop}};
  for (const auto &k : named) {
    if (!k.second) continue;
    JsonObject key = keys[k.first].to<JsonObject>();
    place(key, k.second);
  }
  if (menu_fw_line_) menu["firmware"] = text_of(menu_fw_line_);
  // The map card's lines, as the glass shows them.
  if (menu_card_.box) {
    JsonObject card = menu["card"].to<JsonObject>();
    const std::pair<const char *, lv_obj_t *> lines[] = {{"about", menu_card_.about}, {"bus", menu_card_.bus},
                                                         {"space", menu_card_.space}, {"kept", menu_card_.kept},
                                                         {"since", menu_card_.since}, {"note", menu_card_.note}};
    for (const auto &l : lines)
      if (shown(l.second) && shown(lv_obj_get_parent(l.second))) card[l.first] = text_of(l.second);
  }
  if (shown(menu_fw_install_)) menu["install"] = text_of(lv_obj_get_child(menu_fw_install_, 0));
  JsonArray rows = menu["rows"].to<JsonArray>();
  const auto &table = menu::rows();
  for (size_t i = 0; i < table.size() && i < menu_rows_.size(); ++i) {
    JsonObject r = rows.add<JsonObject>();
    r["key"] = table[i].key;
    r["shown"] = shown(menu_rows_[i]);
    r["value"] = text_of(menu_values_[i]);
    r["pending"] = menu::shown(table[i], menu_settings_) != menu::shown(table[i], settings_);
    // The row's children: its name, the key back, its value (or the field it is typed in), the key on. A switch is
    // both keys: a tap turns it over either way.
    if (menu_switches_[i]) {
      place(r["back"].to<JsonObject>(), menu_switches_[i]);
      place(r["on"].to<JsonObject>(), menu_switches_[i]);
      r["switch"] = true;
    } else if (menu::steps(table[i])) {
      place(r["back"].to<JsonObject>(), lv_obj_get_child(menu_rows_[i], 1));
      place(r["on"].to<JsonObject>(), lv_obj_get_child(menu_rows_[i], 3));
    }
    if (menu_fields_[i]) place(r["edit"].to<JsonObject>(), menu_fields_[i]);
  }
  if (menu_wifi_) {
    menu["wifi"] = text_of(menu_wifi_value_);
    place(keys["wifi"].to<JsonObject>(), menu_wifi_);
  }
  if (ask_page_) {
    // The question asked before a restart or a factory reset: its title and its two keys.
    JsonObject ask = menu["ask"].to<JsonObject>();
    ask["title"] = text_of(ask_title_);
    ask["yes_label"] = text_of(lv_obj_get_child(ask_yes_, 0));
    place(ask["yes"].to<JsonObject>(), ask_yes_);
    place(ask["no"].to<JsonObject>(), ask_no_);
  }
  if (editor_) {
    JsonObject ed = menu["editor"].to<JsonObject>();
    ed["title"] = text_of(editor_title_);
    ed["text"] = text_of(editor_text_);
    ed["hint"] = text_of(editor_hint_);
    ed["refused"] = !editor_error_.empty();
    place(ed["done"].to<JsonObject>(), editor_done_key_);
    if (editor_locate_) place(ed["locate"].to<JsonObject>(), editor_locate_);
    JsonArray ks = ed["keys"].to<JsonArray>();
    for (size_t i = 0; i < board_keys_.size() && i < board_key_objs_.size(); ++i) {
      JsonObject k = ks.add<JsonObject>();
      // A key by what it types, or what it does: "Del", "<", ">", "Aa", "123".
      k["key"] = board_.face(board_keys_[i]);
      place(k, board_key_objs_[i]);
    }
  }
  if (color_page_) {
    // The color picker: the color as chosen so far, its keys, its swatches by name and its sliders by channel.
    JsonObject cp = menu["color"].to<JsonObject>();
    cp["color"] = colorpick::hex_of(color_now_);
    cp["note"] = text_of(color_note_);
    place(cp["done"].to<JsonObject>(), color_done_key_);
    place(cp["cancel"].to<JsonObject>(), color_cancel_);
    place(cp["hex"].to<JsonObject>(), color_hex_);
    JsonObject sw = cp["swatches"].to<JsonObject>();
    for (size_t i = 0; i < color_swatches_.size(); ++i)
      place(sw[colors::PHOSPHORS[i].name].to<JsonObject>(), color_swatches_[i]);
    JsonArray sl = cp["sliders"].to<JsonArray>();
    for (int i = 0; i < 3; ++i) {
      JsonObject s = sl.add<JsonObject>();
      s["name"] = colorpick::CHANNELS[i];
      s["value"] = colorpick::channel(color_now_, i);
      place(s["rail"].to<JsonObject>(), color_rails_[i]);
      place(s["number"].to<JsonObject>(), color_values_[i]);
    }
  }
  if (picker_) {
    JsonObject pk = menu["picker"].to<JsonObject>();
    pk["line"] = text_of(picker_line_);
    place(pk["back"].to<JsonObject>(), picker_back_);
    JsonArray items = pk["items"].to<JsonArray>();
    for (uint32_t i = 0; i < lv_obj_get_child_count(picker_list_); ++i) {
      lv_obj_t *item = lv_obj_get_child(picker_list_, i);
      if (lv_obj_check_type(item, &lv_label_class)) continue;  // a heading
      // A known network's row: its item first, then its keys.
      lv_obj_t *row = lv_obj_has_flag(item, LV_OBJ_FLAG_CLICKABLE) ? nullptr : item;
      if (row) item = lv_obj_get_child(row, 0);
      JsonObject it = items.add<JsonObject>();
      it["name"] = text_of(lv_obj_get_child(item, 0));
      place(it, item);
      if (row) {
        JsonArray ks = it["keys"].to<JsonArray>();
        for (uint32_t k = 1; k < lv_obj_get_child_count(row); ++k)
          place(ks.add<JsonObject>(), lv_obj_get_child(row, k));
      }
    }
  }
}

void Skyscope::handle_probe_(AsyncWebServerRequest *request, const std::string &url, const std::string &body) {
  if (url == "/api/touch") {
    JsonDocument in;
    const touch::Script script =
        deserializeJson(in, body)
            ? touch::Script{}
            : touch::gesture(in["gesture"] | "", in["x"] | -1, in["y"] | -1, in["x1"] | -1, in["y1"] | -1,
                             in["ms"] | 0);
    const int x = in["x"] | -1, y = in["y"] | -1;
    // Anywhere on the glass: the calendar beside the map too (calpage.cpp).
    if (script.empty() || x < 0 || y < 0 || x >= screen_width_ || y >= screen_height_ ||
        (in["gesture"] == "drag" && ((in["x1"] | -1) < 0 || (in["y1"] | -1) < 0))) {
      request->send(400, "application/json", "{\"error\":\"gesture\"}");
      return;
    }
    // One touch at a time (this task alone keeps this).
    const uint32_t now = millis();
    ticks::expire(probe_busy_until_, now);
    if (probe_busy_until_) {
      request->send(409, "application/json", "{\"error\":\"busy\"}");
      return;
    }
    probe_busy_until_ = now + touch::length(script) + 100;
    this->defer([this, script]() { this->probe_touch_start_(script); });
    const std::string answer = "{\"ms\":" + std::to_string(touch::length(script)) + "}";
    request->send(200, "application/json", answer.c_str());
    return;
  }
  if (url == "/api/screenshot") {
    this->send_screenshot_(request);
    return;
  }
  // /api/ui: described on the loop, waited for here.
  struct Answer {
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    std::string json;
    ~Answer() { vSemaphoreDelete(done); }
  };
  auto answer = std::make_shared<Answer>();
  this->defer([this, answer]() {
    JsonDocument doc;
    describe_ui_(doc.to<JsonObject>());
    serializeJson(doc, answer->json);
    xSemaphoreGive(answer->done);
  });
  if (xSemaphoreTake(answer->done, pdMS_TO_TICKS(3000)) != pdTRUE) {
    request->send(503, "application/json", "{\"error\":\"busy\"}");
    return;
  }
  auto *response = request->beginResponse(200, "application/json", answer->json);
  response->addHeader("Cache-Control", "no-store");
  request->send(response);
}
// The glass as a picture: drawn again into a frame in PSRAM on the loop (which owns LVGL), every object as it is
// shown, and sent from here. The frame is freed as soon as it is sent, so it takes no memory between pictures.
void Skyscope::send_screenshot_(AsyncWebServerRequest *request) {
  struct Shot {
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    uint8_t *data = nullptr;
    size_t size = 0;
    bool taken = false;
    ~Shot() {
      vSemaphoreDelete(done);
      heap_caps_free(data);
    }
  };
  const int width = screen_width_, height = screen_height_;  // the whole glass, the calendar beside the map too
  const uint32_t stride = ((uint32_t) width * 2 + 3) & ~3u;
  auto shot = std::make_shared<Shot>();
  shot->size = BMP_HEADER + (size_t) stride * height;
  shot->data = static_cast<uint8_t *>(heap_caps_malloc(shot->size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!shot->data) {
    request->send(503, "application/json", "{\"error\":\"memory\"}");
    return;
  }
  bmp_header(shot->data, width, height, stride);
  this->defer([shot, width, height, stride]() {
    lv_draw_buf_t buf;
    shot->taken = lv_draw_buf_init(&buf, width, height, LV_COLOR_FORMAT_RGB565, stride, shot->data + BMP_HEADER,
                                   shot->size - BMP_HEADER) == LV_RESULT_OK &&
                  lv_snapshot_take_to_draw_buf(lv_screen_active(), LV_COLOR_FORMAT_RGB565, &buf) == LV_RESULT_OK;
    xSemaphoreGive(shot->done);
  });
  // Waited for here; if the loop is too slow, the frame is freed when the loop is done with it, not before.
  if (xSemaphoreTake(shot->done, pdMS_TO_TICKS(5000)) != pdTRUE || !shot->taken) {
    request->send(503, "application/json", "{\"error\":\"busy\"}");
    return;
  }
  auto *response = request->beginResponse(200, "image/bmp", shot->data, shot->size);
  response->addHeader("Cache-Control", "no-store");
  request->send(response);  // sent whole before it returns, so the frame is still there
}
}  // namespace esphome::skyscope
#endif
