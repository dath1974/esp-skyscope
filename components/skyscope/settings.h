#pragma once
// Everything a person can set over HTTP, in one table: its defaults, its limits and its JSON. The web page, the API and
// the stored copy all go through to_json() and apply(), so a key exists in one place only.
#include <ArduinoJson.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "colors.h"
#include "hearing.h"
#include "schedule.h"

namespace sky {

template<size_t N> struct Names {
  const char *names[N];
  static constexpr size_t size = N;
  int find(const char *s) const {
    if (!s) return -1;
    for (size_t i = 0; i < N; ++i) if (std::strcmp(names[i], s) == 0) return (int) i;
    return -1;
  }
  const char *operator[](int i) const { return names[i >= 0 && i < (int) N ? i : 0]; }
};

// The maps a person chooses from. `streets` is Esri's gray canvas, dark or light by the appearance; every other map is
// one map, made dark by tiles.h's night rules where it has no dark one of its own.
enum MapStyle : uint8_t { RADAR, OSM, STREETS, SATELLITE, TOPO, SECTIONAL, IFR_LOW, IFR_HIGH, CUSTOM };
inline constexpr Names<9> MAP_STYLES{
    {"radar", "osm", "streets", "satellite", "topo", "sectional", "ifr_low", "ifr_high", "custom"}};
enum Theme : uint8_t { DARK, LIGHT };
inline constexpr Names<2> THEMES{{"dark", "light"}};
// The public exchanges, a receiver of one's own (readsb, tar1090, dump1090: its aircraft.json at receiver_url), and the
// Skyscope's own radio (radio.h), where it has one.
enum Feed : uint8_t { ADSB_LOL, ADSB_FI, RECEIVER, RADIO };
inline constexpr Names<4> FEEDS{{"adsb_lol", "adsb_fi", "receiver", "radio"}};
// Whether this Skyscope has a radio of its own (the `radio:` of its YAML), set once as it starts. Without one the radio
// is never asked, even preferred, as a receiver without an address is not: the menu skips it, and the others stand in
// where falling back is allowed.
inline bool radio_fitted = false;
// Whether this Skyscope has a speaker of its own (the `speaker:` of its YAML), set once as it starts. Without one the
// sound settings are kept but never shown: the menu and the web page leave them out.
inline bool speaker_fitted = false;
// Whether this Skyscope's glass is big enough to give part of it to the calendar (calpage.cpp): its shorter side 800
// pixels or more (the 10.1-inch screen), set once as it starts. Smaller glass shows the calendar as a page only.
constexpr int BIG_GLASS_PX = 800;
inline bool big_glass = false;
// The radar's phosphors offered by name (colors.h PHOSPHORS), by their glow; any other color may be chosen too.
inline constexpr uint32_t GREEN = colors::PHOSPHORS[0].tint.glow, AMBER = colors::PHOSPHORS[1].tint.glow,
                          BLUE = colors::PHOSPHORS[2].tint.glow, WHITE = colors::PHOSPHORS[3].tint.glow;
// "plane" is one airliner for every aircraft; "type" each drawn as its kind (shapes.h): a helicopter, a heavy, a drone.
enum MarkerKind : uint8_t { MARKER_DOT, MARKER_ARROW, MARKER_PLANE, MARKER_TYPE };
inline constexpr Names<4> MARKERS{{"dot", "arrow", "plane", "type"}};
enum LabelKind : uint8_t { LABEL_AUTO, LABEL_NONE, LABEL_CALLSIGN, LABEL_ALTITUDE, LABEL_FULL, LABEL_SCOPE };
inline constexpr Names<6> LABELS{{"auto", "none", "callsign", "altitude", "full", "scope"}};
// The calendar kept on part of a big glass, and its view: none, a day's, a week's or a month's.
enum CalendarPanel : uint8_t { PANEL_OFF, PANEL_DAY, PANEL_WEEK, PANEL_MONTH };
inline constexpr Names<4> PANELS{{"off", "day", "week", "month"}};
inline constexpr Names<6> WATCH_COLORS{{"red", "orange", "amber", "green", "blue", "purple"}};

inline constexpr int RANGES_NM[] = {2, 3, 5, 8, 10, 15, 20, 30, 40, 60, 80, 120, 160, 250};
// The range goes out to a good part of the world, for following an aircraft across an ocean (follow.h); the exchanges
// answer for 250 NM around a point at most, so aircraft come from that far around the place, or around the aircraft
// followed.
constexpr int MIN_RANGE_NM = 1, MAX_RANGE_NM = 5000, FEED_REACH_NM = 250;
constexpr int ALTITUDE_CEILING = 60000;
constexpr size_t MOST_WATCHED = 12;

struct Watch {
  std::string id;  // a registration, callsign or ICAO hex, upper case
  int color = 0;  // index into WATCH_COLORS
};

struct Settings {
  // Where and how far.
  bool located = false;
  double lat = 0, lon = 0;
  int range_nm = 20;
  // The map under the aircraft.
  std::string place;       // what the place was found as, an airport's code in capitals ("KJFK"), else a short name
  MapStyle map = STREETS;  // a plain light map to start with: Esri's light gray canvas, by `theme`
  std::string custom_url;  // {z} {x} {y} template, PNG or JPEG
  Theme theme = LIGHT;     // the map's variant or night rendering, and the Skyscope's own colors
  int map_brightness = 100;  // percent of a map's light kept, in either appearance
  int tile_scale = 0;      // 1 or 2 screen pixels per tile pixel; 0 the board's default
  bool rings = true;       // range rings and a compass rose over any map, the scope on `radar`
  bool place_names = true; // a map's layer of place names over it, where it has one (Esri's gray maps and imagery)
  bool airspace = false;   // the FAA's Class B, C and D airspace and runways over any map (airspace.h), United States
  uint32_t tint = GREEN;    // the radar's phosphor, by its glow: as JSON its name (colors.h PHOSPHORS) or "#rrggbb"
  // The radar's scope: its glow, bearing lines, range rings and rose. Off, the radar is the aircraft and the airspace
  // alone on the dark ground, in its phosphor, as a controller's bare map.
  bool scope = true;
  bool sweep = true;       // the radar's beam turns, around the scope's rose
  // The aircraft.
  // adsb.fi first: adsb.lol's limits change with its load and went as low as 500 requests a day per address (one every
  // three minutes); providers.h keeps to whatever each one announces.
  Feed feed = ADSB_FI;  // the preferred exchange
  bool fallback = true;  // while it waits (it failed, or asked for fewer requests), the next one in FEEDS
  // A receiver's aircraft.json (http or https), {lat} {lon} {dist} put in where it has them; "" for none, and then the
  // receiver is never asked.
  std::string receiver_url;
  int refresh_s = 10;
  int alt_min = 0, alt_max = ALTITUDE_CEILING;
  bool ground = false;
  int most = 30;
  MarkerKind marker = MARKER_TYPE;
  LabelKind label = LABEL_AUTO;
  bool by_altitude = true;
  bool glide = true;
  int track_s = 60;
  // A photo of the aircraft picked on its card, from Planespotters.net (photos.h), with its photographer and a QR code
  // to its page.
  bool photos = true;
  std::vector<Watch> watch;
  // The aircraft followed (follow.h), as it was asked for: a registration (N12345, G-EUPT), a callsign (BAW286), a flight
  // number (BA286) or an ICAO hex; "" for none. follow_hex is its transponder's address once found, kept so a restart
  // over an ocean still knows which aircraft it is.
  std::string follow, follow_hex;
  // Flights from a calendar (calendar.h): its iCal address, "" for none, and how many minutes before each flight leaves
  // it is followed. The address reads the whole calendar, so it is kept as the password is: never written out but to
  // the stored copy (the API says only whether there is one, `calendar_set`). calendar_follow is the aircraft the
  // calendar last began following (a follow other than it is the person's own) and calendar_last the Unix time that
  // leg left, so no leg is begun twice.
  std::string calendar_url;
  int calendar_lead_min = 30;
  // The airline whose crew the calendar is (IATA "AA" or ICAO "AAL"), "" for none: an airline's own crew calendar
  // writes its pilot's flights by number alone ("Flight: 2183 PHX-BOI"), and they are taken as this airline's.
  std::string calendar_airline;
  std::string calendar_follow;
  uint32_t calendar_last = 0;
  // The flight's times (trip.h): how long its box stays after it lands, and the Last flight key after the box has gone,
  // in minutes; 0 for until dismissed, and for always.
  int flight_box_min = 30;
  int flight_key_min = 60;
  // The followed aircraft's own label, whatever the others' are: a controller's data block unless chosen otherwise.
  LabelKind follow_label = LABEL_SCOPE;
  // Minutes of the followed aircraft's track, 0 for its whole flight since it was found.
  int follow_track_min = 0;
  // The range the Skyscope had before following an aircraft first changed it (to the aircraft's own, follow.h plane_range_nm),
  // 0 while it has not: what the Own range key goes back to, and the range again once following stops.
  int own_range_nm = 0;
  // The screen.
  // The calendar on part of a big glass (big_glass), the map on the rest: turning it on or off restarts the Skyscope,
  // as another way up does, as the map is then laid out anew.
  CalendarPanel calendar_panel = PANEL_OFF;
  int rotation = 0;  // degrees: 0, 90, 180 or 270; 0 is the panel's own way up and the cheapest, as nothing is turned
  bool metric = false;
  int brightness = 80;
  int sleep_min = 0;  // the screen goes dark after this many minutes without a touch; 0: never
  // Bedtime: dark every day at bed_off, until a tap or, with bed_wake, bed_on; the times in `timezone` (POSIX TZ).
  bool bedtime = false;
  std::string bed_off = "22:00", bed_on = "07:00";
  bool bed_wake = true;
  // With the screen off (asleep.h): the aircraft still asked for (an exchange every sleep_refresh_s, the radio and a
  // receiver at their own pace), so alerts still come and Home Assistant still hears of them; a watched aircraft or an
  // emergency turning the screen on, with its sound; and the Skyscope kept on while one is in range.
  bool sleep_poll = true;
  int sleep_refresh_s = 60;
  bool alert_wake = false;
  bool alert_awake = false;
  std::string timezone = "UTC0";
  // An alert for an aircraft passing close by (sightings.h): within overhead_nm of the place and no higher than
  // overhead_ft, once a visit. On every Skyscope, sound or none: it shows along the top and Home Assistant hears it.
  bool overhead = false;
  int overhead_nm = 2;
  int overhead_ft = 10000;
  // The speaker (sound.h), on a Skyscope that has one. The volume is the speaker's own, Home Assistant's media player's
  // too; 0 is silent. A chime for each kind of alert, each on or off; a click at each tap. At bedtime the speaker is
  // quiet, all but a hijack (7500) and distress (7700, or any other emergency declared) with distress_always: a lost
  // radio (7600) is no reason to wake anyone.
  int volume = 50;
  // The radio's tuner gain (hearing.h), in tenths of a dB, or -1 for the tuner's own: on a Skyscope with a radio, its
  // board file's `gain` until it is set here.
  int radio_gain = 496;
  bool sound_watched = true, sound_emergency = true, sound_overhead = true;
  bool clicks = false;
  bool quiet_bedtime = true;
  bool distress_always = false;
  // Aviation weather (weather.h): the station whose METAR, TAF and MOS the weather page shows, "" for the nearest to
  // the place that reports; the NEXRAD radar over the map, and whether it plays its last hour as a loop.
  std::string weather_station;
  bool radar_overlay = false;
  bool radar_loop = false;
  // The web page's and the API's password (HTTP Basic, the user "admin"), "" for none. Never written out but to the
  // stored copy: the API says only whether there is one (`password_set`).
  std::string password;
  // The tour of what a finger does here (tour.h) is still to be shown: on a new Skyscope, until it is taken or ended.
  // Set again, the Skyscope shows it again.
  bool tour = true;
};
constexpr size_t MOST_PASSWORD = 32, MOST_CALENDAR_URL = 300;
// The stored copy's slot (skyscope.cpp Stored): every setting at its longest fits it, with room to grow.
constexpr size_t MOST_STORED = 3000;
constexpr const char *WEB_USER = "admin";

// Whether the radar's scope is drawn, and whether its beam turns: the beam goes around the scope's rose, so not without
// it.
inline bool scope_shown(const Settings &s) { return s.map == RADAR && s.scope; }
inline bool sweeps(const Settings &s) { return scope_shown(s) && s.sweep; }

inline std::string upper_id(const char *s) {
  std::string out;
  for (; s && *s; ++s) {
    const char c = *s;
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) out += c;
    else if (c >= 'a' && c <= 'z') out += (char) (c - 32);
  }
  return out;
}

// What is typed for an aircraft to follow, as the settings keep it: upper case letters, digits and dashes (a registration's
// own: G-EUPT), nothing else.
inline std::string follow_id(const char *s) {
  std::string out;
  for (; s && *s; ++s) {
    const char c = *s;
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') out += c;
    else if (c >= 'a' && c <= 'z') out += (char) (c - 32);
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  while (!out.empty() && out.front() == '-') out.erase(0, 1);
  return out;
}

// A phosphor as it is written: a name (colors.h PHOSPHORS, any case) or a color, "#rrggbb" or "rrggbb", as it is.
// False for anything else.
inline bool phosphor_typed(const char *text, uint32_t &glow) {
  if (!text) return false;
  for (const auto &p : colors::PHOSPHORS) {
    size_t i = 0;
    while (p.name[i] && text[i] && std::tolower((unsigned char) text[i]) == p.name[i]) ++i;
    if (!p.name[i] && !text[i]) {
      glow = p.tint.glow;
      return true;
    }
  }
  if (*text == '#') ++text;
  if (std::strlen(text) != 6) return false;
  uint32_t v = 0;
  for (int i = 0; i < 6; ++i) {
    const char c = (char) std::tolower((unsigned char) text[i]);
    if (c >= '0' && c <= '9') v = v << 4 | (uint32_t) (c - '0');
    else if (c >= 'a' && c <= 'f') v = v << 4 | (uint32_t) (c - 'a' + 10);
    else return false;
  }
  glow = v;
  return true;
}
// The same, lifted to light a scope (colors.h phosphor_lit): what the settings keep.
inline bool phosphor_of(const char *text, uint32_t &glow) {
  if (!phosphor_typed(text, glow)) return false;
  glow = colors::phosphor_lit(glow);
  return true;
}

// The settings as JSON. `secrets` only for the stored copy: with it the password, else whether there is one.
inline void to_json(const Settings &s, JsonObject o, bool secrets = false) {
  o["located"] = s.located;
  o["lat"] = s.lat;
  o["lon"] = s.lon;
  o["place"] = s.place;
  o["range_nm"] = s.range_nm;
  o["map"] = MAP_STYLES[s.map];
  o["custom_url"] = s.custom_url;
  o["theme"] = THEMES[s.theme];
  o["map_brightness"] = s.map_brightness;
  o["tile_scale"] = s.tile_scale;
  o["rings"] = s.rings;
  o["place_names"] = s.place_names;
  o["airspace"] = s.airspace;
  {
    const int named = colors::phosphor_named(s.tint);
    char hex[8];
    std::snprintf(hex, sizeof(hex), "#%06x", (unsigned) (s.tint & 0xFFFFFF));
    if (named >= 0) o["tint"] = colors::PHOSPHORS[named].name;
    else o["tint"] = (const char *) hex;  // copied: a char array would be kept as its pointer
  }
  o["scope"] = s.scope;
  o["sweep"] = s.sweep;
  o["feed"] = FEEDS[s.feed];
  o["fallback"] = s.fallback;
  o["receiver_url"] = s.receiver_url;
  o["refresh_s"] = s.refresh_s;
  o["alt_min"] = s.alt_min;
  o["alt_max"] = s.alt_max;
  o["ground"] = s.ground;
  o["most"] = s.most;
  o["marker"] = MARKERS[s.marker];
  o["label"] = LABELS[s.label];
  o["by_altitude"] = s.by_altitude;
  o["glide"] = s.glide;
  o["track_s"] = s.track_s;
  o["photos"] = s.photos;
  JsonArray w = o["watch"].to<JsonArray>();
  for (const auto &item : s.watch) {
    JsonObject e = w.add<JsonObject>();
    e["id"] = item.id;
    e["color"] = WATCH_COLORS[item.color];
  }
  o["follow"] = s.follow;
  o["follow_hex"] = s.follow_hex;
  if (secrets) o["calendar_url"] = s.calendar_url;
  else o["calendar_set"] = !s.calendar_url.empty();
  o["calendar_lead_min"] = s.calendar_lead_min;
  o["calendar_airline"] = s.calendar_airline;
  o["calendar_follow"] = s.calendar_follow;
  o["calendar_last"] = s.calendar_last;
  o["flight_box_min"] = s.flight_box_min;
  o["flight_key_min"] = s.flight_key_min;
  o["follow_label"] = LABELS[s.follow_label];
  o["follow_track_min"] = s.follow_track_min;
  o["own_range_nm"] = s.own_range_nm;
  o["calendar_panel"] = PANELS[s.calendar_panel];
  o["rotation"] = s.rotation;
  o["metric"] = s.metric;
  o["brightness"] = s.brightness;
  o["sleep_min"] = s.sleep_min;
  o["bedtime"] = s.bedtime;
  o["bed_off"] = s.bed_off;
  o["bed_on"] = s.bed_on;
  o["bed_wake"] = s.bed_wake;
  o["sleep_poll"] = s.sleep_poll;
  o["sleep_refresh_s"] = s.sleep_refresh_s;
  o["alert_wake"] = s.alert_wake;
  o["alert_awake"] = s.alert_awake;
  o["timezone"] = s.timezone;
  o["overhead"] = s.overhead;
  o["overhead_nm"] = s.overhead_nm;
  o["overhead_ft"] = s.overhead_ft;
  o["volume"] = s.volume;
  o["radio_gain"] = s.radio_gain;
  o["sound_watched"] = s.sound_watched;
  o["sound_emergency"] = s.sound_emergency;
  o["sound_overhead"] = s.sound_overhead;
  o["clicks"] = s.clicks;
  o["quiet_bedtime"] = s.quiet_bedtime;
  o["distress_always"] = s.distress_always;
  o["weather_station"] = s.weather_station;
  o["radar_overlay"] = s.radar_overlay;
  o["radar_loop"] = s.radar_loop;
  o["tour"] = s.tour;
  if (secrets) o["password"] = s.password;
  else o["password_set"] = !s.password.empty();
}

// Applies the keys `o` has to `s`, leaving the others as they are. Nothing changes and `error` names the first key that
// is wrong when one is.
inline bool apply(JsonObjectConst o, Settings &s, std::string &error) {
  Settings n = s;
  auto fail = [&](const char *key) { error = key; return false; };
  auto number = [&](const char *key, int &out, int low, int high) {
    JsonVariantConst v = o[key];
    if (v.isNull()) return true;
    if (!v.is<double>()) return false;
    const double d = v.as<double>();
    if (!std::isfinite(d) || d < low || d > high) return false;
    out = (int) std::lround(d);
    return true;
  };
  auto flag = [&](const char *key, bool &out) {
    JsonVariantConst v = o[key];
    if (v.isNull()) return true;
    if (!v.is<bool>()) return false;
    out = v.as<bool>();
    return true;
  };
  auto choice = [&](const char *key, auto &out, const auto &names) {
    JsonVariantConst v = o[key];
    if (v.isNull()) return true;
    const int i = names.find(v.as<const char *>());
    if (i < 0) return false;
    out = static_cast<std::remove_reference_t<decltype(out)>>(i);
    return true;
  };
  for (const char *key : {"lat", "lon"}) {
    JsonVariantConst v = o[key];
    if (v.isNull()) continue;
    if (!v.is<double>()) return fail(key);
    const double d = v.as<double>();
    const double limit = key[1] == 'a' ? 85.0 : 180.0;
    if (!std::isfinite(d) || std::fabs(d) > limit) return fail(key);
    (key[1] == 'a' ? n.lat : n.lon) = d;
    n.located = true;
  }
  if (!flag("located", n.located)) return fail("located");
  if (!number("range_nm", n.range_nm, MIN_RANGE_NM, MAX_RANGE_NM)) return fail("range_nm");
  // Older names: CARTO's basemaps (behind an API key now) and the two gray canvas maps are `streets`, in their look.
  if (!o["map"].isNull()) {
    const char *m = o["map"].as<const char *>();
    const bool dark = m && (!std::strcmp(m, "carto_dark") || !std::strcmp(m, "dark_gray"));
    const bool light = m && (!std::strcmp(m, "carto_light") || !std::strcmp(m, "light_gray"));
    if (dark || light) {
      n.map = STREETS;
      if (o["theme"].isNull()) n.theme = light ? LIGHT : DARK;
    } else if (!choice("map", n.map, MAP_STYLES)) {
      return fail("map");
    }
  }
  if (!o["place"].isNull()) {
    const char *p = o["place"].as<const char *>();
    if (!p || std::strlen(p) > 40) return fail("place");
    n.place = p;
  }
  if (!o["custom_url"].isNull()) {
    const char *url = o["custom_url"].as<const char *>();
    if (!url || std::strlen(url) > 200) return fail("custom_url");
    n.custom_url = url;
    if (!n.custom_url.empty() && (n.custom_url.rfind("http", 0) != 0 || n.custom_url.find("{z}") == std::string::npos))
      return fail("custom_url");
  }
  if (!choice("theme", n.theme, THEMES)) return fail("theme");
  if (!number("map_brightness", n.map_brightness, 10, 100)) return fail("map_brightness");
  if (!number("tile_scale", n.tile_scale, 0, 2)) return fail("tile_scale");
  if (!flag("rings", n.rings)) return fail("rings");
  if (!flag("place_names", n.place_names)) return fail("place_names");
  if (!flag("airspace", n.airspace)) return fail("airspace");
  if (!o["tint"].isNull() && !phosphor_of(o["tint"].as<const char *>(), n.tint)) return fail("tint");
  if (!flag("scope", n.scope)) return fail("scope");
  if (!flag("sweep", n.sweep)) return fail("sweep");
  if (!choice("feed", n.feed, FEEDS)) return fail("feed");
  if (!flag("fallback", n.fallback)) return fail("fallback");
  if (!o["receiver_url"].isNull()) {
    const char *url = o["receiver_url"].as<const char *>();
    if (!url || std::strlen(url) > 160) return fail("receiver_url");
    n.receiver_url = url;
    if (!n.receiver_url.empty() && n.receiver_url.rfind("http://", 0) != 0 && n.receiver_url.rfind("https://", 0) != 0)
      return fail("receiver_url");
  }
  if (!number("refresh_s", n.refresh_s, 3, 300)) return fail("refresh_s");
  if (!number("alt_min", n.alt_min, 0, ALTITUDE_CEILING)) return fail("alt_min");
  if (!number("alt_max", n.alt_max, 0, ALTITUDE_CEILING)) return fail("alt_max");
  if (n.alt_min > n.alt_max) return fail("alt_min");
  if (!flag("ground", n.ground)) return fail("ground");
  if (!number("most", n.most, 1, 60)) return fail("most");
  if (!choice("marker", n.marker, MARKERS)) return fail("marker");
  if (!choice("label", n.label, LABELS)) return fail("label");
  if (!flag("by_altitude", n.by_altitude)) return fail("by_altitude");
  if (!flag("glide", n.glide)) return fail("glide");
  if (!number("track_s", n.track_s, 0, 300)) return fail("track_s");
  if (!flag("photos", n.photos)) return fail("photos");
  if (!o["watch"].isNull()) {
    JsonArrayConst list = o["watch"].as<JsonArrayConst>();
    if (list.isNull() || list.size() > MOST_WATCHED) return fail("watch");
    n.watch.clear();
    for (JsonObjectConst item : list) {
      const std::string id = upper_id(item["id"].as<const char *>());
      // Settings stored by older firmware, and older scripts, spell the key "colour".
      const int color = WATCH_COLORS.find(item["color"] | (item["colour"] | "red"));
      if (id.size() < 2 || id.size() > 10 || color < 0) return fail("watch");
      if (std::none_of(n.watch.begin(), n.watch.end(), [&](const Watch &w) { return w.id == id; }))
        n.watch.push_back({id, color});
    }
  }
  // A new aircraft to follow is found again; one given with its address (an aircraft card) is that aircraft.
  if (!o["follow"].isNull()) {
    const char *t = o["follow"].as<const char *>();
    if (!t) return fail("follow");
    const std::string id = follow_id(t);
    if (id.size() == 1 || id.size() > 10) return fail("follow");
    if (id != n.follow) n.follow_hex.clear();
    n.follow = id;
  }
  if (!o["follow_hex"].isNull()) {
    const char *t = o["follow_hex"].as<const char *>();
    std::string hex;
    for (const char *c = t ? t : ""; *c; ++c) {
      if (!std::isxdigit((unsigned char) *c)) return fail("follow_hex");
      hex += (char) std::tolower((unsigned char) *c);
    }
    if (!t || (!hex.empty() && hex.size() != 6)) return fail("follow_hex");
    n.follow_hex = hex;
  }
  if (n.follow.empty()) n.follow_hex.clear();
  // A calendar's address: https, http, or Apple's webcal:// (asked as https, calendar.h fetch_url). Printable, no
  // spaces; empty forgets it.
  if (!o["calendar_url"].isNull()) {
    const char *u = o["calendar_url"].as<const char *>();
    if (!u || std::strlen(u) > MOST_CALENDAR_URL) return fail("calendar_url");
    const std::string url = u;
    for (char c : url)
      if ((unsigned char) c <= 0x20 || (unsigned char) c > 0x7E) return fail("calendar_url");
    if (!url.empty() && url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0 &&
        url.rfind("webcal://", 0) != 0 && url.rfind("webcals://", 0) != 0)
      return fail("calendar_url");
    n.calendar_url = url;
  }
  if (!number("calendar_lead_min", n.calendar_lead_min, 0, 240)) return fail("calendar_lead_min");
  // An airline's code: IATA's two characters (letters or digits, not two digits) or ICAO's three letters.
  if (!o["calendar_airline"].isNull()) {
    const char *t = o["calendar_airline"].as<const char *>();
    if (!t) return fail("calendar_airline");
    std::string code;
    for (const char *c = t; *c; ++c)
      if (*c != ' ') code += (char) std::toupper((unsigned char) *c);
    bool letters = true, alnum = true;
    for (char c : code) {
      if (!std::isupper((unsigned char) c)) letters = false;
      if (!std::isupper((unsigned char) c) && !std::isdigit((unsigned char) c)) alnum = false;
    }
    const bool iata = code.size() == 2 && alnum && !(std::isdigit((unsigned char) code[0]) &&
                                                     std::isdigit((unsigned char) code[1]));
    if (!code.empty() && !iata && !(code.size() == 3 && letters)) return fail("calendar_airline");
    n.calendar_airline = code;
  }
  if (!o["calendar_follow"].isNull()) {
    const char *t = o["calendar_follow"].as<const char *>();
    if (!t) return fail("calendar_follow");
    const std::string id = follow_id(t);
    if (id.size() > 10) return fail("calendar_follow");
    n.calendar_follow = id;
  }
  if (!o["calendar_last"].isNull()) {
    JsonVariantConst v = o["calendar_last"];
    if (!v.is<uint32_t>()) return fail("calendar_last");
    n.calendar_last = v.as<uint32_t>();
  }
  if (!number("flight_box_min", n.flight_box_min, 0, 1440)) return fail("flight_box_min");
  if (!number("flight_key_min", n.flight_key_min, 0, 10080)) return fail("flight_key_min");
  if (!choice("follow_label", n.follow_label, LABELS)) return fail("follow_label");
  if (!number("follow_track_min", n.follow_track_min, 0, 1440)) return fail("follow_track_min");
  if (!number("own_range_nm", n.own_range_nm, 0, MAX_RANGE_NM)) return fail("own_range_nm");
  if (!choice("calendar_panel", n.calendar_panel, PANELS)) return fail("calendar_panel");
  if (!number("rotation", n.rotation, 0, 270) || n.rotation % 90) return fail("rotation");
  if (!flag("metric", n.metric)) return fail("metric");
  if (!number("brightness", n.brightness, 0, 100)) return fail("brightness");
  if (!number("sleep_min", n.sleep_min, 0, 1440)) return fail("sleep_min");
  if (!flag("bedtime", n.bedtime)) return fail("bedtime");
  if (!flag("bed_wake", n.bed_wake)) return fail("bed_wake");
  if (!flag("sleep_poll", n.sleep_poll)) return fail("sleep_poll");
  if (!number("sleep_refresh_s", n.sleep_refresh_s, 10, 900)) return fail("sleep_refresh_s");
  if (!flag("alert_wake", n.alert_wake)) return fail("alert_wake");
  if (!flag("alert_awake", n.alert_awake)) return fail("alert_awake");
  using Time = std::pair<const char *, std::string *>;
  for (const auto &[key, field] : {Time{"bed_off", &n.bed_off}, Time{"bed_on", &n.bed_on}}) {
    if (o[key].isNull()) continue;
    const char *t = o[key].as<const char *>();
    if (!t || schedule::minutes(t) < 0) return fail(key);
    *field = t;
  }
  if (!o["timezone"].isNull()) {
    const char *t = o["timezone"].as<const char *>();
    schedule::Zone zone;
    if (!t || std::strlen(t) > 60 || !schedule::parse(t, zone)) return fail("timezone");
    n.timezone = t;
  }
  if (!flag("overhead", n.overhead)) return fail("overhead");
  if (!number("overhead_nm", n.overhead_nm, 1, 20)) return fail("overhead_nm");
  if (!number("overhead_ft", n.overhead_ft, 500, ALTITUDE_CEILING)) return fail("overhead_ft");
  if (!number("volume", n.volume, 0, 100)) return fail("volume");
  if (!number("radio_gain", n.radio_gain, -1, hearing::MOST_GAIN)) return fail("radio_gain");
  n.radio_gain = hearing::snapped(n.radio_gain);
  using Flag = std::pair<const char *, bool *>;
  for (const auto &[key, field] : {Flag{"sound_watched", &n.sound_watched}, Flag{"sound_emergency", &n.sound_emergency},
                                   Flag{"sound_overhead", &n.sound_overhead}, Flag{"clicks", &n.clicks},
                                   Flag{"quiet_bedtime", &n.quiet_bedtime},
                                   Flag{"distress_always", &n.distress_always}})
    if (!flag(key, *field)) return fail(key);
  if (!o["weather_station"].isNull()) {
    const char *w = o["weather_station"].as<const char *>();
    if (!w || std::strlen(w) > 4) return fail("weather_station");
    std::string id;
    for (const char *c = w; *c; ++c) {
      if (!std::isalnum((unsigned char) *c)) return fail("weather_station");
      id += (char) std::toupper((unsigned char) *c);
    }
    if (!id.empty() && id.size() < 3) return fail("weather_station");
    n.weather_station = id;
  }
  if (!flag("radar_overlay", n.radar_overlay)) return fail("radar_overlay");
  if (!flag("radar_loop", n.radar_loop)) return fail("radar_loop");
  if (!flag("tour", n.tour)) return fail("tour");
  if (!o["password"].isNull()) {
    const char *p = o["password"].as<const char *>();
    if (!p || std::strlen(p) > MOST_PASSWORD) return fail("password");
    for (const char *c = p; *c; ++c)
      if ((unsigned char) *c < 0x20 || (unsigned char) *c > 0x7E) return fail("password");
    n.password = p;
  }
  s = std::move(n);
  return true;
}

}  // namespace sky
