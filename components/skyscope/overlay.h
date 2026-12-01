#pragma once
// From the feed's aircraft to what the glass shows: which aircraft a frame shows, where on it, how they move between
// reports, their labels and their tracks. Nothing here draws or fetches, so the tests run on a PC.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "feed.h"
#include "geo.h"
#include "glass.h"
#include "plan.h"
#include "psram.h"
#include "settings.h"
#include "shapes.h"
#include "wake.h"

namespace sky::overlay {
// Altitude bands a marker is colored by (tar1090's rainbow): on the ground, below 5,000 ft, below 15,000, below
// 30,000, and above.
inline constexpr int BANDS[] = {5000, 15000, 30000};
// An aircraft climbing or descending at least this many feet a minute is said to: its label's arrow, its card's words.
constexpr int CLIMB_FPM = 200;
// An aircraft is still shown this far beyond the frame, so one that flies in is there at once.
constexpr int MARGIN = 24;
// An aircraft the feed stopped listing is forgotten after this long, and with it its track.
constexpr uint32_t FORGET_MS = 120000;
constexpr size_t TRACK_POINTS = 10;
constexpr int MOST_TRACK_S = 300;

inline int band(const feed::Flight &f) {
  if (f.on_ground) return 0;
  if (!f.has_altitude) return plan::NO_BAND;
  int b = 1;
  for (const int limit : BANDS) b += f.altitude >= limit;
  return b;
}

// Where each aircraft has been, with the moment, so a track is the last N seconds of it. Each aircraft's places are kept in
// PSRAM: five minutes of them (the longest track) are a kilobyte or two an aircraft, which a busy sky made too much of the
// internal RAM.
class Tracks {
 public:
  struct Place { uint32_t at; double lat, lon; };
  void update(const std::vector<feed::Flight> &flights, uint32_t now) {
    for (const auto &f : flights) {
      auto &places = seen_[f.hex];
      const bool moved = places.empty() || places.back().lat != f.lat || places.back().lon != f.lon;
      if (moved) places.push_back({now, f.lat, f.lon});
    }
    for (auto it = seen_.begin(); it != seen_.end();) {
      auto &places = it->second;
      places.erase(std::remove_if(places.begin(), places.end(),
                                  [&](const Place &p) { return now - p.at > (uint32_t) MOST_TRACK_S * 1000; }),
                   places.end());
      if (places.empty() || now - places.back().at > FORGET_MS) it = seen_.erase(it);
      else ++it;
    }
  }
  std::vector<Place> of(const std::string &hex, int seconds, uint32_t now) const {
    std::vector<Place> out;
    const auto found = seen_.find(hex);
    if (found == seen_.end()) return out;
    for (const auto &p : found->second) if (now - p.at <= (uint32_t) seconds * 1000) out.push_back(p);
    return out;
  }
  void clear() { seen_.clear(); }
  size_t size() const { return seen_.size(); }

 private:
  std::map<std::string, std::vector<Place, InPsram<Place>>> seen_;
};

// The color of an aircraft someone watches (1 to plan::WATCH_COLORS), by its registration, callsign or address; 0 for none.
inline int watch_color(const feed::Flight &f, const std::vector<Watch> &watch) {
  if (watch.empty()) return 0;
  const std::string keys[] = {upper_id(f.registration.c_str()), upper_id(f.callsign.c_str()), upper_id(f.hex.c_str())};
  for (const auto &w : watch)
    for (const auto &k : keys)
      if (!k.empty() && k == w.id) return w.color + 1;
  return 0;
}

// The aircraft the frame shows: within the altitudes, on the ground only when asked, inside the frame (on round glass,
// inside its circle, so an aircraft in a corner nobody sees takes no place from one they do), the closest to its middle
// first, at most `most`; then every watched aircraft inside the frame, whatever the rest says.
inline std::vector<const feed::Flight *> shown(const std::vector<feed::Flight> &flights, const Settings &s,
                                               const geo::View &view) {
  std::vector<std::pair<double, const feed::Flight *>> near;
  std::vector<const feed::Flight *> watched;
  const glass::Shape frame{view.width, view.height, view.round};
  auto inside = [&](const geo::Pixel &p) { return glass::holds(frame, p.x, p.y, MARGIN); };
  for (const auto &f : flights) {
    const geo::Pixel p = view.point(f.lat, f.lon);
    if (watch_color(f, s.watch)) {
      if (inside(p)) watched.push_back(&f);
      continue;
    }
    if (f.on_ground && !s.ground) continue;
    // A limit at its end is none: an aircraft below sea level (a low airport, a high pressure) shows with no floor set.
    if (!f.on_ground && f.has_altitude && ((s.alt_min > 0 && f.altitude < s.alt_min) ||
                                           (s.alt_max < ALTITUDE_CEILING && f.altitude > s.alt_max)))
      continue;
    // An aircraft without an altitude is shown only when every altitude is.
    if (!f.on_ground && !f.has_altitude && (s.alt_min > 0 || s.alt_max < ALTITUDE_CEILING)) continue;
    if (!inside(p)) continue;
    near.push_back({std::hypot(p.x - view.width / 2.0, p.y - view.height / 2.0), &f});
  }
  std::sort(near.begin(), near.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  std::vector<const feed::Flight *> out;
  for (size_t i = 0; i < near.size() && (int) i < s.most; ++i) out.push_back(near[i].second);
  out.insert(out.end(), watched.begin(), watched.end());
  return out;
}

// A report cut to what the glass can show, as it comes: the aircraft `shown` would show, and `extra` more of the nearest
// (an aircraft coming into the most shown has its track already), with every watched one. A wide range over a busy sky
// brings hundreds; kept whole, they and their tracks held so much of the internal RAM that no request could be made
// any more, and the report that would have let them go never came.
inline void keep_showable(std::vector<feed::Flight> &flights, const Settings &s, const geo::View &view, int extra) {
  Settings wider = s;
  wider.most = s.most + extra;
  std::vector<feed::Flight> kept;
  const auto chosen = shown(flights, wider, view);
  kept.reserve(chosen.size());
  for (const feed::Flight *f : chosen) kept.push_back(std::move(*const_cast<feed::Flight *>(f)));
  flights = std::move(kept);
}

// What a label says: the choice, or for `auto` what the frame has room for, `px_per_mm` pixels to the millimeter.
inline LabelKind label_kind(const Settings &s, const geo::View &view, float px_per_mm) {
  if (s.label != LABEL_AUTO) return s.label;
  const float small_mm = std::min(view.width, view.height) / std::max(1.0f, px_per_mm);
  return small_mm < 25 ? LABEL_CALLSIGN : LABEL_ALTITUDE;
}

inline std::string altitude_text(const feed::Flight &f, bool metric) {
  if (f.on_ground || !f.has_altitude) return "";
  char out[24];
  if (metric) std::snprintf(out, sizeof(out), "%ld m", std::lround(f.altitude * 0.3048 / 10) * 10);
  else if (f.altitude >= 18000) std::snprintf(out, sizeof(out), "FL%03ld", std::lround(f.altitude / 100.0));
  else std::snprintf(out, sizeof(out), "%ld ft", std::lround(f.altitude / 100.0) * 100);
  return out;
}
// A distance for an aircraft card: tenths below 10 ("8.4 NM", "3.1 km"), whole ones above.
inline std::string distance_text(double meters, bool metric) {
  const double v = metric ? meters / 1000.0 : meters / geo::NM;
  char out[24];
  std::snprintf(out, sizeof(out), v < 9.95 ? "%.1f %s" : "%.0f %s", v, metric ? "km" : "NM");
  return out;
}
// A pass counts as overhead within this much of the spot, and a nearing aircraft is told of when it passes within
// SIGHT_PASS_NM in the next SIGHT_PASS_S.
constexpr double SIGHT_OVERHEAD_NM = 0.5, SIGHT_PASS_NM = 5, SIGHT_PASS_S = 30 * 60;
// Which way to look for an aircraft from the place, for its card: "NE, 25° up, 8.4 NM", "overhead", or "NE, below the
// horizon, 160 NM"; then, for one that passes near in the next half hour, "passes 1.2 NM off in 3 min" (or "overhead
// in 3 min").
inline std::string sight_text(const geo::Sight &s, bool metric) {
  std::string out;
  char part[48];
  if (s.meters < SIGHT_OVERHEAD_NM * geo::NM) {
    out = "Overhead";
  } else {
    if (s.elevation < 0) std::snprintf(part, sizeof(part), "%s, below the horizon, ", geo::compass_point(s.bearing));
    else
      std::snprintf(part, sizeof(part), "%s, %ld\xC2\xB0 up, ", geo::compass_point(s.bearing),
                    std::lround(s.elevation));
    out = part + distance_text(s.meters, metric);
  }
  if (s.nearing && s.closest_meters < SIGHT_PASS_NM * geo::NM && s.closest_s < SIGHT_PASS_S && s.closest_s >= 30 &&
      s.meters >= SIGHT_OVERHEAD_NM * geo::NM) {
    const long minutes = std::max(1L, std::lround(s.closest_s / 60));
    if (s.closest_meters < SIGHT_OVERHEAD_NM * geo::NM)
      std::snprintf(part, sizeof(part), "overhead in %ld min", minutes);
    else
      std::snprintf(part, sizeof(part), "passes %s off in %ld min", distance_text(s.closest_meters, metric).c_str(),
                    minutes);
    out += std::string(", ") + part;
  }
  return out;
}
// Where to look for an aircraft from the place (geo.h sight).
inline geo::Sight sight_of(const feed::Flight &f, double lat, double lon) {
  const double height = f.on_ground || !f.has_altitude ? 0 : f.altitude * 0.3048;
  const bool moving = f.has_speed && f.has_heading && !f.on_ground;
  return geo::sight(lat, lon, f.lat, f.lon, height, moving, f.speed * geo::NM / 3600, f.heading);
}
// The altitude in a label, as a controller's scope writes it: three digits of hundreds of feet ("025", "350"),
// and below the sea a minus and three digits more ("-001"), as at an airfield below sea level. Metric stays in meters.
inline std::string block_altitude(const feed::Flight &f, bool metric) {
  if (f.on_ground || !f.has_altitude) return "";
  if (metric) return altitude_text(f, true);
  char out[24];
  const long hundreds = std::lround(f.altitude / 100.0);
  if (hundreds < 0) std::snprintf(out, sizeof(out), "-%03ld", -hundreds);
  else std::snprintf(out, sizeof(out), "%03ld", hundreds);
  return out;
}
// The arrow after a label's altitude, up for a climb and down for a descent; "" for level flight or no rate.
inline std::string climb_arrow(const feed::Flight &f) {
  if (f.on_ground || !f.has_climb || std::abs(f.climb) < CLIMB_FPM) return "";
  return f.climb > 0 ? plan::ARROW_UP : plan::ARROW_DOWN;
}
// Which way it is going, for its card's arrow: 1 climbing, -1 descending, 0 level (under CLIMB_FPM) or not known.
inline int climb_way(const feed::Flight &f) {
  if (f.on_ground || !f.has_climb || std::abs(f.climb) < CLIMB_FPM) return 0;
  return f.climb > 0 ? 1 : -1;
}
// How fast, roughly, after its card's arrow: "1,800 ft/min" (to the nearest 100) or on a Skyscope set to metric "9 m/s"; ""
// where climb_way is 0.
inline std::string climb_rate(const feed::Flight &f, bool metric) {
  if (!climb_way(f)) return "";
  char out[32];
  if (metric) {
    std::snprintf(out, sizeof(out), "%ld m/s", std::max(1L, std::lround(std::abs(f.climb) * 0.3048 / 60)));
  } else {
    const long fpm = std::lround(std::abs(f.climb) / 100.0) * 100;
    if (fpm >= 1000) std::snprintf(out, sizeof(out), "%ld,%03ld ft/min", fpm / 1000, fpm % 1000);
    else std::snprintf(out, sizeof(out), "%ld ft/min", fpm);
  }
  return out;
}
inline std::string speed_text(const feed::Flight &f, bool metric) {
  if (!f.has_speed) return "";
  char out[24];
  if (metric) std::snprintf(out, sizeof(out), "%ld km/h", std::lround(f.speed * 1.852));
  else std::snprintf(out, sizeof(out), "%ld kt", std::lround(f.speed));
  return out;
}
// The speed in a scope's data block: tens of knots ("43" for 430 kt), or tens of km/h on a Skyscope set to metric.
inline std::string block_speed(const feed::Flight &f, bool metric) {
  if (!f.has_speed) return "";
  char out[24];
  std::snprintf(out, sizeof(out), "%02ld", std::lround((metric ? f.speed * 1.852 : f.speed) / 10));
  return out;
}
// An aircraft's wake category as a controller's scope shows it, the FAA's Consolidated Wake Turbulence category: A
// super, B upper heavy, C lower heavy, D non-pairwise heavy, E 757, F upper large, G lower large, H upper small, I
// lower small. From its type (wake.h); a type the FAA's list does not have is told only where its transponder's class
// leaves no doubt, a light aircraft (A1, under 15,500 lb) or a 757 (A4); "" otherwise.
inline std::string wake_of(const feed::Flight &f) {
  if (const char cwt = wake::of_type(f.type.c_str())) return std::string(1, cwt);
  if (f.category == "A1") return "I";
  if (f.category == "A4") return "E";
  return "";
}
inline std::string name_of(const feed::Flight &f) {
  if (!f.callsign.empty()) return f.callsign;
  if (!f.registration.empty()) return f.registration;
  // A track number of the exchange's own (feed.h made_up_address) is no name: "No ID".
  if (feed::made_up_address(f)) return "No ID";
  std::string hex = f.hex;
  for (auto &c : hex) if (c >= 'a' && c <= 'z') c -= 32;
  return hex;
}

// A label, its lines joined by '\n': the name, then its altitude, then its speed and type (or on a scope's data block
// its speed and wake category).
inline std::string label_of(const feed::Flight &f, LabelKind kind, bool metric) {
  if (kind == LABEL_NONE) return "";
  const std::string name = name_of(f);
  if (kind == LABEL_CALLSIGN) return name;
  std::string altitude = f.on_ground ? std::string("GND") : block_altitude(f, metric);
  if (!altitude.empty()) altitude += climb_arrow(f);
  if (kind == LABEL_ALTITUDE) return altitude.empty() ? name : name + "\n" + altitude;
  if (kind == LABEL_SCOPE) {
    // Like a controller's data block: "N1234" over "350 43 H", whatever the aircraft does not send left out.
    std::string second;
    for (const std::string &field : {altitude, block_speed(f, metric), wake_of(f)})
      if (!field.empty()) second += (second.empty() ? "" : " ") + field;
    return second.empty() ? name : name + "\n" + second;
  }
  std::string first = name, second = altitude;
  if (!f.type.empty()) first += " " + f.type;
  const std::string speed = speed_text(f, metric);
  if (!speed.empty()) second += (second.empty() ? "" : " ") + speed;
  return second.empty() ? first : first + "\n" + second;
}

// Where an aircraft goes in a minute on the frame, in pixels: its heading and ground speed at the view's zoom.
inline std::pair<int, int> velocity(const feed::Flight &f, const geo::View &view) {
  if (f.on_ground || !f.has_speed || !f.has_heading) return {0, 0};
  const double per_minute = f.speed * geo::NM / 60 / geo::meters_per_pixel(f.lat, view.zoom);  // knots: NM an hour
  const double a = geo::radians(f.heading);
  return {(int) std::lround(std::sin(a) * per_minute), (int) std::lround(-std::cos(a) * per_minute)};
}

template<typename T> std::vector<T> thin(const std::vector<T> &points, size_t most) {
  if (points.size() <= most || most < 2) return points;
  std::vector<T> out;
  const double step = (points.size() - 1) / (double) (most - 1);
  for (size_t n = 0; n < most; ++n) out.push_back(points[(size_t) std::lround(n * step)]);
  return out;
}

// The overlay of the frame: every aircraft shown, watched ones last so they lie on top.
inline plan::Overlay build(const std::vector<feed::Flight> &flights, const Settings &s, const geo::View &view,
                           const Tracks &tracks, uint32_t now, float px_per_mm, bool radar) {
  plan::Overlay o;
  o.width = view.width;
  o.height = view.height;
  o.marker = s.marker == MARKER_TYPE ? plan::PLANE : static_cast<plan::Marker>(s.marker);
  o.by_altitude = s.by_altitude;
  o.glide = s.glide;
  o.at = now;
  const LabelKind kind = label_kind(s, view, px_per_mm);
  // The aircraft followed (follow.h) has a label of its own: `auto` is as the others' would be.
  const LabelKind followed_kind = s.follow_label == LABEL_AUTO ? kind : s.follow_label;
  for (const feed::Flight *f : shown(flights, s, view)) {
    plan::Plane p;
    const geo::Pixel at = view.point(f->lat, f->lon);
    p.x = (int) std::lround(at.x);
    p.y = (int) std::lround(at.y);
    p.heading = f->has_heading ? (int) std::lround(f->heading) % 360 : plan::NO_HEADING;
    p.band = band(*f);
    // A scope's aircraft carry their motion whether they glide or not: its vector is where an aircraft is a minute on.
    if (s.glide || radar) std::tie(p.vx, p.vy) = velocity(*f, view);
    p.watch = watch_color(*f, s.watch);
    const LabelKind own = !s.follow_hex.empty() && f->hex == s.follow_hex ? followed_kind : kind;
    p.label = label_of(*f, p.watch && own == LABEL_NONE ? LABEL_CALLSIGN : own, s.metric);
    p.id = f->hex;
    p.estimated = f->estimated;
    if (f->estimated) p.label += std::string(p.label.empty() ? "" : "\n") + "estimated";
    p.kind = s.marker == MARKER_TYPE ? shapes::kind_of(f->category, f->type, f->description) : shapes::AIRLINER;
    if (s.track_s > 0) {
      for (const auto &place : thin(tracks.of(f->hex, s.track_s, now), TRACK_POINTS)) {
        const geo::Pixel q = view.point(place.lat, place.lon);
        p.track.push_back((int16_t) std::lround(q.x));
        p.track.push_back((int16_t) std::lround(q.y));
      }
    }
    o.planes.push_back(std::move(p));
  }
  std::stable_partition(o.planes.begin(), o.planes.end(), [](const plan::Plane &p) { return p.watch == 0; });
  return o;
}
}  // namespace sky::overlay
