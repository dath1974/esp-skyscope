#pragma once
// The settings the Skyscope's own menu offers (a long press on the map opens it), one row each: what it is called, the
// values its arrows step through, how it is typed on the menu's keyboard (keyboard.h), and the maps it applies to. A
// row with choices steps through them; a row with a pad is typed as well, or only, where it has no choices. A row's
// change goes through settings.h apply(), as the web page's does, so the menu offers nothing the settings would refuse
// (tests/test_host.cpp walks every value of every row through it). The place is found by a search (places.h), as on
// the web page.
#include <ArduinoJson.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "colorpick.h"
#include "keyboard.h"
#include "settings.h"

namespace sky::menu {
using keyboard::Pad;

// PLACE is the place to watch: its name, or its coordinates, and a search to find another. COLOR is a color, shown on
// its key and chosen on a picker of its own (colorpick.h).
enum Kind : uint8_t { TEXT, NUMBER, FLAG, PLACE, COLOR };
struct Choice {
  const char *value;  // as JSON takes it: a word, or a whole number written out
  const char *label;  // as the Skyscope shows it
};
// The maps a row applies to, a bit a MapStyle.
constexpr uint16_t bit(MapStyle m) { return (uint16_t) (1u << m); }
constexpr uint16_t ALL = 0xFFFF;
constexpr uint16_t TILE_MAPS = ALL & ~bit(RADAR);
constexpr uint16_t DRAWN = bit(STREETS) | bit(OSM) | bit(SATELLITE) | bit(TOPO) | bit(CUSTOM);
constexpr uint16_t NAMED = bit(STREETS) | bit(SATELLITE);
constexpr uint16_t SCOPE = bit(RADAR);

struct Row {
  const char *key, *name;
  Kind kind;
  std::vector<Choice> choices;  // TEXT and NUMBER; a FLAG is on or off
  uint16_t maps = ALL;
  Pad pad = keyboard::NONE;  // typed on the keyboard, and how
  const char *unit = "";     // after a number typed that is none of the choices: "12 NM"
  const char *hint = "";     // what the keyboard says under the text: what the value may be
  std::vector<const char *> needs = {};  // flags that must be on, or words that must be set, for the row to show
  size_t most = 0;  // bytes the keyboard takes; 0 for its pad's own
  bool speaker = false;  // only on a Skyscope with a speaker (settings.h speaker_fitted)
  bool radio = false;    // only on a Skyscope with a radio (settings.h radio_fitted)
  bool big = false;      // only on a big glass (settings.h big_glass)
};

// The radio's gains as a row's choices: automatic, then every one the tuner has, its value in tenths of a dB.
inline std::vector<Choice> gain_choices() {
  static std::vector<std::string> words;  // the choices' text, kept as long as the table
  if (words.empty()) {
    words.push_back("-1");
    words.push_back(hearing::gain_words(hearing::AUTO));
    for (int g : hearing::gains()) {
      words.push_back(std::to_string(g));
      words.push_back(hearing::gain_words(g));
    }
  }
  std::vector<Choice> out;
  for (size_t i = 0; i + 1 < words.size(); i += 2) out.push_back({words[i].c_str(), words[i + 1].c_str()});
  return out;
}

inline const std::vector<Row> &rows() {
  using namespace keyboard;
  static const std::vector<Row> table = {
      // Place: where to center the map
      {.key = "place", .name = "Name", .kind = PLACE, .pad = WORDS,
       .hint = "Airport code (KJFK), airport name, town, or an address; press Locate for approximate current location",
       .most = 60},
      {.key = "lat", .name = "Latitude", .kind = NUMBER, .pad = DECIMAL,
       .hint = "Degrees, -85 to 85: north positive, south negative"},
      {.key = "lon", .name = "Longitude", .kind = NUMBER, .pad = DECIMAL,
       .hint = "Degrees, -180 to 180: east positive, west negative"},
      {"range_nm", "Range", NUMBER,
       {{"2", "2 NM"}, {"3", "3 NM"}, {"5", "5 NM"}, {"7", "7 NM"}, {"10", "10 NM"}, {"15", "15 NM"}, {"20", "20 NM"},
        {"25", "25 NM"}, {"30", "30 NM"}, {"40", "40 NM"}, {"50", "50 NM"}, {"60", "60 NM"}, {"80", "80 NM"},
        {"100", "100 NM"}, {"150", "150 NM"}, {"200", "200 NM"}, {"250", "250 NM"}, {"500", "500 NM"},
        {"1000", "1000 NM"}, {"2000", "2000 NM"}, {"3000", "3000 NM"}, {"5000", "5000 NM"}},
       ALL, WHOLE, " NM", "Nautical miles to the nearer edge, 1 to 5000; aircraft come from 250 NM around at most"},
      {.key = "weather_station", .name = "Weather station", .kind = TEXT, .pad = WORDS,
       .hint = "A METAR station (KJFK) for the weather page, leave blank for the nearest station", .most = 4},

      // Map: the map under the aircraft, and how it looks.
      {"map", "Map", TEXT,
       {{"radar", "Radar"}, {"streets", "Streets"}, {"osm", "OSM"}, {"satellite", "Satellite"}, {"topo", "Topo"},
        {"sectional", "Sectional"}, {"ifr_low", "IFR low"}, {"ifr_high", "IFR high"}, {"custom", "Custom"}}},
      // The custom map's server: shown only for that map, which the arrows offer whether or not one is set yet.
      {.key = "custom_url", .name = "Tile server", .kind = TEXT, .maps = bit(CUSTOM), .pad = WORDS,
       .hint = "A server's 256-pixel PNG or JPEG tiles, with {z}, {x} and {y}: https://example.com/{z}/{x}/{y}.png",
       .most = 200},
      {"theme", "Appearance", TEXT, {{"dark", "Dark"}, {"light", "Light"}}, TILE_MAPS},
      {"map_brightness", "Brightness", NUMBER,
       {{"30", "30%"}, {"40", "40%"}, {"50", "50%"}, {"60", "60%"}, {"70", "70%"}, {"80", "80%"}, {"90", "90%"},
        {"100", "100%"}},
       TILE_MAPS, WHOLE, "%", "Percent of the map's light, 10 to 100"},
      {"tile_scale", "Text", NUMBER, {{"0", "Default"}, {"1", "Small"}, {"2", "Large"}}, DRAWN},
      {"place_names", "Place names", FLAG, {}, NAMED},
      {.key = "tint", .name = "Phosphor color", .kind = COLOR, .maps = SCOPE},
      {"scope", "Scope overlay", FLAG, {}, SCOPE},
      {"sweep", "Beam sweeps", FLAG, {}, SCOPE},

      // Map Overlays: what is drawn on top of it.
      {"rings", "Range rings", FLAG, {}},
      {"airspace", "Airspace", FLAG, {}},
      {"radar_overlay", "Weather radar", FLAG, {}, TILE_MAPS},
      {.key = "radar_loop", .name = "Radar loop", .kind = FLAG, .maps = TILE_MAPS, .needs = {"radar_overlay"}},

      // Aircraft: how each aircraft is drawn.
      {"marker", "Marker", TEXT, {{"type", "By type"}, {"plane", "Airplane"}, {"arrow", "Arrow"}, {"dot", "Dot"}}},
      {"label", "Labels", TEXT,
       {{"auto", "Auto"}, {"none", "None"}, {"callsign", "Callsign"}, {"altitude", "Altitude"}, {"full", "Full"},
        {"scope", "Scope"}}},
      {"by_altitude", "Color by altitude", FLAG, {}},
      {"track_s", "Tracks", NUMBER, {{"0", "Off"}, {"30", "30 s"}, {"60", "1 min"}, {"120", "2 min"}, {"300", "5 min"}},
       ALL, WHOLE, " s", "Seconds of track behind each aircraft, 0 to 300"},
      {"glide", "Smooth motion", FLAG, {}},
      {"photos", "Photos", FLAG, {}},

      // Aircraft Filter: the aircraft shown, and the ones always shown.
      {"most", "Max aircraft", NUMBER,
       {{"5", "5"}, {"10", "10"}, {"15", "15"}, {"20", "20"}, {"30", "30"}, {"40", "40"}, {"60", "60"}},
       ALL, WHOLE, "", "1 to 60"},
      {.key = "alt_min", .name = "Lowest", .kind = NUMBER, .pad = WHOLE, .unit = " ft",
       .hint = "Feet, 0 to 60000, and no higher than the highest"},
      {.key = "alt_max", .name = "Highest", .kind = NUMBER, .pad = WHOLE, .unit = " ft",
       .hint = "Feet, 0 to 60000, and no lower than the lowest"},
      {"ground", "Ground", FLAG, {}},
      {.key = "watch", .name = "Watched", .kind = TEXT, .pad = WORDS,
       .hint = "Comma separated list of aircraft and highlight color (space separated) by registration, callsign, or "
               "ICAO hex. Valid colors include red, orange, amber, green, blue, and purple. Example: N12345 red, "
               "BAW123 blue",
       .most = 240},

      // Alerts: an aircraft passing close by, along the top as a watched one is (watched aircraft and emergencies always).
      {"overhead", "Aircraft nearby", FLAG, {}},
      {.key = "overhead_nm", .name = "Within", .kind = NUMBER,
       .choices = {{"1", "1 NM"}, {"2", "2 NM"}, {"3", "3 NM"}, {"5", "5 NM"}, {"10", "10 NM"}},
       .pad = WHOLE, .unit = " NM", .hint = "Nautical miles from the place, 1 to 20", .needs = {"overhead"}},
      {.key = "overhead_ft", .name = "Below", .kind = NUMBER,
       .choices = {{"1000", "1000 ft"}, {"2000", "2000 ft"}, {"3000", "3000 ft"}, {"5000", "5000 ft"},
                   {"10000", "10000 ft"}, {"20000", "20000 ft"}},
       .pad = WHOLE, .unit = " ft", .hint = "Feet, 500 to 60000", .needs = {"overhead"}},

      // Follow an aircraft: one aircraft, wherever it flies.
      {.key = "follow", .name = "Aircraft", .kind = TEXT, .pad = WORDS,
       .hint = "Aircraft to follow (anywhere): registration (N12345, G-EUPT), callsign (BAW286) or flight number "
               "(BA 286). Empty to stop",
       .most = 12},
      {.key = "follow_label", .name = "Its label", .kind = TEXT,
       .choices = {{"auto", "As the others"}, {"none", "None"}, {"callsign", "Callsign"}, {"altitude", "Altitude"},
                   {"full", "Full"}, {"scope", "Scope"}},
       .needs = {"follow"}},
      {.key = "follow_track_min", .name = "Its track", .kind = NUMBER,
       .choices = {{"0", "Whole flight"}, {"15", "15 min"}, {"30", "30 min"}, {"60", "1 hour"}, {"120", "2 hours"},
                   {"240", "4 hours"}, {"480", "8 hours"}},
       .pad = WHOLE, .unit = " min",
       .hint = "Minutes of the followed aircraft's track, up to 1440; 0 for its whole flight",
       .needs = {"follow"}},
      // The flight's times (trip.h): the box along the bottom after it lands, then the Last flight key.
      {.key = "flight_box_min", .name = "Times after landing", .kind = NUMBER,
       .choices = {{"5", "5 min"}, {"15", "15 min"}, {"30", "30 min"}, {"60", "1 hour"}, {"120", "2 hours"},
                   {"0", "Until dismissed"}},
       .pad = WHOLE, .unit = " min",
       .hint = "Minutes the flight's times stay after it lands, up to 1440; 0 until a tap dismisses them"},
      {.key = "flight_key_min", .name = "Last flight key", .kind = NUMBER,
       .choices = {{"5", "5 min"}, {"15", "15 min"}, {"30", "30 min"}, {"60", "1 hour"}, {"240", "4 hours"},
                   {"1440", "1 day"}, {"10080", "1 week"}, {"0", "Always"}},
       .pad = WHOLE, .unit = " min",
       .hint = "Minutes the key that brings the last flight's times back stays, up to 10080; 0 for always"},

      // Source: where the aircraft come from.
      {"feed", "Source", TEXT,
       {{"adsb_fi", "adsb.fi"}, {"adsb_lol", "adsb.lol"}, {"receiver", "Network receiver"}, {"radio", "USB radio"}}},
      {"fallback", "Fall back", FLAG, {}},
      {.key = "receiver_url", .name = "Receiver address", .kind = TEXT, .pad = WORDS,
       .hint = "A receiver's aircraft.json: http://receiver.local/tar1090/data/aircraft.json", .most = 160},
      {"refresh_s", "Refresh", NUMBER, {{"5", "5 s"}, {"10", "10 s"}, {"15", "15 s"}, {"30", "30 s"}, {"60", "1 min"}},
       ALL, WHOLE, " s", "Seconds between reports, 3 to 300"},
      // The radio's tuner, on a Skyscope with one: its page (radiopage.cpp) shows what each gain hears.
      {.key = "radio_gain", .name = "Radio gain", .kind = NUMBER, .choices = gain_choices(), .radio = true},

      // Screen: the glass itself, and its clock.
      {"brightness", "Brightness", NUMBER,
       {{"5", "5%"}, {"10", "10%"}, {"20", "20%"}, {"30", "30%"}, {"40", "40%"}, {"50", "50%"}, {"60", "60%"},
        {"70", "70%"}, {"80", "80%"}, {"90", "90%"}, {"100", "100%"}},
       ALL, WHOLE, "%", "Percent, 0 to 100"},
      {"sleep_min", "Auto off", NUMBER,
       {{"0", "Never"}, {"1", "1 min"}, {"5", "5 min"}, {"10", "10 min"}, {"15", "15 min"}, {"30", "30 min"},
        {"60", "1 hour"}, {"120", "2 hours"}},
       ALL, WHOLE, " min", "Minutes without a touch, 0 for never, up to 1440"},
      {"bedtime", "Bedtime", FLAG, {}},
      {.key = "bed_off", .name = "Off at", .kind = TEXT, .pad = CLOCK, .hint = "The time of day, 22:00",
       .needs = {"bedtime"}},
      {.key = "bed_wake", .name = "On again", .kind = FLAG, .needs = {"bedtime"}},
      {.key = "bed_on", .name = "On at", .kind = TEXT, .pad = CLOCK, .hint = "The time of day, 07:00",
       .needs = {"bedtime", "bed_wake"}},
      // With the screen off: the aircraft still asked for, and the alerts that turn it on or keep it on.
      {"sleep_poll", "Track aircraft while off", FLAG, {}},
      {.key = "sleep_refresh_s", .name = "Refresh while off", .kind = NUMBER,
       .choices = {{"30", "30 s"}, {"60", "1 min"}, {"120", "2 min"}, {"300", "5 min"}, {"600", "10 min"}},
       .pad = WHOLE, .unit = " s",
       .hint = "Seconds between the exchanges' reports with the screen off, 10 to 900; a radio or a receiver keeps "
               "its own pace",
       .needs = {"sleep_poll"}},
      {.key = "alert_wake", .name = "Wake on alerts", .kind = FLAG, .needs = {"sleep_poll"}},
      {"alert_awake", "On for alerts", FLAG, {}},
      // Always shown: bedtime goes by it, and so do the day's tally (from midnight) and the weather's times.
      {"timezone", "Time zone", TEXT,
       {{"UTC0", "UTC"}, {"EST5EDT,M3.2.0,M11.1.0", "US Eastern"}, {"CST6CDT,M3.2.0,M11.1.0", "US Central"},
        {"MST7MDT,M3.2.0,M11.1.0", "US Mountain"}, {"MST7", "US Arizona"}, {"PST8PDT,M3.2.0,M11.1.0", "US Pacific"},
        {"AKST9AKDT,M3.2.0,M11.1.0", "US Alaska"}, {"HST10", "US Hawaii"}, {"<-03>3", "Brazil"},
        {"GMT0BST,M3.5.0/1,M10.5.0", "UK, Ireland"}, {"CET-1CEST,M3.5.0,M10.5.0/3", "Central Europe"},
        {"EET-2EEST,M3.5.0/3,M10.5.0/4", "Eastern Europe"}, {"IST-5:30", "India"}, {"CST-8", "China"},
        {"JST-9", "Japan, Korea"}, {"AEST-10AEDT,M10.1.0,M4.1.0/3", "Sydney"},
        {"NZST-12NZDT,M9.5.0,M4.1.0/3", "New Zealand"}},
       ALL, WORDS, "", "Another zone as a POSIX TZ string: CET-1CEST,M3.5.0,M10.5.0/3"},
      {"metric", "Units", FLAG, {}},
      // Another way up restarts the Skyscope when the menu is saved.
      {"rotation", "Rotation", NUMBER,
       {{"0", "0\xC2\xB0"}, {"90", "90\xC2\xB0"}, {"180", "180\xC2\xB0"}, {"270", "270\xC2\xB0"}}},
      // On a big glass, the calendar beside the map (calpage.cpp).
      {.key = "calendar_panel", .name = "Calendar", .kind = TEXT,
       .choices = {{"off", "Off"}, {"day", "Day"}, {"week", "Week"}, {"month", "Month"}}, .big = true},

      // Sound: the speaker, on a Skyscope that has one.
      {.key = "volume", .name = "Volume", .kind = NUMBER,
       .choices = {{"0", "Off"}, {"10", "10%"}, {"20", "20%"}, {"30", "30%"}, {"40", "40%"}, {"50", "50%"},
                   {"60", "60%"}, {"70", "70%"}, {"80", "80%"}, {"90", "90%"}, {"100", "100%"}},
       .pad = WHOLE, .unit = "%", .hint = "Percent, 0 (silent) to 100", .speaker = true},
      {.key = "sound_watched", .name = "Watched aircraft", .kind = FLAG, .speaker = true},
      {.key = "sound_emergency", .name = "Emergencies", .kind = FLAG, .speaker = true},
      {.key = "sound_overhead", .name = "Close by", .kind = FLAG, .speaker = true},
      {.key = "clicks", .name = "Clicks", .kind = FLAG, .speaker = true},
      // Bedtime's own switch is the Skyscope's: these show whether or not it is on.
      {.key = "quiet_bedtime", .name = "Quiet at bedtime", .kind = FLAG, .speaker = true},
      {.key = "distress_always", .name = "Hijack and distress", .kind = FLAG, .needs = {"quiet_bedtime"},
       .speaker = true},

      // Network: the Wi-Fi network comes first in this group (menu.cpp), then the web page's password: never shown,
      // only whether there is one; typed anew, or left empty for none.
      {.key = "password", .name = "Web password", .kind = TEXT, .pad = WORDS,
       .hint = "The web page's and the API's password (the user is admin), up to 32 characters; empty for none",
       .most = 32},
  };
  return table;
}

// The menu's groups, each from the row of its first key to the next group's: a heading over its rows. The web page's
// parts have the same names in the same order.
struct Group {
  const char *first_key, *name;
};
inline const std::vector<Group> &groups() {
  static const std::vector<Group> table = {
      {"place", "Location"},           {"map", "Map"},                {"rings", "Map Overlays"},
      {"marker", "Aircraft"},       {"most", "Aircraft Filter"},    {"overhead", "Alerts"},
      {"follow", "Follow an aircraft"}, {"feed", "Source"},            {"brightness", "Screen"},
      {"volume", "Sound"},          {"password", "Network"}};
  return table;
}
// The group a row is the first of, or nullptr.
inline const Group *group_starting(const Row &row) {
  for (const auto &g : groups())
    if (std::string(g.first_key) == row.key) return &g;
  return nullptr;
}

// How many columns of groups the menu has on a page this many millimeters wide: one on a small glass, two on the
// 10.1-inch one standing up (or beside its calendar), three with it lying down.
constexpr float COLUMN_MM = 62;
constexpr int MOST_COLUMNS = 3;
inline int columns_for(float page_mm) { return std::max(1, std::min(MOST_COLUMNS, (int) (page_mm / COLUMN_MM))); }

// Which of `columns` each group goes in, by the groups' heights: their order kept, down one column and on to the next,
// with the tallest column as short as that allows.
inline std::vector<int> shared_out(const std::vector<int> &heights, int columns) {
  auto fill = [&](int most) {
    std::vector<int> in;
    int column = 0, used = 0;
    for (int h : heights) {
      if (used > 0 && used + h > most) {
        ++column;
        used = 0;
      }
      used += h;
      in.push_back(column);
    }
    return in;
  };
  int most = 1, all = 0;
  for (int h : heights) {
    most = std::max(most, h);
    all += h;
  }
  while (most < all && fill(most).back() >= columns) ++most;
  return fill(most);
}

inline bool steps(const Row &row) { return row.kind == FLAG || !row.choices.empty(); }
// A flag that is on or off is a switch on the glass; Units, the one flag that is neither, keeps its arrows.
inline bool switched(const Row &row) { return row.kind == FLAG && std::string(row.key) != "metric"; }
inline bool typed(const Row &row) { return row.pad != keyboard::NONE; }
inline bool colored(const Row &row) { return row.kind == COLOR; }
// A COLOR row's color in `s`.
inline uint32_t color_of(const Row &row, const Settings &s) { return std::string(row.key) == "tint" ? s.tint : 0; }
// `s` with a COLOR row's color picked: lit enough for a scope (colors.h phosphor_lit), as the settings would keep it.
inline void color_in(const Row &row, Settings &s, uint32_t color) {
  if (std::string(row.key) == "tint") s.tint = colors::phosphor_lit(color);
}
inline size_t most_typed(const Row &row) {
  if (row.most) return row.most;
  return row.pad == keyboard::CLOCK ? 5 : row.pad == keyboard::WORDS ? 60 : 12;
}

// Whether a row shows for `s`: it applies to the map and to this Skyscope (the sound only with a speaker, the gain
// only with a radio, the calendar beside the map only on a big glass), the flags it needs are on and the words it needs are set (the followed aircraft's label and
// track only while an aircraft is followed).
inline bool applies(const Row &row, const Settings &s) {
  if (!(row.maps & bit(s.map))) return false;
  if (row.speaker && !speaker_fitted) return false;
  if (row.radio && !radio_fitted) return false;
  if (row.big && !big_glass) return false;
  if (row.needs.empty()) return true;
  JsonDocument doc;
  to_json(s, doc.to<JsonObject>());
  for (const char *key : row.needs) {
    JsonVariantConst v = doc[key];
    const bool on = v.is<bool>() ? v.as<bool>() : v.is<const char *>() && *v.as<const char *>();
    if (!on) return false;
  }
  return true;
}

// A row's value as the keyboard starts from it: the number or the words, the place's name, coordinates to five places
// (none before there is a place), the watched aircraft each with its color.
inline std::string text_of(const Row &row, const Settings &s) {
  const std::string key = row.key;
  if (row.kind == PLACE) return s.place;
  if (key == "lat" || key == "lon") {
    if (!s.located) return "";
    char text[24];
    std::snprintf(text, sizeof(text), "%.5f", key == "lat" ? s.lat : s.lon);
    return text;
  }
  if (key == "watch") {
    std::string out;
    for (const auto &w : s.watch) out += (out.empty() ? "" : ", ") + w.id + " " + WATCH_COLORS[w.color];
    return out;
  }
  JsonDocument doc;
  to_json(s, doc.to<JsonObject>());
  JsonVariantConst v = doc[row.key];
  if (row.kind == NUMBER) return std::to_string(v.as<int>());
  if (row.kind == FLAG) return v.as<bool>() ? "true" : "false";
  return v.as<const char *>() ? v.as<const char *>() : "";
}

// What a row shows for `s`: its choice's label, "On" or "Off", or what was typed (a number with its unit).
inline std::string shown(const Row &row, const Settings &s) {
  const std::string key = row.key;
  if (row.kind == PLACE) {
    if (!s.place.empty()) return s.place;
    if (!s.located) return "Not set";
    char text[40];
    std::snprintf(text, sizeof(text), "%.3f, %.3f", s.lat, s.lon);
    return text;
  }
  if (key == "watch") return s.watch.empty() ? "None" : std::to_string(s.watch.size()) + " aircraft";
  if (row.kind == COLOR) return colorpick::name_of(color_of(row, s));
  if (key == "password") return s.password.empty() ? "None" : "Set";
  const std::string now = text_of(row, s);
  if (row.kind == FLAG) {
    // Units is the one flag that is not on or off.
    if (key == "metric") return now == "true" ? "Metric" : "ft, kt";
    return now == "true" ? "On" : "Off";
  }
  for (const auto &c : row.choices)
    if (now == c.value) return c.label;
  if (now.empty()) return key == "lat" || key == "lon" ? "Not set" : "None";
  return row.kind == NUMBER ? now + row.unit : now;
}

// `s` with `row` one step on (`step` 1) or back (-1). Words go around; numbers stop at their ends, and a number between
// two choices steps to the next one its way. The source skips a receiver where none is set, and the radio on a Skyscope
// without one. False when nothing changes or the settings refuse it.
inline bool stepped(const Row &row, Settings &s, int step) {
  if (!steps(row)) return false;
  JsonDocument now;
  to_json(s, now.to<JsonObject>());
  JsonDocument change;
  if (row.kind == FLAG) {
    change[row.key] = !now[row.key].as<bool>();
  } else {
    const int count = (int) row.choices.size();
    int at = -1;
    if (row.kind == NUMBER) {
      const int value = now[row.key].as<int>();
      for (int i = 0; i < count; ++i)
        if (std::atoi(row.choices[i].value) == value) at = i;
      if (at < 0) {
        // Between choices: the first above it going on, the last below it going back.
        at = step > 0 ? count : -1;
        for (int i = 0; i < count; ++i) {
          const int c = std::atoi(row.choices[i].value);
          if (step > 0 && c > value) { at = i - 1; break; }
          if (step < 0 && c < value) at = i + 1;
        }
      }
      const int next = at + step;
      if (next < 0 || next >= count) return false;
      change[row.key] = std::atoi(row.choices[next].value);
    } else {
      const std::string value = now[row.key].as<const char *>();
      for (int i = 0; i < count; ++i)
        if (value == row.choices[i].value) at = i;
      // One typed that is none of the choices: the first going on, the last going back.
      int next = at < 0 ? (step > 0 ? count - 1 : 0) : at;
      for (int tries = 0; tries < count; ++tries) {
        next = (next + step + count) % count;
        // A receiver is skipped while it has no address. The custom map is not: its server is typed once it is
        // chosen (a swipe skips it until then, swipe.h).
        if (std::string(row.key) == "feed" && std::string(row.choices[next].value) == "receiver" &&
            s.receiver_url.empty())
          continue;
        if (std::string(row.key) == "feed" && std::string(row.choices[next].value) == "radio" && !radio_fitted)
          continue;
        break;
      }
      if (next == at) return false;
      change[row.key] = row.choices[next].value;
    }
  }
  std::string error;
  return apply(change.as<JsonObjectConst>(), s, error);
}

// `s` with `row` set to what was typed. False, with `s` as it was, when the settings refuse it. Coordinates typed by
// hand are no longer the place found, so the place's name goes with them.
inline bool typed_in(const Row &row, Settings &s, const std::string &typed) {
  const std::string text = keyboard::trimmed(typed), key = row.key;
  JsonDocument change;
  if (row.kind == NUMBER) {
    if (text.empty()) return false;
    char *end = nullptr;
    if (row.pad == keyboard::DECIMAL) {
      change[row.key] = std::strtod(text.c_str(), &end);
    } else {
      const long n = std::strtol(text.c_str(), &end, 10);
      change[row.key] = (int) std::max<long>(-100000, std::min<long>(100000, n));
    }
    if (*end) return false;
    if (key == "lat" || key == "lon") change["place"] = "";
  } else if (key == "watch") {
    // "N12345 red, BAW123": each an aircraft and its color, red where none is given.
    JsonArray list = change["watch"].to<JsonArray>();
    size_t from = 0;
    while (from <= text.size()) {
      size_t to = text.find_first_of(",\n", from);
      if (to == std::string::npos) to = text.size();
      const std::string item = keyboard::trimmed(text.substr(from, to - from));
      from = to + 1;
      if (item.empty()) continue;
      const size_t gap = item.find(' ');
      JsonObject w = list.add<JsonObject>();
      w["id"] = item.substr(0, gap);
      std::string color = gap == std::string::npos ? "red" : keyboard::trimmed(item.substr(gap));
      for (char &c : color) c = (char) std::tolower((unsigned char) c);
      w["color"] = color;
    }
  } else {
    change[row.key] = text;
  }
  std::string error;
  return apply(change.as<JsonObjectConst>(), s, error);
}

// Why a Wi-Fi network's name and password cannot be joined, or nullptr when they can: a name is 1 to 32 bytes, a
// password none (an open network) or 8 to 63 characters, or 64 hexadecimal digits.
inline const char *network_refused(const std::string &name, const std::string &password) {
  if (name.empty() || name.size() > 32) return "A network's name is 1 to 32 characters";
  if (password.empty() || (password.size() >= 8 && password.size() <= 63)) return nullptr;
  const bool hexadecimal = password.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
  if (password.size() == 64 && hexadecimal) return nullptr;
  return "A password is 8 to 63 characters, or none for an open network";
}
}  // namespace sky::menu
