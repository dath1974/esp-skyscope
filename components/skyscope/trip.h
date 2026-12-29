#pragma once
// The times of the flight followed (follow.h): when it was meant to leave and arrive, when it took off, when it is now
// expected (worked out from where it is, its speed and its route's far end), and when it landed. The glass shows them
// in a box along the bottom while it flies and after it lands (until it is dismissed, another flight is followed, or
// the time the person chose is up), and a key brings the last flight back after that; the web page and Home Assistant
// have them too, and the Skyscope keeps the last flight across a restart.
//
// The meant times come from the calendar (calendar.h), for a flight it began following. The free services the
// Skyscope asks have routes but no timetables, so a flight followed by hand has none: its first ETA, worked out once it
// has climbed away, stands in for its meant arrival.
//
// Nothing here fetches or keeps the time itself (Unix seconds and millis() are handed in), so the tests run on a PC.
#include <ArduinoJson.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "calendar.h"
#include "follow.h"
#include "geo.h"
#include "schedule.h"

namespace sky::trip {

// How a flight's following ended, if it has.
enum End : uint8_t { FLYING, LANDED, LOST, STOPPED };
inline constexpr const char *ENDS[] = {"flying", "landed", "lost", "stopped"};

struct Trip {
  std::string asked;     // as it was asked to be followed (settings.h follow); "" for none yet
  std::string name;      // its callsign (else registration) once found
  std::string from, to;  // its route's airports, ICAO codes; "" until known
  int64_t planned_out = 0, planned_in = 0;  // the calendar's departure and arrival; 0 for none
  int64_t first_eta = 0;  // the ETA first worked out once it had climbed away
  int64_t off = 0;         // when it took off
  bool off_found = false;  // already flying when found: `off` is when it was found, not when it left the ground
  int64_t eta = 0;         // its latest ETA, while it flies
  int64_t on = 0;          // when it landed (LANDED), was last heard (LOST) or was stopped (STOPPED)
  End end = FLYING;
  bool any() const { return !asked.empty(); }
  // What it is called on the glass: its callsign once found, else what was asked.
  const std::string &shown_name() const { return name.empty() ? asked : name; }
  // The arrival it was meant to make: the calendar's, else its first ETA.
  int64_t meant_in() const { return planned_in ? planned_in : first_eta; }
};

// An ETA is worked out only from this speed on, and only once the aircraft has climbed away: from a climb's low speed
// it would come out hours late. That is when it no longer climbs (as fast as CLIMBING_FPM) and is this high, or has
// flown this long, or was found flying; and after CLIMB_MOST_S at the latest, for one that never says it has leveled
// off.
constexpr float ETA_LEAST_KT = 100;
constexpr int CLIMBED_FT = 18000, CLIMBING_FPM = 300;
constexpr int64_t CLIMBED_S = 10 * 60, CLIMB_MOST_S = 30 * 60;
// The last miles are flown slower and not straight: up to this much is added for the approach, in full from this far.
constexpr int64_t APPROACH_S = 6 * 60;
constexpr double APPROACH_NM = 40;

// A new flight followed: `asked`, and the calendar's times when the calendar began it (0 for none).
inline Trip begin(const std::string &asked, int64_t planned_out = 0, int64_t planned_in = 0) {
  Trip t;
  t.asked = asked;
  t.planned_out = planned_out;
  t.planned_in = planned_in;
  return t;
}

// The ETA of an aircraft at (lat, lon) flying at `speed_kt` to (to_lat, to_lon), at `now`: the great circle at its
// speed, and the approach's allowance (a share of APPROACH_S as it nears).
inline int64_t eta(double lat, double lon, float speed_kt, double to_lat, double to_lon, int64_t now) {
  const double nm = geo::meters_between(lat, lon, to_lat, to_lon) / geo::NM;
  const double flying_s = nm / std::max<double>(speed_kt, ETA_LEAST_KT) * 3600.0;
  return now + (int64_t) std::llround(flying_s) + (int64_t) std::llround(APPROACH_S * std::min(1.0, nm / APPROACH_NM));
}

// Whether it has climbed away and flies at about the speed it will keep. Once it has (it has a first ETA), it has.
inline bool climbed_away(const Trip &t, const feed::Flight &f, int64_t now) {
  if (t.first_eta) return true;
  const int64_t flown = t.off ? now - t.off : 0;
  if (flown >= CLIMB_MOST_S) return true;
  if (f.has_climb && f.climb >= CLIMBING_FPM) return false;
  return t.off_found || flown >= CLIMBED_S || (f.has_altitude && f.altitude >= CLIMBED_FT);
}

// `t` brought up to date from the follower, at `now_ms` (millis()) and `now` (Unix seconds): its name, route and times.
// The follower's times are millis(), turned into Unix seconds against the two nows. Once ended, nothing changes. It
// ends (landed, or lost) only when `may_end`: a follower not yet asked again after a sleep is stale, and looks lost.
inline void update(Trip &t, const follow::Follower &f, const follow::Route &route, uint32_t now_ms, int64_t now,
                   bool may_end = true) {
  if (!t.any() || t.end != FLYING || !f.known()) return;
  // Signed: a time the follower marked (`| 1`) can be a millisecond after now_ms.
  auto unix_of = [&](uint32_t ms) { return now - (int64_t) std::lround((int32_t) (now_ms - ms) / 1000.0); };
  const feed::Flight &last = f.last();
  if (!last.callsign.empty()) t.name = last.callsign;
  else if (!last.registration.empty() && t.name.empty()) t.name = last.registration;
  if (route.known) {
    t.from = route.from;
    t.to = route.to;
  }
  if (!t.off) {
    if (f.took_off_ms()) {
      t.off = unix_of(f.took_off_ms());
    } else if (f.found_flying()) {
      t.off = unix_of(f.found_ms());
      t.off_found = true;
    }
  }
  const follow::Phase phase = f.phase(now_ms);
  if (phase == follow::LANDED && may_end) {
    t.end = LANDED;
    t.on = unix_of(f.landed_ms());
    t.eta = 0;
    return;
  }
  if (phase == follow::GAVE_UP && may_end) {
    t.end = LOST;
    t.on = unix_of(f.heard_ms());
    t.eta = 0;
    return;
  }
  // Its ETA, while it flies (or is carried on, out of reach) at a speed worth working one out from.
  const bool flying = !last.on_ground && (phase == follow::LIVE || f.estimating(now_ms));
  if (flying && !climbed_away(t, last, now)) {
    // Still climbing: as late, or as early, as it left, where the calendar has both its times.
    if (t.off && !t.off_found && t.planned_out && t.planned_in) t.eta = t.off + (t.planned_in - t.planned_out);
  } else if (route.known && flying && last.has_speed && last.speed >= ETA_LEAST_KT) {
    const geo::Place p = f.where(now_ms);
    t.eta = eta(p.lat, p.lon, last.speed, route.to_lat, route.to_lon, now);
    if (!t.first_eta) t.first_eta = t.eta;
  }
}

// Following stopped by hand (or by Home Assistant) before the flight ended.
inline void stop(Trip &t, int64_t now) {
  if (!t.any() || t.end != FLYING) return;
  t.end = STOPPED;
  t.on = now;
  t.eta = 0;
}

// ---- The words the box (and the web page and Home Assistant) show.

// How `at` stands to `meant`: "17 min late", "5 min early", "on time" within two minutes; hours past 90 minutes.
// Counted between the minutes a clock shows, as the times beside it are: 02:46 for 02:49 is 3 minutes early, whatever
// the seconds.
inline std::string against(int64_t at, int64_t meant) {
  const int64_t d = calendar::floor_div(at, 60) - calendar::floor_div(meant, 60), minutes = std::llabs(d);
  if (minutes <= 2) return "on time";
  std::string n = minutes >= 90 ? std::to_string(minutes / 60) + " h " + std::to_string(minutes % 60) + " min"
                                : std::to_string(minutes) + " min";
  return n + (d > 0 ? " late" : " early");
}

// Between what was meant and what happened, on one line; a line too wide for the glass is broken there (folded).
inline constexpr char DOT[] = "  \xC2\xB7  ";
inline std::string folded(std::string line) {
  const size_t at = line.find(DOT);
  return at == std::string::npos ? line : line.replace(at, sizeof(DOT) - 1, "\n");
}

struct Lines {
  std::string title;  // "UAL1234  KSFO-KORD"
  std::string out;    // "Departure: planned 14:05 · off 14:22, 17 min late"
  std::string in;     // "Arrival: planned 18:20 · ETA 18:31, 11 min late"
};
inline Lines lines(const Trip &t, int64_t now, const schedule::Zone &home) {
  auto at = [&](int64_t unix) { return calendar::when(unix, now, home); };
  // A time after another on its line: the day is said once.
  auto then = [&](int64_t unix, int64_t before) {
    return before && calendar::day_of(unix, home) == calendar::day_of(before, home) ? calendar::clock_of(unix, home)
                                                                                    : at(unix);
  };
  Lines l;
  l.title = t.shown_name();
  if (!t.from.empty() && !t.to.empty()) l.title += "  " + t.from + "-" + t.to;
  // Departure: what was meant, then what it did.
  std::string out;
  if (t.planned_out) out = "planned " + at(t.planned_out);
  std::string did;
  if (t.off && t.off_found) did = "flying by " + then(t.off, t.planned_out);
  else if (t.off)
    did = "off " + then(t.off, t.planned_out) + (t.planned_out ? ", " + against(t.off, t.planned_out) : "");
  else if (t.end == FLYING) {
    did = "not off yet";
    // Due already: how late it is by now.
    if (t.planned_out && now > t.planned_out) {
      const std::string late = against(now, t.planned_out);
      if (late != "on time") did += ", " + late;
    }
  }
  if (!did.empty()) out += (out.empty() ? "" : DOT) + did;
  l.out = "Departure: " + (out.empty() ? std::string("not seen") : out);
  // Arrival: what was meant (the calendar's, else the first ETA), then the ETA, the landing, or how it ended.
  std::string in;
  const int64_t meant = t.meant_in();
  if (t.planned_in) in = "planned " + at(t.planned_in);
  else if (t.first_eta) in = "first ETA " + at(t.first_eta);
  std::string now_word;
  if (t.end == LANDED) now_word = "landed " + then(t.on, meant) + (meant ? ", " + against(t.on, meant) : "");
  else if (t.end == LOST) now_word = "lost, last heard " + then(t.on, meant);
  else if (t.end == STOPPED) now_word = "no longer followed";
  else if (t.eta) now_word = "ETA " + then(t.eta, meant) + (meant ? ", " + against(t.eta, meant) : "");
  if (!now_word.empty()) in += (in.empty() ? "" : DOT) + now_word;
  l.in = "Arrival: " + (in.empty() ? std::string("no ETA yet") : in);
  return l;
}

// ---- When the box and the Last flight key show.

constexpr int64_t FOREVER = INT64_MAX;
// The box shows while `now` is before box_until, and the key while the box does not and `now` is before key_until
// (or while the flight is still followed). 0 for neither.
struct Showing {
  int64_t box_until = 0, key_until = 0;
  bool box(int64_t now) const { return now < box_until; }
  bool key(int64_t now, bool following) const { return !box(now) && (following || now < key_until); }
};
// Minutes as a deadline from `from`: 0 is forever.
inline int64_t until(int64_t from, int minutes) { return minutes > 0 ? from + minutes * 60LL : FOREVER; }

// A flight begun: its box, until it ends.
inline void on_begin(Showing &s) { s = Showing{FOREVER, 0}; }
// It landed or was lost: its box stays `box_min` from then (0 until dismissed). Stopped by hand: the box goes, the key
// stays `key_min`.
inline void on_end(Showing &s, const Trip &t, int64_t now, int box_min, int key_min) {
  if (t.end == STOPPED) {
    s.box_until = 0;
    s.key_until = until(now, key_min);
  } else if (s.box(now)) {
    s.box_until = until(t.on ? t.on : now, box_min);
  }
}
// A tap on the box: it goes, and the key takes its place.
inline void dismiss(Showing &s, int64_t now, int key_min) {
  s.box_until = 0;
  s.key_until = until(now, key_min);
}
// The key, or the menu's Last flight: the box again, for as long as after a landing (for good while still followed).
inline void recall(Showing &s, int64_t now, bool following, int box_min) {
  s.box_until = following ? FOREVER : until(now, box_min);
}
// The box's time up: the key in its place. True when that changed.
inline bool tick(Showing &s, int64_t now, int key_min) {
  if (!s.box_until || s.box_until == FOREVER || now < s.box_until) return false;
  s.key_until = until(s.box_until, key_min);
  s.box_until = 0;
  return true;
}

// ---- Kept across a restart: the trip and when its box and key show, as JSON.

inline void to_json(const Trip &t, const Showing &s, JsonObject o) {
  o["asked"] = t.asked;
  o["name"] = t.name;
  o["from"] = t.from;
  o["to"] = t.to;
  o["planned_out"] = t.planned_out;
  o["planned_in"] = t.planned_in;
  o["first_eta"] = t.first_eta;
  o["off"] = t.off;
  o["off_found"] = t.off_found;
  o["eta"] = t.eta;
  o["on"] = t.on;
  o["end"] = ENDS[t.end];
  o["box_until"] = s.box_until;
  o["key_until"] = s.key_until;
}
// False for anything that is not a trip as to_json writes it; `t` and `s` are left as they were then.
inline bool from_json(JsonObjectConst o, Trip &t, Showing &s) {
  Trip n;
  Showing m;
  auto text = [&](const char *key, std::string &out, size_t most) {
    const char *v = o[key].as<const char *>();
    if (!v || std::string(v).size() > most) return false;
    out = v;
    return true;
  };
  auto number = [&](const char *key, int64_t &out) {
    if (!o[key].is<int64_t>()) return false;
    out = o[key].as<int64_t>();
    return true;
  };
  if (!text("asked", n.asked, 12) || n.asked.empty() || !text("name", n.name, 12) || !text("from", n.from, 4) ||
      !text("to", n.to, 4))
    return false;
  if (!number("planned_out", n.planned_out) || !number("planned_in", n.planned_in) ||
      !number("first_eta", n.first_eta) || !number("off", n.off) || !number("eta", n.eta) || !number("on", n.on) ||
      !number("box_until", m.box_until) || !number("key_until", m.key_until))
    return false;
  n.off_found = o["off_found"] | false;
  const char *end = o["end"].as<const char *>();
  bool found = false;
  for (int i = 0; end && i < 4; ++i)
    if (std::string(end) == ENDS[i]) {
      n.end = (End) i;
      found = true;
    }
  if (!found) return false;
  t = n;
  s = m;
  return true;
}
}  // namespace sky::trip
