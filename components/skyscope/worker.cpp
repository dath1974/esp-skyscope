// The worker task: the aircraft from the ADS-B exchange, the map's tiles into the base frame, and the places typed in the
// menu (places.h). Everything here may take seconds (a TLS handshake, a slow tile server), so none of it runs on
// ESPHome's loop.
#include "skyscope.h"

#include "decode.h"
#include "http.h"
#include "radar.h"
#include "colors.h"
#include "ui.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <nvs.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <list>

namespace esphome::skyscope {
static const char *const TAG = "skyscope.worker";

namespace {
// Tiles as they came (PNG or JPEG bytes), in PSRAM, the least recently drawn going first. A tile the server has none
// of (a chart outside its country) is kept as empty, so it is not asked for again and again. Every board keeps
// CACHE_BYTES of them; one with PSRAM to spare (the P4's 32 MB) keeps more, up to CACHE_MOST_BYTES: half of what is
// free at the start beyond CACHE_HEADROOM, which is left for the frames kept and drawn ahead, the radar's loop and
// a photo. So a map swiped back to, or the next step of an aircraft followed, is there without the network or the card.
constexpr size_t CACHE_BYTES = 3 * 1024 * 1024, CACHE_MOST_BYTES = 12 * 1024 * 1024;
constexpr size_t CACHE_HEADROOM = 8 * 1024 * 1024;
// PSRAM the cache leaves free for the rest of the Skyscope: the frames, the feed, the aircraft's trails. Something that
// finds none aborts, so a board with little to spare (the LCD 2.8B, whose glass's frames take much of it) keeps fewer
// tiles.
constexpr size_t PSRAM_SPARE = 1024 * 1024;
constexpr uint32_t TILE_TTL_MS = 24 * 3600 * 1000;
constexpr size_t MOST_TILE_BYTES = 512 * 1024, MOST_FEED_BYTES = 768 * 1024;
// Of a report, the aircraft beyond the most shown that are kept (overlay.h keep_showable).
constexpr int KEEP_EXTRA = 20;
// A route asked of adsb.lol is kept this long for an aircraft picked again (adsb.lol keeps its own for 20 minutes), and
// this many of them.
constexpr uint32_t ROUTE_KEPT_MS = 20 * 60 * 1000;
constexpr size_t MOST_KNOWN_ROUTES = 24;
// After a route asked of adsb.lol that did not come, no more are asked for this long.
constexpr uint32_t ROUTES_DOWN_MS = 10 * 60 * 1000;
// The photo API's answers kept (photos.h), and the largest a photo is decoded at (the regular thumbnail, 200 wide).
constexpr size_t MOST_KNOWN_PHOTOS = 32;
constexpr int PHOTO_MOST_PX = 256;
// The radio's aircraft are in memory: taken every second while it listens; one with no stick is looked at again soon.
constexpr uint32_t RADIO_EVERY_MS = 1000;
constexpr int RADIO_RETRY_S = 5;
struct Cached {
  tiles::Key key;
  uint8_t *data = nullptr;
  size_t size = 0;
  uint32_t at = 0;
};
class Cache {
 public:
  // The most it keeps, from the PSRAM free as the worker starts.
  void size_to(size_t free_psram) {
    const size_t spare = free_psram > CACHE_HEADROOM ? (free_psram - CACHE_HEADROOM) / 2 : 0;
    limit_ = std::max(CACHE_BYTES, std::min(CACHE_MOST_BYTES, spare));
  }
  size_t limit() const { return limit_; }
  Cached *find(const tiles::Key &k, uint32_t now) {
    for (auto it = items_.begin(); it != items_.end(); ++it) {
      if (!(it->key == k)) continue;
      if (now - it->at > TILE_TTL_MS) {
        drop_(it);
        return nullptr;
      }
      items_.splice(items_.begin(), items_, it);
      return &items_.front();
    }
    return nullptr;
  }
  void clear() {
    while (!items_.empty()) drop_(items_.begin());
  }
  void forget(const tiles::Key &k) {
    for (auto it = items_.begin(); it != items_.end(); ++it)
      if (it->key == k) {
        drop_(it);
        return;
      }
  }
  // Lets the least recently drawn tiles go while there are too many, or PSRAM is short of `size` and the spare.
  void trim(size_t size = 0) {
    while (!items_.empty() && (bytes_ + size > limit_ ||
                               heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < size + PSRAM_SPARE))
      drop_(std::prev(items_.end()));
  }
  // `bytes` of PSRAM in one piece (a frame), letting tiles go until it is had; null with none left to let go.
  void *room(size_t bytes) {
    void *p;
    while (!(p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) && !items_.empty())
      drop_(std::prev(items_.end()));
    return p;
  }
  Cached *keep(const tiles::Key &k, const uint8_t *data, size_t size, uint32_t now) {
    trim(size);
    Cached c{k, nullptr, size, now};
    if (size) {
      c.data = static_cast<uint8_t *>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if (!c.data) return nullptr;
      std::memcpy(c.data, data, size);
    }
    bytes_ += size;
    items_.push_front(c);
    return &items_.front();
  }

 private:
  void drop_(std::list<Cached>::iterator it) {
    bytes_ -= it->size;
    heap_caps_free(it->data);
    items_.erase(it);
  }
  std::list<Cached> items_;
  size_t bytes_ = 0, limit_ = CACHE_BYTES;

 public:
  size_t size() const { return items_.size(); }
  size_t bytes() const { return bytes_; }
};

// How long a source that failed is left alone: a feed that says "too many requests" longer.
// A tile that did not come is asked again after 2 s, then 4, 8 ... at most 60, while the others go on loading; one
// that came but could not be read is fetched again at most this many times.
constexpr uint32_t TILE_RETRY_FIRST_MS = 2000, TILE_RETRY_MOST_MS = 60000;
// The FAA's airspace server is shared by everyone who asks it: a request that failed waits 30 s, then twice as long
// each time it fails again, at most 15 minutes. One it was too busy for waits a minute at least: its limit is of
// requests a minute from all of them.
constexpr uint32_t AIRSPACE_RETRY_FIRST_MS = 30000, AIRSPACE_RETRY_MOST_MS = 15 * 60000, AIRSPACE_BUSY_MS = 60000;
// The airspace shown this long is kept in flash for the next start (airspace.h pack), so a map moved past, or an aircraft
// followed step by step, does not write the flash each time.
constexpr uint32_t AIRSPACE_KEEP_AFTER_MS = 60000;
const char *const AIRSPACE_NVS = "skyscope_air", *const AIRSPACE_NVS_KEY = "map";
constexpr int TILE_UNREADABLE_MOST = 3;
// The calendar (calendar.h) is read every 30 minutes: a flight added or moved is seen well before it leaves. A reading
// that failed is tried again in a minute, then twice as long each time, at most the 30 minutes.
constexpr uint32_t CALENDAR_EVERY_MS = 30 * 60000, CALENDAR_RETRY_FIRST_MS = 60000;
// The map card (card.h): a download asks a tile every DOWNLOAD_GAP_MS at most, only while the map shown is whole; a
// tile that fails waits 2 s, then twice as long each time, at most 5 minutes, and after DOWNLOAD_TRIES is left out.
// Its record on the card is written every DOWNLOAD_SAVE_EVERY tiles. Nothing more is written to a card with less than
// CARD_RESERVE_BYTES free, and its free space is looked at again every CARD_SPACE_EVERY tiles written.
constexpr uint32_t DOWNLOAD_GAP_MS = 400, DOWNLOAD_RETRY_FIRST_MS = 2000, DOWNLOAD_RETRY_MOST_MS = 5 * 60000;
constexpr int DOWNLOAD_TRIES = 6;
constexpr size_t DOWNLOAD_SAVE_EVERY = 25, DOWNLOAD_SKIPS_A_TURN = 64;
constexpr uint64_t CARD_RESERVE_BYTES = 64ULL * 1024 * 1024;
constexpr uint32_t CARD_SPACE_EVERY = 100;
// Tiles cleared are deleted this many files at a turn, while the map shown is whole; a turn that deletes none (a file
// the card will not let go) counts, and after CLEAR_STALLS of them the rest is left.
constexpr int CLEAR_A_TURN = 24, CLEAR_STALLS = 50;
// What is on the card is counted this many files and folders at a turn, while the map shown is whole.
constexpr int COUNT_A_TURN = 96;
const std::string JOB_PATH = std::string(card::ROOT) + "/tiles/job.txt";
// The clock's Unix seconds for the card's tiles, 0 while it is not set (no network has set it yet).
uint32_t unix_now() {
  const time_t t = ::time(nullptr);
  return t > 1600000000 ? (uint32_t) t : 0;
}

// The airspace kept in flash (airspace.h unpack): the map, the requests it answered and when; false if none is kept.
bool load_airspace(airspace::Map &map, std::string &key, uint32_t &unix_s) {
  nvs_handle_t h;
  if (nvs_open(AIRSPACE_NVS, NVS_READONLY, &h) != ESP_OK) return false;
  size_t size = 0;
  bool ok = nvs_get_blob(h, AIRSPACE_NVS_KEY, nullptr, &size) == ESP_OK && size > 0 &&
            size <= airspace::MOST_KEPT_BYTES + 1024;
  if (ok) {
    std::vector<uint8_t> bytes(size);  // in PSRAM, as any block this large
    ok = nvs_get_blob(h, AIRSPACE_NVS_KEY, bytes.data(), &size) == ESP_OK &&
         airspace::unpack(bytes.data(), size, map, key, unix_s);
  }
  nvs_close(h);
  return ok;
}
bool keep_airspace(const std::vector<uint8_t> &bytes) {
  nvs_handle_t h;
  if (nvs_open(AIRSPACE_NVS, NVS_READWRITE, &h) != ESP_OK) return false;
  const bool ok = nvs_set_blob(h, AIRSPACE_NVS_KEY, bytes.data(), bytes.size()) == ESP_OK && nvs_commit(h) == ESP_OK;
  nvs_close(h);
  return ok;
}

struct Pending {
  size_t index;          // into the plan's keys
  uint32_t due = 0;      // millis() when it may be asked again
  int failures = 0, unreadable = 0;
};

// The places a search typed in the menu finds (places.h): an airport by its code, and nothing more when there is one;
// else airports by their name and OpenStreetMap's places. Nominatim is asked at most once a second, however quickly
// searches come; `nominatim_at` is when it was last asked.
std::vector<places::Found> find_places(const std::string &q, http::Body &body, const std::string &agent,
                                       uint32_t &nominatim_at, std::string &error) {
  using namespace places;
  std::vector<Found> named, osm;
  JsonDocument doc;
  std::string why;
  auto ask = [&](const std::string &url) {
    body.clear();
    const http::Result r = http::get(url, body, MOST_REPLY_BYTES, agent, "application/json");
    if (r.status != 200 && why.empty())
      why = "The search had no answer (" + (r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error) + ")";
    return r.status == 200;
  };
  const char *text = nullptr;
  const std::string code = code_url(q);
  if (!code.empty() && ask(code)) {
    text = reinterpret_cast<const char *>(body.data);
    if (!read_faa(text, body.size, doc, named, why)) named.clear();
    if (!named.empty()) {
      named.resize(1);
      return named;
    }
  }
  const std::string by_name = named_url(q);
  if (!by_name.empty() && ask(by_name)) {
    text = reinterpret_cast<const char *>(body.data);
    if (!read_faa(text, body.size, doc, named, why)) named.clear();
  }
  const uint32_t since = millis() - nominatim_at;
  if (nominatim_at && since < 1100) vTaskDelay(pdMS_TO_TICKS(1100 - since));
  nominatim_at = millis() | 1;
  if (ask(nominatim_url(q))) {
    text = reinterpret_cast<const char *>(body.data);
    read_nominatim(text, body.size, q, doc, osm, why);
  }
  body.clear();
  std::vector<Found> all = in_order(named, osm);
  if (all.empty()) error = why;
  return all;
}

// Where the Skyscope may be, for a search with nothing typed: `found` holds where its own radio's aircraft put it
// (locate.h), if they do, and `why` why not; then where its internet address is (freeipapi.com, asked only now). Each
// is offered to pick, never set by itself.
std::vector<places::Found> find_here(std::vector<places::Found> found, std::string why, bool connected,
                                     http::Body &body, const std::string &agent, std::string &error) {
  if (connected) {
    body.clear();
    const http::Result r = http::get(places::IP_PLACE_URL, body, places::MOST_REPLY_BYTES, agent, "application/json");
    places::Found place;
    std::string e;
    JsonDocument doc;
    if (r.status == 200 && places::read_ip_place(reinterpret_cast<const char *>(body.data), body.size, doc, place, e))
      found.push_back(place);
    else if (why.empty())
      why = r.status != 200 ? "freeipapi.com had no answer (" +
                                  (r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error) + ")"
                            : e;
    body.clear();
  } else if (why.empty()) {
    why = "The Skyscope is not on a network";
  }
  if (found.empty()) error = why;
  return found;
}

// The weather for the weather page (weather.h): the station set, or the nearest to the place that reports, its METAR,
// TAF and MOS, and the advisories and pilot reports over the map. A part that fails leaves the rest.
std::shared_ptr<weather::Report> find_weather(const Settings &settings, http::Body &body, const std::string &agent) {
  using namespace weather;
  auto report = std::make_shared<Report>();
  JsonDocument doc;
  auto note = [&](const std::string &e) {
    if (report->error.empty()) report->error = e;
  };
  // A reply in `body`, or why not.
  auto ask = [&](const std::string &url) {
    body.clear();
    const http::Result r = http::get(url, body, MOST_REPLY_BYTES, agent, "application/json");
    if (r.status == 200 || r.status == 204) {
      if (r.status == 204) body.clear();
      return true;
    }
    const std::string why = r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error;
    note("No answer from the weather service (" + why + ")");
    return false;
  };
  auto text = [&]() { return reinterpret_cast<const char *>(body.data); };
  std::string error;
  std::vector<Metar> metars;
  const std::string set = station_id(settings.weather_station);
  if (ask(set.empty() ? nearby_url(settings.lat, settings.lon) : metar_url(set))) {
    if (!read_metars(text(), body.size, doc, metars, error)) note(error);
    const int i = set.empty() ? nearest(metars, settings.lat, settings.lon) : (metars.empty() ? -1 : 0);
    if (i >= 0) {
      report->has_metar = true;
      report->metar = metars[i];
      report->station = metars[i].id;
    } else if (error.empty()) {
      note(set.empty() ? "No station reports near the place: set one in the menu" : "No METAR from " + set);
    }
  }
  if (report->station.empty()) report->station = set;
  if (!report->station.empty()) {
    if (ask(taf_url(report->station)) && !read_taf(text(), body.size, doc, report->taf, error)) note(error);
    // The MOS is for stations of the United States: none elsewhere is no error.
    body.clear();
    const http::Result r = http::get(mos_url(report->station), body, MOST_REPLY_BYTES, agent, "application/json");
    if (r.status == 200) read_mos(text(), body.size, doc, report->mos, error);
  }
  // As far as the aircraft come from at most: a range out over an ocean asks no more of the weather than that.
  const int range_nm = std::min(settings.range_nm, FEED_REACH_NM);
  const double reach = std::max(50, range_nm);
  if (ask(airsigmet_url()) &&
      !read_sigmets(text(), body.size, doc, settings.lat, settings.lon, reach, report->advisories, error))
    note(error);
  if (ask(gairmet_url()) &&
      !read_gairmets(text(), body.size, doc, settings.lat, settings.lon, reach, report->advisories, error))
    note(error);
  if (ask(pirep_url(settings.lat, settings.lon, range_nm)) &&
      !read_pireps(text(), body.size, doc, report->pireps, error))
    note(error);
  body.clear();
  if (body.room > 256 * 1024) body.release();
  return report;
}
}  // namespace

void Skyscope::worker_main(void *self) { static_cast<Skyscope *>(self)->worker_(); }

void Skyscope::worker_() {
  Cache cache;
  cache.size_to(heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  ESP_LOGI(TAG, "Tile cache: up to %u KB", (unsigned) (cache.limit() / 1024));
  http::Body body;
  Settings settings;
  tiles::Plan plan;
  uint32_t settings_rev = 0, plan_rev = 0, painting_rev = 0;
  std::vector<Pending> pending;  // the plan's tiles not drawn yet, in its order (nearest the middle first)
  // What the frame being drawn shows (tiles.h frame_key), and whether a tile of it was given up; the frame kept, what
  // it shows and when it was drawn. Counters for /api/status.
  std::string painting_key, kept_key;
  bool gave_up = false;
  uint32_t kept_at = 0, tiles_fetched = 0, tiles_from_cache = 0, frames_again = 0;
  uint64_t tile_bytes_fetched = 0;
  // How long tiles and frames take (/api/status), and when the frame being drawn was begun.
  Shared::TileTimes times;
  int64_t frame_began_us = 0;
  int frame_drawn = 0;  // its tiles drawn since it was begun
  // The frame of the next step while an aircraft is followed (follow.h next_center), drawn ahead while the glass shows
  // this one: its plan, what it shows, which of its tiles are in it and which were tried, and the next to try.
  tiles::Plan ahead;
  uint32_t ahead_rev = 0;
  std::string ahead_key;
  std::vector<uint8_t> ahead_done;  // per tile: 0 not yet, 1 drawn, 2 tried and not drawn (left to the frame itself)
  size_t ahead_next = 0;
  uint16_t *ahead_frame = nullptr;
  bool ahead_fresh = false;  // a new plan ahead, its frame not cleared yet
  uint32_t bench_rev = 0, bench_seen = 0;  // the test API's benchmark: asked, and done
  int bench_runs = 3;
  // The radar (radar.h): the latest scan and when to ask again; what the map kept without it shows (frame_key);
  // whether the frame has a scan on it, which, which of the loop's, and when the next is due.
  uint32_t radar_latest = 0, radar_check_due = 0, radar_shown = 0, radar_step_due = 0;
  size_t radar_index = 0;
  std::string clean_key;
  bool radar_drawn = false, radar_looping = false;
  std::vector<radar::Overlay> overlays;  // what each scan drawn over the clean map changed (radar.h)
  uint32_t feed_due = 0;
  bool was_screen_off = false;  // the aircraft were last asked for with the screen off, at its slower pace
  std::string feed_key;  // the place, range and sources the last request was for: a new one asks at once
  std::string receiver_url;  // the receiver's address the last request was for
  providers::Providers providers;
  std::string airspace_asked;  // the requests (airspace.h Ask) the airspace shown answered
  uint32_t airspace_due = 0, airspace_wait = 0;
  // The airspace shown: since when, whether from the network, and when its reply came (Unix seconds, 0 if unknown).
  std::shared_ptr<const airspace::Map> airspace_shown;
  uint32_t airspace_shown_at = 0, airspace_unix = 0;
  bool airspace_fetched = false;
  // The airspace kept in flash for a restart (airspace.h pack): read once here, and what it answered.
  std::shared_ptr<const airspace::Map> kept_airspace;
  std::string kept_airspace_key;
  uint32_t kept_airspace_unix = 0;
  {
    auto map = std::make_shared<airspace::Map>();
    if (load_airspace(*map, kept_airspace_key, kept_airspace_unix)) {
      ESP_LOGI(TAG, "Airspace kept: %u areas, %u runways", (unsigned) map->areas.size(),
               (unsigned) map->runways.size());
      kept_airspace = std::move(map);
    }
  }
  // The frame's size, the plan's own: it changes as the calendar is put beside the map or taken away. Every frame has
  // room for the whole glass (frame_bytes_), so one drawn for the size before never runs past its end.
  int width = width_, height = height_;
  uint32_t search_rev = 0, nominatim_at = 0, weather_ask = 0;
  bool was_offline = false, was_card = false;
  // The aircraft followed (follow.h): the settings before the view's follow (`settings` is them as shown), the view's
  // middle the loop gave, the aircraft as the reports have seen it and for which follow, the asks still to make for it and
  // when the next is due. exchange_at: when an exchange was last asked, so two requests are never too close.
  Settings saved;
  follow::Center center;
  uint32_t center_rev = 0;
  follow::Follower follower;
  std::string follow_for, follow_hex_for;
  std::vector<follow::Ask> follow_asks;
  size_t follow_next = 0;
  uint32_t follow_due = 0, exchange_at = 0;
  uint32_t near_due = 0;  // the next ask for the radio's page (hearing.h)
  // The calendar (calendar.h): the address last read, when it is read next, and how long a failed reading waits.
  std::string calendar_for, calendar_airline_for;
  uint32_t calendar_due = 0, calendar_wait = 0;
  // Its route (follow.h): the callsign it was asked for, and when it may be asked again.
  std::string route_for;
  uint32_t route_due = 0;
  // The aircraft picked on the glass, whose route its card shows: asked, and answered.
  follow::RouteAsk picked_ask;
  uint32_t picked_ask_rev = 0, picked_done_rev = 0;
  // Routes asked lately, by callsign (none known among them too), so an aircraft picked again is not asked again.
  struct KnownRoute {
    follow::Route route;
    std::string callsign;
    uint32_t at = 0;
  };
  std::vector<KnownRoute> known_routes;
  // The photo of the aircraft picked (photos.h): asked, and the API's answers kept lately by hex (none among them too).
  std::string photo_ask;
  uint32_t photo_ask_rev = 0, photo_done_rev = 0;
  struct KnownPhoto {
    std::string hex;
    photos::Photo photo;
    uint32_t at = 0;
  };
  std::vector<KnownPhoto> known_photos;
  // What the Skyscope has seen in range (sightings.h): visits that ended, for the card's log.
  std::vector<sightings::Visit> ended;
  auto publish_follower = [&]() {
    std::lock_guard<std::mutex> guard(lock_);
    shared_.follower = follower;
    shared_.follower_for = follow_for;
    shared_.follower_rev++;
  };
  // Waits out the gap an exchange asks between two requests, from the last one to either.
  auto space_out = [&]() {
    const uint32_t since = millis() - exchange_at;
    if (exchange_at && since < follow::ASK_GAP_MS) vTaskDelay(pdMS_TO_TICKS(follow::ASK_GAP_MS - since));
  };
  // A route from adsb.lol's routeset (follow.h), from those asked lately or asked now; false when it did not answer.
  uint32_t routes_down_until = 0, hexdb_down_until = 0;
  (void) hexdb_down_until;  // a build without hexdb.io's routes has no use for it
  auto route_of = [&](const follow::RouteAsk &plane, follow::Route &route) {
    const std::string id = follow::route_callsign(plane.callsign);
    // A callsign without a letter or a digit names no flight: no route is known, and nobody is asked for one.
    if (id.empty()) return true;
    const uint32_t now = millis();
    for (auto it = known_routes.begin(); it != known_routes.end(); ++it) {
      if (now - it->at > ROUTE_KEPT_MS) continue;
      if (it->callsign == id) {
        route = it->route;
        route.callsign = plane.callsign;
        return true;
      }
    }
    // adsb.lol first (its route data may be shared), left alone a while after it does not answer, not asked again
    // at every tap.
    bool answered = false;
    std::string error;
    if (!routes_down_until || (int32_t) (now - routes_down_until) >= 0) {
      space_out();
      body.clear();
      const http::Result r = http::post_json(follow::ROUTESET_URL, follow::routeset_body(plane), body, 32 * 1024,
                                             agent_);
      exchange_at = millis() | 1;
      JsonDocument doc;
      error = r.error;
      // adsb.lol has answered the routeset with 201 Created, and of late with 201 and nothing at all.
      const char *text = reinterpret_cast<const char *>(body.data);
      answered = (r.status == 200 || r.status == 201) &&
                 follow::read_routeset(text, body.size, doc, plane, route, error);
      body.clear();
      if (!answered) {
        routes_down_until = (millis() + ROUTES_DOWN_MS) | 1;
        ESP_LOGW(TAG, "Route of %s from adsb.lol: %s; not asked for %u min", id.c_str(), error.c_str(),
                 (unsigned) (ROUTES_DOWN_MS / 60000));
      }
    }
#ifdef SKYSCOPE_HEXDB_ROUTES
    // Then hexdb.io (a build with hexdb_routes), where adsb.lol knows none or does not answer.
    if ((!answered || !route.known) && (!hexdb_down_until || (int32_t) (now - hexdb_down_until) >= 0)) {
      body.clear();
      const http::Result r = http::get(follow::hexdb_url(plane.callsign), body, 16 * 1024, agent_, "application/json");
      JsonDocument doc;
      error = r.error;
      const char *text = reinterpret_cast<const char *>(body.data);
      const bool read = (r.status == 200 || r.status == 404) &&
                        follow::read_hexdb(text, body.size, doc, plane, route, error);
      body.clear();
      if (read) {
        answered = true;
      } else {
        hexdb_down_until = (millis() + ROUTES_DOWN_MS) | 1;
        ESP_LOGW(TAG, "Route of %s from hexdb.io: %s; not asked for %u min", id.c_str(), error.c_str(),
                 (unsigned) (ROUTES_DOWN_MS / 60000));
      }
    }
#endif
    if (!answered) return false;
    ESP_LOGI(TAG, "Route of %s: %s", id.c_str(), route.known ? (route.from + " to " + route.to).c_str() : "none known");
    auto stale = [&](const KnownRoute &k) { return now - k.at > ROUTE_KEPT_MS || k.callsign == id; };
    known_routes.erase(std::remove_if(known_routes.begin(), known_routes.end(), stale), known_routes.end());
    if (known_routes.size() >= MOST_KNOWN_ROUTES) known_routes.erase(known_routes.begin());
    known_routes.push_back({route, id, now});
    return true;
  };

  // ---- The map card: mounted at the start, and a download left unfinished (by a restart) carried on.
  uint32_t download_ask = 0, stop_ask = 0, mount_ask = 0, clear_ask = 0, format_ask = 0, count_ask = 0;
  card::Plan job;
  bool downloading = false;
  int job_failures = 0;
  uint32_t job_due = 0, card_writes = 0;
  bool card_room = true;
  int clear_stalls = 0;
  // The count of what is on the card (card.h Tally): under way into `counting`, and the tiles written when the last
  // one began, so a card nothing was written to since is not counted again.
  bool tallying = false;
  card::Tally counting;
  uint32_t counted_written = 0;
  Shared::Card card_state;
  auto card_space = [&]() {
    uint64_t total = 0, free = 0;
    uint32_t cluster = 0;
    if (card_io::space(total, free, cluster)) {
      card_state.total = total;
      card_state.free = free;
      card_state.cluster = cluster;
      card_room = free >= CARD_RESERVE_BYTES;
    }
  };
  auto publish_card = [&]() {
    card_state.mounted = card_io::mounted();
    card_state.downloading = downloading;
    card_state.area = job.area;
    card_state.total_tiles = job.total;
    std::lock_guard<std::mutex> guard(lock_);
    const int missing = shared_.card.missing;  // the tile loop's own
    shared_.card = card_state;
    shared_.card.missing = missing;
  };
  auto save_job = [&]() {
    if (downloading) card_io::write_text(JOB_PATH, card::job_text(job.area, card_state.next));
  };
  auto stop_job = [&](const std::string &why) {
    downloading = false;
    card_state.download_error = why;
    card_state.waiting_s = 0;
    card_io::remove(JOB_PATH);
  };
  auto start_job = [&](const card::Area &area, size_t next) {
    std::string error;
    if (!card_io::mounted()) error = "No map card";
    else if (!card::plan(area, job, error)) job.area = area;
    if (!error.empty()) {
      downloading = false;
      card_state.download_error = error;
      return;
    }
    downloading = true;
    job_failures = 0;
    job_due = millis();
    card_state.next = std::min(next, job.total);
    card_state.fetched = card_state.skipped = card_state.given_up = 0;
    card_state.download_error.clear();
    save_job();
    ESP_LOGI(TAG, "Download: %s, %d NM, zoom %d, %u tiles from %u", card::map_of(area.style), area.radius_nm,
             area.z_max, (unsigned) job.total, (unsigned) card_state.next);
  };
  auto start_count = [&]() {
    card_io::tally_start();
    counting = card::Tally{};
    tallying = true;
    counted_written = card_state.written;
    card_state.tally.counting = true;
  };
  auto mount_card = [&]() {
    std::string error;
    const bool mounted = card_io::mount(card_config_, error);
    card_state.unformatted = card_io::unformatted();
    if (mounted) {
      card_state.error.clear();
      card_space();
      card_io::about(card_state.about);
      start_count();
      // Tiles cleared before a restart, not all deleted yet.
      card_state.clearing = card_io::remove_some(card::trash_path(), 0) >= 0;
      std::string text;
      card::Area area;
      size_t next = 0;
      if (!downloading && card_io::read_text(JOB_PATH, text) && card::read_job(text.c_str(), area, next))
        start_job(area, next);
    } else {
      card_state.error = error;
    }
    publish_card();
  };
  if (card_fitted_) mount_card();

  while (true) {
    // The times this loop waits for, kept from growing so old that they read as yet to come (ticks.h): a layer off or
    // the screen asleep for weeks leaves them unasked.
    {
      const uint32_t at = millis();
      for (uint32_t *due : {&feed_due, &airspace_due, &follow_due, &near_due, &route_due, &job_due, &radar_check_due,
                            &radar_step_due, &calendar_due})
        ticks::keep_past(*due, at);
      ticks::expire(routes_down_until, at);
      ticks::expire(hexdb_down_until, at);
    }
    cache.trim();  // PSRAM taken since by anything else comes out of the cache
    bool online, polling, screen_off, updating;
    std::string search;
    bool search_here = false;
    bool connected, wants_weather = false, wants_near = false;
    bool new_download = false, stop_download = false, remount = false, clear_tiles = false, format_card = false,
         count_card = false;
    card::Area download;
    {
      std::lock_guard<std::mutex> guard(lock_);
      updating = shared_.updating;
      if (shared_.download_ask != download_ask) {
        download_ask = shared_.download_ask;
        download = shared_.download;
        new_download = true;
      }
      if (shared_.stop_ask != stop_ask) {
        stop_ask = shared_.stop_ask;
        stop_download = true;
      }
      if (shared_.mount_ask != mount_ask) {
        mount_ask = shared_.mount_ask;
        remount = true;
      }
      if (shared_.clear_ask != clear_ask) {
        clear_ask = shared_.clear_ask;
        clear_tiles = true;
      }
      if (shared_.format_ask != format_ask) {
        format_ask = shared_.format_ask;
        format_card = true;
      }
      if (shared_.count_ask != count_ask) {
        count_ask = shared_.count_ask;
        count_card = true;
      }
      // The screen off counts as offline: nobody sees tiles, so none are asked for, and the aircraft only where the
      // person asked for them meanwhile (asleep.h), for the alerts. So does an update: its download has the network to
      // itself. A Skyscope running on its radio alone (offline.h) needs no network.
      const bool radio_only = shared_.offline;
      const bool reachable = (shared_.online || radio_only) && !shared_.updating;
      screen_off = shared_.asleep;
      online = reachable && !screen_off;
      polling = reachable && asleep::polls(shared_.settings, screen_off);
      connected = shared_.online;
      wants_near = shared_.radio_page;
      // Off a network, the settings as the loop shows them: the radio's aircraft over the card's map or the radar,
      // nothing to fetch.
      const bool has_card = card_io::mounted();
      if (radio_only != was_offline || has_card != was_card) {
        was_offline = radio_only;
        was_card = has_card;
        settings_rev = 0;
      }
      if (shared_.search_rev != search_rev) {
        search = shared_.search;
        search_here = shared_.search_here;
        search_rev = shared_.search_rev;
      }
      if (shared_.weather_ask != weather_ask) {
        weather_ask = shared_.weather_ask;
        wants_weather = true;
      }
      if (shared_.photo_ask_rev != photo_ask_rev) {
        photo_ask = shared_.photo_ask;
        photo_ask_rev = shared_.photo_ask_rev;
        // A card closed, or another aircraft picked: the photo held goes at once, as it is no longer shown.
        if (shared_.photo && shared_.photo->hex != photo_ask) {
          shared_.photo.reset();
          shared_.photo_rev++;
        }
      }
      if (shared_.route_ask_rev != picked_ask_rev) {
        picked_ask = shared_.route_ask;
        picked_ask_rev = shared_.route_ask_rev;
      }
      bool reshow = false;
      if (shared_.settings_rev != settings_rev) {
        saved = radio_only ? offline::shown(shared_.settings, has_card) : shared_.settings;
        settings_rev = shared_.settings_rev;
        reshow = true;
        // Painted with the settings before: begun again.
        ahead_key.clear();
        ahead_fresh = true;
      }
      if (shared_.center_rev != center_rev) {
        center = shared_.center;
        center_rev = shared_.center_rev;
        reshow = true;
      }
      if (reshow) settings = follow::shown(saved, radio_only ? follow::Center{} : center);
      if (shared_.plan_rev != plan_rev) {
        plan = shared_.plan;
        if (plan.view.width > 0) {
          width = plan.view.width;
          height = plan.view.height;
        }
        plan_rev = shared_.plan_rev;
      }
      if (shared_.bench_rev != bench_rev) {
        bench_rev = shared_.bench_rev;
        bench_runs = std::max(1, std::min(20, shared_.bench_runs));
      }
      if (shared_.ahead_rev != ahead_rev) {
        ahead = shared_.ahead;
        ahead_rev = shared_.ahead_rev;
        ahead_key.clear();
        ahead_fresh = true;
      }
    }
    // ---- A place to find, typed in the menu: before anything else, as someone is waiting for it, and with no place
    // set yet (it is how one is set).
    if (!search.empty() || search_here) {
      std::vector<places::Found> found;
      std::string error;
      if (search_here) {
        std::string why;
#ifdef USE_SKYSCOPE_RADIO
        if (radio_ && radio_->streaming()) {
          size_t heard = 0;
          const sky::locate::Fix fix = radio_->fix(heard);
          if (fix.found) found.push_back(places::radio_place(fix, settings.metric));
          else why = places::radio_waiting(heard);
        }
#endif
        found = find_here(std::move(found), why, connected, body, agent_, error);
      } else if (connected) found = find_places(search, body, agent_, nominatim_at, error);
      else error = "The Skyscope is not on a network";
      if (found.empty() && error.empty()) error = "Nothing found";
      ESP_LOGI(TAG, "Search: %u places found", (unsigned) found.size());
      std::lock_guard<std::mutex> guard(lock_);
      shared_.found = std::move(found);
      shared_.search_error = error;
      shared_.found_rev = search_rev;
    }
    // ---- The weather, when the weather page asks: someone is looking at it.
    if (wants_weather) {
      std::shared_ptr<weather::Report> report;
      if (!connected) {
        report = std::make_shared<weather::Report>();
        report->error = "The Skyscope is not on a network";
      } else if (!settings.located) {
        report = std::make_shared<weather::Report>();
        report->error = "No place is set";
      } else {
        report = find_weather(settings, body, agent_);
      }
      ESP_LOGI(TAG, "Weather: %s%s", report->has_metar ? "a METAR" : "no METAR",
               report->error.empty() ? "" : (", " + report->error).c_str());
      std::lock_guard<std::mutex> guard(lock_);
      shared_.weather = std::move(report);
      shared_.weather_rev = weather_ask;
    }
    // ---- The map card: looked for again when the page asks, and a download started or stopped.
    if (remount && card_fitted_ && !card_io::mounted()) mount_card();
    if (stop_download && downloading) {
      ESP_LOGI(TAG, "Download stopped at %u of %u", (unsigned) card_state.next, (unsigned) job.total);
      stop_job("");
      publish_card();
    }
    if (new_download) {
      start_job(download, 0);
      publish_card();
    }
    // Formatted: everything on the card goes, a card with no FAT32 on it too. The tiles in memory go with it.
    if (format_card && card_fitted_) {
      if (downloading) stop_job("");
      tallying = false;
      card_state.formatting = true;
      publish_card();
      std::string error;
      const bool ok = card_io::mounted() ? card_io::format(error) : card_io::mount(card_config_, error, true);
      card_state.formatting = false;
      card_state.unformatted = !ok && card_io::unformatted();
      card_state.error = ok ? std::string() : error;
      if (ok) {
        cache.clear();
        card_state.clearing = false;
        card_state.cleared = 0;
        card_state.total_tiles = 0;
        job = card::Plan{};
        card_space();
        card_io::about(card_state.about);
        // Nothing on it now but an empty folder of tiles.
        card_state.tally = card::Tally{};
        card_state.tally.counted = true;
        counted_written = card_state.written;
        ESP_LOGI(TAG, "Map card formatted: %u MB free", (unsigned) (card_state.free / (1024 * 1024)));
      }
      publish_card();
    }
    // Cleared: the folder of tiles moved aside at once (a new empty one in its place), its files deleted a few at a
    // time from here on. A download under way stops: its record was among them.
    if (clear_tiles && card_io::mounted()) {
      if (downloading) stop_job("");
      const std::string tiles_folder = std::string(card::ROOT) + "/tiles";
      if (card_io::make_folder(card::trash_path()) &&
          card_io::rename(tiles_folder, card::trash_name(millis() ^ (uint32_t) esp_timer_get_time()))) {
        card_io::make_folder(tiles_folder);
        cache.clear();
        card_state.clearing = true;
        clear_stalls = 0;
        start_count();  // the folder of tiles is empty now: counted at once
        ESP_LOGI(TAG, "Map card: the tiles cleared");
      } else {
        card_state.error = "the tiles could not be cleared";
      }
      publish_card();
    }
    if (card_state.clearing && card_io::mounted() && (pending.empty() || !online)) {
      const int n = card_io::remove_some(card::trash_path(), CLEAR_A_TURN);
      if (n > 0) {
        card_state.cleared += n;
        clear_stalls = 0;
      }
      if (n < 0 || (n == 0 && ++clear_stalls >= CLEAR_STALLS)) {
        ESP_LOGI(TAG, "Map card: %u old files and folders deleted%s", (unsigned) card_state.cleared,
                 n < 0 ? "" : ", some would not go");
        card_state.clearing = false;
        card_space();
      }
      if (n != 0) publish_card();
    }
    // Counted again when asked, where tiles were written since the last count (or none has finished), and a few
    // files at a time while the map shown is whole.
    if (count_card && card_io::mounted() && !tallying &&
        (!card_state.tally.counted || card_state.written != counted_written)) {
      start_count();
      publish_card();
    }
    if (tallying && (pending.empty() || !online)) {
      const int done = card_io::tally_step(counting, COUNT_A_TURN);
      if (done) {
        tallying = false;
        if (done > 0) {
          card_state.tally = counting;
          card_state.tally.counted = true;
          card_space();
          ESP_LOGI(TAG, "Map card: %u tiles in %u MB, a log of %u MB", (unsigned) counting.tile_count(),
                   (unsigned) (counting.tile_bytes() / (1024 * 1024)), (unsigned) (counting.log_bytes / (1024 * 1024)));
        }
        card_state.tally.counting = false;
        publish_card();
      }
    }
    // A tile of the download, while on a network and the map shown is whole (the screen asleep too: it was asked for).
    if (downloading && connected && !updating && (pending.empty() || !online) && (int32_t) (millis() - job_due) >= 0) {
      const uint32_t clock = unix_now();
      // What the card has already, and still good, is skipped: several at a turn, as they cost no request.
      size_t skips = 0;
      card::Header have;
      while (card_state.next < job.total && skips < DOWNLOAD_SKIPS_A_TURN &&
             card_io::read_header(job.at(card_state.next), have) && card::fresh(have, clock)) {
        ++card_state.next;
        ++card_state.skipped;
        ++skips;
      }
      if (!card_io::mounted()) {
        stop_job("The map card is gone");
      } else if (!card_room) {
        stop_job("The map card is full");
      } else if (card_state.next < job.total && !skips) {
        const tiles::Key key = job.at(card_state.next);
        body.clear();
        ui::worker_phase = ui::TILE_FETCH;
        const http::Result r = http::get(tiles::url(settings, key), body, MOST_TILE_BYTES, agent_,
                                         "image/png,image/jpeg");
        ui::worker_phase = ui::IDLE;
        const bool empty = r.status == 404 || r.status == 204;
        if (r.status == 200 || empty) {
          const card::Header h = card::header_for(clock, card::lifetime_s(key.style, r.max_age_s), empty);
          if (card_io::write(key, h, empty ? nullptr : body.data, empty ? 0 : body.size)) {
            ++card_state.written;
            if (++card_writes % CARD_SPACE_EVERY == 0) card_space();
          } else {
            ++card_state.failed;
          }
          if (r.status == 200) {
            ++tiles_fetched;
            tile_bytes_fetched += body.size;
          }
          ++card_state.next;
          ++card_state.fetched;
          job_failures = 0;
          card_state.waiting_s = 0;
          job_due = millis() + DOWNLOAD_GAP_MS;
        } else {
          // The server is busy or the network down: the same tile again later, then on without it.
          ++job_failures;
          uint32_t wait =
              std::min<uint32_t>(DOWNLOAD_RETRY_MOST_MS, DOWNLOAD_RETRY_FIRST_MS << std::min(job_failures - 1, 8));
          wait = std::max<uint32_t>(wait, (uint32_t) r.retry_after_s * 1000);
          ESP_LOGW(TAG, "Download %u/%u/%u: %s, again in %u s", key.z, (unsigned) key.x, (unsigned) key.y,
                   r.error.c_str(), (unsigned) (wait / 1000));
          card_state.download_error = r.error;
          if (job_failures >= DOWNLOAD_TRIES) {
            ++card_state.next;
            ++card_state.given_up;
            job_failures = 0;
          }
          card_state.waiting_s = wait / 1000;
          job_due = millis() + wait;
        }
        body.clear();
      }
      if (downloading && card_state.next >= job.total) {
        ESP_LOGI(TAG, "Download done: %u fetched, %u on the card already, %u left out", (unsigned) card_state.fetched,
                 (unsigned) card_state.skipped, (unsigned) card_state.given_up);
        stop_job("");
        card_space();
      } else if (downloading && (card_state.next % DOWNLOAD_SAVE_EVERY == 0 || skips)) {
        save_job();
      }
      publish_card();
    }

    // ---- The calendar's flights (calendar.h): read every CALENDAR_EVERY_MS, at once for a new address, and after a
    // failure again in CALENDAR_RETRY_FIRST_MS, twice as long each time it fails again, up to CALENDAR_EVERY_MS. Read
    // with the screen off too, so a flight that leaves meanwhile is followed when the screen comes on; not before the
    // clock is set, as the flights kept are those about now. The address is never logged: it reads the whole calendar.
    if (saved.calendar_url != calendar_for) {
      calendar_for = saved.calendar_url;
      calendar_due = millis();
      calendar_wait = 0;
      std::lock_guard<std::mutex> guard(lock_);
      shared_.calendar = Shared::Calendar{};
      shared_.calendar_rev++;
    }
    // A new airline changes which flights the calendar names: read it again now.
    if (saved.calendar_airline != calendar_airline_for) {
      calendar_airline_for = saved.calendar_airline;
      calendar_due = millis();
      calendar_wait = 0;
    }
    if (!calendar_for.empty() && connected && !updating && unix_now() && (int32_t) (millis() - calendar_due) >= 0) {
      schedule::Zone home;
      schedule::parse(saved.timezone, home);
      calendar::Reader reader(unix_now(), home, calendar_airline_for, true);  // every event too, for its view
      const uint32_t began = millis();
      const http::Result r = http::get_stream(
          calendar::fetch_url(calendar_for), [&](const char *data, size_t size) { reader.feed(data, size); },
          calendar::MOST_BYTES, agent_, "text/calendar");
      std::vector<calendar::Leg> legs = reader.finish();
      std::string error;
      if (r.status != 200) error = r.error.empty() ? "HTTP " + std::to_string(r.status) : r.error;
      else if (!reader.calendar()) error = "not a calendar (iCal)";
      if (error.empty()) {
        calendar_wait = 0;
        calendar_due = millis() + CALENDAR_EVERY_MS;
        ESP_LOGI(TAG, "Calendar: %u events, %u about now, %u flights, read in %u ms", (unsigned) reader.events(),
                 (unsigned) reader.entries().size(), (unsigned) legs.size(), (unsigned) (millis() - began));
      } else {
        calendar_wait = std::min(CALENDAR_EVERY_MS, calendar_wait ? calendar_wait * 2 : CALENDAR_RETRY_FIRST_MS);
        calendar_due = millis() + calendar_wait;
        ESP_LOGW(TAG, "Calendar: %s, again in %u s", error.c_str(), (unsigned) (calendar_wait / 1000));
      }
      std::lock_guard<std::mutex> guard(lock_);
      // A failed reading keeps the flights already read: a calendar out of reach a while is no reason to drop them.
      if (error.empty()) {
        shared_.calendar.legs = std::move(legs);
        shared_.calendar.entries = std::move(reader.entries());
        shared_.calendar.read_at = unix_now();
        shared_.calendar.events = reader.events();
      }
      shared_.calendar.error = error;
      shared_.calendar_rev++;
    }

    // ---- The aircraft followed: a new one looked for afresh; until it is found, each way of asking for it in turn and
    // then again a while later; once found, by its hex whenever the reports around it have not had it for a while.
    if (saved.follow != follow_for ||
        (!saved.follow_hex.empty() && saved.follow_hex != follow_hex_for && saved.follow_hex != follower.hex())) {
      follow_for = saved.follow;
      follow_hex_for = saved.follow_hex;
      follower.reset();
      follow_asks = follow::asks(saved.follow, saved.follow_hex);
      follow_next = 0;
      follow_due = millis();
      if (!follow_for.empty())
        ESP_LOGI(TAG, "Following %s: %u ways to ask", follow_for.c_str(), (unsigned) follow_asks.size());
      route_for.clear();
      route_due = millis();
      {
        std::lock_guard<std::mutex> guard(lock_);
        shared_.route = follow::Route{};
      }
      publish_follower();
    }
    if (!follow_for.empty() && online && connected && !was_offline &&
        (int32_t) (millis() - follow_due) >= 0) {
      const bool looking = !follower.known();
      const uint32_t at = millis();
      if (!looking && follower.age_ms(at) < follow::HEX_EVERY_MS) {
        // The reports around it have it: nothing to ask.
        follow_due = at + follow::HEX_EVERY_MS - follower.age_ms(at);
      } else if (looking && follow_asks.empty()) {
        follow_due = at + follow::LOOK_EVERY_MS;
      } else {
        const follow::Ask ask = looking ? follow_asks[follow_next] : follow::Ask{follow::BY_HEX, follower.hex()};
        Feed exchange = ADSB_LOL;
        bool free = false;
        for (const Feed f : follow::lookup_feeds(saved.feed)) {
          const providers::State &st = providers.state(f);
          if (!st.blocked || !providers::before(at, st.until)) {
            exchange = f;
            free = true;
            break;
          }
        }
        if (!free) {
          follow_due = at + 5000;  // both exchanges are waiting: soon again
        } else {
          space_out();
          ui::worker_phase = ui::FEED_FETCH;
          const http::Result r = http::get(follow::url(exchange, ask), body, MOST_FEED_BYTES, agent_,
                                           "application/json");
          ui::worker_phase = ui::IDLE;
          exchange_at = millis() | 1;
          std::vector<feed::Flight> flights;
          std::string error = r.error;
          JsonDocument doc;
          const bool ok = r.status == 200 &&
                          feed::parse(reinterpret_cast<const char *>(body.data), body.size, doc, flights, error, 16);
          body.clear();
          if (!ok) {
            providers.failed(exchange, millis(), providers::Answer{r.status, r.retry_after_s, r.rate_reset_s,
                                                                   r.rate_limit, error});
            ESP_LOGW(TAG, "Following %s: %s did not answer (%s)", follow_for.c_str(), feed::credit(exchange),
                     error.c_str());
            follow_due = millis() + 5000;
          } else {
            const feed::Flight *found = follow::pick(flights);
            if (found && (looking || found->hex == follower.hex())) {
              if (looking) ESP_LOGI(TAG, "Following %s: found as %s", follow_for.c_str(), found->hex.c_str());
              follower.seen(*found, millis());
              publish_follower();
            }
            if (looking && !found && ++follow_next >= follow_asks.size()) {
              follow_next = 0;
              follow_due = millis() + follow::LOOK_EVERY_MS;
              ESP_LOGI(TAG, "Following %s: not up now, asked again in %u s", follow_for.c_str(),
                       (unsigned) (follow::LOOK_EVERY_MS / 1000));
            } else if (!looking || found) {
              follow_due = millis() + follow::HEX_EVERY_MS;
            }
          }
          std::lock_guard<std::mutex> guard(lock_);
          shared_.providers = providers;
        }
      }
    }

    // ---- The radio's page: the aircraft an exchange lists within reach of the place, to set against those the radio
    // hears (hearing.h). Every 30 s, only while the page is open, with the same waits as every other ask of them.
    if (wants_near && online && connected && !was_offline && (int32_t) (millis() - near_due) >= 0) {
      const uint32_t at = millis();
      Feed exchange = ADSB_LOL;
      bool free = false;
      for (const Feed f : follow::lookup_feeds(saved.feed)) {
        const providers::State &st = providers.state(f);
        if (!st.blocked || !providers::before(at, st.until)) {
          exchange = f;
          free = true;
          break;
        }
      }
      if (!free) {
        near_due = at + 5000;  // both exchanges are waiting: soon again
      } else {
        space_out();
        ui::worker_phase = ui::FEED_FETCH;
        const http::Result r = http::get(feed::url(exchange, saved.lat, saved.lon, hearing::REACH_NM), body,
                                         MOST_FEED_BYTES, agent_, "application/json");
        ui::worker_phase = ui::IDLE;
        exchange_at = millis() | 1;
        std::vector<feed::Flight> flights;
        std::string error = r.error;
        JsonDocument doc;
        const bool ok =
            r.status == 200 && feed::parse(reinterpret_cast<const char *>(body.data), body.size, doc, flights, error);
        body.clear();
        near_due = millis() + hearing::ASK_EVERY_MS;
        if (!ok) {
          providers.failed(exchange, millis(), providers::Answer{r.status, r.retry_after_s, r.rate_reset_s,
                                                                 r.rate_limit, error});
          ESP_LOGW(TAG, "The radio's page: %s did not answer (%s)", feed::credit(exchange), error.c_str());
        } else {
          std::vector<hearing::Online> near;
          for (const feed::Flight &f : flights) {
            const uint32_t address = hearing::address_of(f.hex);
            if (!address || f.on_ground) continue;
            const float nm = (float) (geo::meters_between(saved.lat, saved.lon, f.lat, f.lon) / 1852.0);
            if (nm <= hearing::REACH_NM) near.push_back({address, nm});
          }
          std::lock_guard<std::mutex> guard(lock_);
          shared_.online_near = std::move(near);
          shared_.online_at = millis() | 1;
        }
        std::lock_guard<std::mutex> guard(lock_);
        shared_.providers = providers;
      }
    }

    // ---- Its route: asked once for each callsign it flies under, once it is found; again ten minutes after a failure.
    if (follower.known() && !follower.last().callsign.empty() && follower.last().callsign != route_for && online &&
        connected && !was_offline && (int32_t) (millis() - route_due) >= 0) {
      const feed::Flight &last = follower.last();
      follow::Route route;
      if (route_of({last.callsign, last.lat, last.lon, last.has_heading, last.heading}, route)) {
        route_for = last.callsign;
        std::lock_guard<std::mutex> guard(lock_);
        shared_.route = route;
        shared_.follower_rev++;
      } else {
        route_due = millis() + 10 * 60 * 1000;
      }
    }
    if (follow_for.empty() && !route_for.empty()) {
      route_for.clear();
      std::lock_guard<std::mutex> guard(lock_);
      shared_.route = follow::Route{};
    }
    // ---- The photo of the aircraft picked, for its card: the API asked (or its answer kept), then the image itself.
    if (photo_ask_rev != photo_done_rev && connected && !was_offline) {
      photo_done_rev = photo_ask_rev;
      std::shared_ptr<PhotoImage> image;
      if (!photo_ask.empty()) {
        const uint32_t now = millis();
        known_photos.erase(std::remove_if(known_photos.begin(), known_photos.end(),
                                          [&](const KnownPhoto &k) { return now - k.at > photos::ANSWER_KEPT_MS; }),
                           known_photos.end());
        photos::Photo photo;
        bool answered = false;
        for (const auto &k : known_photos)
          if (k.hex == photo_ask) {
            photo = k.photo;
            answered = true;
          }
        if (!answered) {
          body.clear();
          const http::Result r = http::get(photos::url_for(photo_ask), body, 16 * 1024, agent_, "application/json");
          JsonDocument doc;
          std::string error = r.error;
          answered = r.status == 200 &&
                     photos::read(reinterpret_cast<const char *>(body.data), body.size, doc, photo, error);
          body.clear();
          if (answered) {
            if (known_photos.size() >= MOST_KNOWN_PHOTOS) known_photos.erase(known_photos.begin());
            known_photos.push_back({photo_ask, photo, now});
          } else {
            ESP_LOGW(TAG, "Photo of %s: %s", photo_ask.c_str(), error.c_str());
          }
        }
        if (answered && photo.known) {
          // The image straight from the address given, decoded into memory, never kept on the card.
          const http::Result r = http::get(photo.src, body, photos::MOST_IMAGE_BYTES, agent_, "image/jpeg");
          std::string error = r.error;
          if (r.status == 200) {
            image = std::make_shared<PhotoImage>();
            image->hex = photo_ask;
            image->photo = photo;
            image->pixels = decode::picture(body.data, body.size, PHOTO_MOST_PX, PHOTO_MOST_PX, image->width,
                                            image->height, error);
            if (!image->pixels) image.reset();
          }
          body.clear();
          if (!image) ESP_LOGW(TAG, "Photo of %s: %s", photo_ask.c_str(), error.c_str());
        }
      }
      std::lock_guard<std::mutex> guard(lock_);
      // Still the aircraft asked for (another may have been picked meanwhile).
      if (shared_.photo_ask == photo_ask) {
        shared_.photo = std::move(image);
        shared_.photo_rev++;
      }
    }
    // ---- The route of the aircraft picked on the glass, for its card: asked once.
    if (picked_ask_rev != picked_done_rev && connected && !was_offline) {
      picked_done_rev = picked_ask_rev;
      follow::Route route;
      if (!picked_ask.callsign.empty() && route_of(picked_ask, route)) {
        std::lock_guard<std::mutex> guard(lock_);
        shared_.picked_route = route;
        shared_.picked_route_rev++;
      }
    }

    const uint32_t now = millis();
    if (!polling || !settings.located || plan.view.width == 0) {
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }

    // ---- The aircraft, every refresh_s (an exchange's every sleep_refresh_s with the screen off, asleep.h), or at once
    // for a new place or range and for the screen on again, from the first exchange free
    // (providers.h): the preferred one, or while it waits the next in the list.
    providers.set_order(settings.feed, settings.fallback, !settings.receiver_url.empty(), radio_fitted);
    // The aircraft followed, wherever a report has it: seen again, by its hex.
    auto see_followed = [&](const std::vector<feed::Flight> &flights) {
      if (!follower.known()) return;
      for (const auto &f : flights)
        if (f.hex == follower.hex()) {
          follower.seen(f, millis());
          publish_follower();
          return;
        }
    };
    // Every aircraft of a report around the place, before the ones not shown are let go: what the Skyscope has seen in its
    // range (sightings.h), and the alerts that raises. A report around an aircraft followed is none of the Skyscope's own.
    auto sight = [&](const std::vector<feed::Flight> &flights, bool elsewhere) {
      const int64_t unix_s = unix_now();
      if (elsewhere || !unix_s) {
        std::lock_guard<std::mutex> guard(lock_);
        shared_.alerting = 0;  // none of the Skyscope's own in range is known
        return;
      }
      const time_t t = (time_t) unix_s;
      struct tm local {};
      localtime_r(&t, &local);
      const uint32_t date = (uint32_t) ((local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday);
      std::vector<sightings::Alert> alerts;
      {
        std::lock_guard<std::mutex> guard(lock_);
        shared_.book.see(flights, saved, unix_s, date, local.tm_hour, alerts, ended);
        shared_.book_rev++;
#ifdef SKYSCOPE_TEST_API
        if (shared_.book_aside) ended.clear();  // a test's day: never in the card's log
#endif
        shared_.alerting = shared_.book.alerting();
        shared_.alerting_at = millis();
        for (auto &a : alerts) {
          ESP_LOGI(TAG, "Alert: %s", a.text.c_str());
          if (shared_.alerts.size() < 16) shared_.alerts.push_back(std::move(a));
        }
      }
    };
    const int radius_nm = std::max(1, (int) std::ceil(plan.view.reach_meters() / geo::NM * 1.05));
    char place[64];
    std::snprintf(place, sizeof(place), "%.4f,%.4f,%d,%d,%d,", settings.lat, settings.lon, radius_nm,
                  (int) settings.feed, (int) settings.fallback);
    const std::string key = place + settings.receiver_url;
    if (key != feed_key || (was_screen_off && !screen_off)) {
      feed_key = key;
      feed_due = now;
    }
    was_screen_off = screen_off;
    if (settings.receiver_url != receiver_url) {
      // A corrected address is asked at once, not after the wait the old one earned.
      receiver_url = settings.receiver_url;
      providers.forget(RECEIVER);
    }
    if ((int32_t) (now - feed_due) >= 0) {
      Feed source;
      uint32_t wait = 0;
      if (!providers.choose(now, source, wait)) {
        // Every exchange it may ask is waiting: until the first is free.
        feed_due = now + wait;
      } else if (source == RADIO) {
        // The Skyscope's own radio: the aircraft it heard, straight from memory.
        std::vector<feed::Flight> flights;
        providers::Answer answer;
        bool ok = false;
#ifdef USE_SKYSCOPE_RADIO
        if (radio_) {
          radio_->set_reference(settings.lat, settings.lon);
          ok = radio_->streaming();
          if (ok) flights = radio_->flights(millis());
          else answer.error = radio_->state();
        }
#endif
        if (!ok && answer.error.empty()) answer.error = "no radio";
        const uint32_t done = millis();
        if (ok) {
          see_followed(flights);
          sight(flights, false);
          overlay::keep_showable(flights, settings, plan.view, KEEP_EXTRA);
          const uint32_t every = providers.succeeded(RADIO, done, RADIO_EVERY_MS, answer);
          feed_due = done + every;
          std::lock_guard<std::mutex> guard(lock_);
          shared_.flights = std::move(flights);
          shared_.flights_rev++;
          shared_.feed_at = done;
          shared_.feed_every_ms = every;
          shared_.feed_source = RADIO;
          shared_.feed_simulated = false;
#ifdef USE_SKYSCOPE_RADIO
          shared_.feed_simulated = radio_ && radio_->simulated();  // a test's made-up messages
#endif
        } else {
          // No stick, or one not yet listening: the next source at once, and the radio again in a few seconds.
          answer.retry_after_s = RADIO_RETRY_S;
          providers.failed(RADIO, done, answer);
          feed_due = done;
        }
      } else {
        // Following an aircraft: the aircraft around it, out to the view's farthest corner from it, as far as the exchanges
        // go.
        double ask_lat = settings.lat, ask_lon = settings.lon;
        int ask_nm = radius_nm;
        if (center.on && follower.known()) {
          const geo::Place p = follower.where(millis());
          ask_lat = p.lat;
          ask_lon = p.lon;
          ask_nm = follow::reach_nm(plan.view, p.lat, p.lon);
        }
        const std::string url = feed::url(source, ask_lat, ask_lon, ask_nm, settings.receiver_url);
        if (source != RECEIVER) space_out();
        const uint32_t asked = millis();
        ui::worker_phase = ui::FEED_FETCH;
        const http::Result r = http::get(url, body, MOST_FEED_BYTES, agent_, "application/json");
        const uint32_t fetched = millis();
        if (source != RECEIVER) exchange_at = fetched | 1;
        ui::worker_phase = ui::FEED_PARSE;
        std::vector<feed::Flight> flights;
        std::string error = r.error;
        bool ok = r.status == 200, simulated = false;
        if (ok) {
          JsonDocument doc;  // one aircraft at a time (feed.h): a kilobyte or two
          // As many aircraft as the largest piece of PSRAM holds, with as much again to spare for their words.
          const size_t room = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / sizeof(feed::Flight) / 2;
          ok = feed::parse(reinterpret_cast<const char *>(body.data), body.size, doc, flights, error, room, &simulated);
          if (ok && flights.size() == room)
            ESP_LOGW(TAG, "Only %u aircraft of the reply kept: no room for more", (unsigned) room);
          if (ok) see_followed(flights);
          if (ok) sight(flights, center.on && follower.known());
          if (ok) overlay::keep_showable(flights, settings, plan.view, KEEP_EXTRA);
        }
        const uint32_t done = millis();
        ui::worker_phase = ui::IDLE;
        providers::Answer answer{r.status, r.retry_after_s, r.rate_reset_s, r.rate_limit, error};
        if (ok) {
          const uint32_t every =
              providers.succeeded(source, done, asleep::refresh_s(settings, source, screen_off) * 1000, answer);
          feed_due = done + every;
          std::lock_guard<std::mutex> guard(lock_);
          shared_.flights = std::move(flights);
          shared_.flights_rev++;
          shared_.feed_at = done;
          shared_.feed_every_ms = every;
          shared_.feed_source = source;
          shared_.feed_simulated = simulated;  // made up, said so: a test's mock or the screenshots' sky
        } else {
          const uint32_t left = providers.failed(source, done, answer);
          const std::string limits = r.rate_limit.empty() ? "" : " (its limits: " + r.rate_limit + ")";
          ESP_LOGW(TAG, "%s: %s (HTTP %d), left alone for %u s%s", feed::credit(source),
                   providers.state(source).error.c_str(), r.status, (unsigned) (left / 1000), limits.c_str());
          // The next exchange in the list at once, if there is one free; else when the first one is.
          feed_due = done;
        }
        std::lock_guard<std::mutex> guard(lock_);
        shared_.fetch_ms = fetched - asked;
        shared_.parse_ms = done - fetched;
        shared_.reply_bytes = body.size;
        body.clear();
        if (body.room > 256 * 1024) body.release();  // a large reply's memory goes back
      }
      std::lock_guard<std::mutex> guard(lock_);
      shared_.providers = providers;
    }

    // ---- Visits over, to the card's log: a file a day, by the Skyscope's local date (sightings.h csv_line).
    if (!ended.empty()) {
      if (card_io::mounted()) {
        const bool metric = saved.metric;
        auto local = [](int64_t unix_s) {
          const time_t t = (time_t) unix_s;
          struct tm l {};
          localtime_r(&t, &l);
          char out[24];
          std::strftime(out, sizeof(out), "%Y-%m-%d %H:%M:%S", &l);
          return std::string(out);
        };
        const std::string folder = std::string(card::ROOT) + "/log";
        if (card_io::make_folder(folder)) {
          std::string file, text;
          for (const sightings::Visit &v : ended) {
            const std::string day = local(v.first).substr(0, 10);
            const std::string path = folder + "/" + day + ".csv";
            if (path != file) {
              if (!file.empty() && !card_io::append_text(file, text)) ESP_LOGW(TAG, "The log could not be written");
              file = path;
              text.clear();
              struct stat st {};
              if (::stat(path.c_str(), &st) != 0) text = sightings::csv_header(metric);
            }
            text += sightings::csv_line(v, metric, local);
          }
          if (!file.empty() && !card_io::append_text(file, text)) ESP_LOGW(TAG, "The log could not be written");
        }
      }
      ended.clear();
    }

    // With the screen off, the aircraft alone: no airspace, map or radar until it is on again.
    if (!online) {
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }

    // ---- The airspace and runways (airspace.h), once for each place and range while they are shown.
    if (settings.airspace && settings.range_nm <= airspace::MOST_RANGE_NM) {
      const airspace::Ask ask = airspace::ask(plan.view, settings.range_nm);
      const std::string key = ask.airspace + ask.runways;
      // The place and range of the last start's: the airspace kept for it, at once, with no request.
      if (key != airspace_asked && kept_airspace && key == kept_airspace_key) {
        airspace_asked = key;
        airspace_shown = kept_airspace;
        airspace_shown_at = now;
        airspace_unix = kept_airspace_unix;
        airspace_fetched = false;
        std::lock_guard<std::mutex> guard(lock_);
        shared_.airspace = kept_airspace;
        shared_.airspace_rev++;
        shared_.airspace_error.clear();
        shared_.airspace_retry_at = 0;
        shared_.airspace_kept = true;
      }
      // One kept too long is asked again, still shown meanwhile.
      const uint32_t unix_s = unix_now();
      const bool stale = key == airspace_asked && !airspace_fetched && unix_s &&
                         (!airspace_unix || unix_s - airspace_unix > airspace::KEPT_DAYS * 86400);
      // Kept for the next start once it has been shown a while: a new one, with its time known. The first after a
      // start often comes before the clock is set; it takes the clock's time once it is (a minute or so out).
      if (airspace_fetched && !airspace_unix) airspace_unix = unix_s;
      if (key == airspace_asked && airspace_fetched && airspace_unix &&
          (key != kept_airspace_key || airspace_unix != kept_airspace_unix) &&
          now - airspace_shown_at >= AIRSPACE_KEEP_AFTER_MS) {
        const std::vector<uint8_t> bytes = airspace::pack(*airspace_shown, key, airspace_unix);
        // Tried once, kept or not (too large), until the next.
        kept_airspace_key = key;
        kept_airspace_unix = airspace_unix;
        kept_airspace.reset();
        if (bytes.size() <= airspace::MOST_KEPT_BYTES && keep_airspace(bytes)) {
          kept_airspace = airspace_shown;
          ESP_LOGI(TAG, "Airspace kept for the next start: %u bytes", (unsigned) bytes.size());
        }
      }
      if ((key != airspace_asked || stale) && (int32_t) (now - airspace_due) >= 0) {
        // Asking again for the airspace shown: a failure leaves it shown, with no error.
        const bool refresh = key == airspace_asked;
        auto map = std::make_shared<airspace::Map>();
        std::vector<uint32_t> airports;
        std::string error;
        uint32_t bytes = 0;
        JsonDocument doc;  // one feature's attributes at a time
        ui::worker_phase = ui::AIRSPACE;
        http::Result r = http::get(ask.airspace, body, airspace::MOST_REPLY_BYTES, agent_, "application/json");
        const char *text = reinterpret_cast<const char *>(body.data);
        bool ok = r.status == 200 && airspace::read_airspace(text, body.size, doc, *map, airports, error);
        bytes += body.size;
        if (ok && !ask.runways.empty()) {
          body.clear();
          r = http::get(ask.runways, body, airspace::MOST_REPLY_BYTES, agent_, "application/json");
          text = reinterpret_cast<const char *>(body.data);
          ok = r.status == 200 && airspace::read_runways(text, body.size, doc, airports, *map, error);
          bytes += body.size;
        }
        if (r.status != 200) error = r.error;
        ui::worker_phase = ui::IDLE;
        body.clear();
        if (body.room > 256 * 1024) body.release();
        if (ok) {
          airspace_asked = key;
          airspace_shown = map;
          airspace_shown_at = millis();
          airspace_unix = unix_now();
          airspace_fetched = true;
          airspace_wait = 0;
          ESP_LOGI(TAG, "Airspace: %u areas (%u points), %u runways, %u bytes%s", (unsigned) map->areas.size(),
                   (unsigned) map->points.size(), (unsigned) map->runways.size(), (unsigned) bytes,
                   map->cut ? ", not all of it" : "");
        } else {
          airspace_wait = std::min(AIRSPACE_RETRY_MOST_MS, airspace_wait ? airspace_wait * 2 : AIRSPACE_RETRY_FIRST_MS);
          if (error == airspace::BUSY) airspace_wait = std::max(airspace_wait, AIRSPACE_BUSY_MS);
          airspace_wait = std::max<uint32_t>(airspace_wait, r.retry_after_s * 1000);
          airspace_due = millis() + airspace_wait;
          ESP_LOGW(TAG, "Airspace: %s (HTTP %d), again in %u s", error.c_str(), r.status,
                   (unsigned) (airspace_wait / 1000));
        }
        std::lock_guard<std::mutex> guard(lock_);
        if (ok) {
          shared_.airspace = std::move(map);
          shared_.airspace_rev++;
          shared_.airspace_kept = false;
        }
        if (!refresh) {
          shared_.airspace_error = ok ? std::string() : error;
          shared_.airspace_retry_at = ok ? 0 : airspace_due;
        }
        shared_.airspace_bytes = bytes;
      }
    }

    // Connections idle for half a minute are closed: each holds its TLS session's memory.
    http::close_idle((uint32_t) (esp_timer_get_time() / 1000), 30000);

    // A tile's bytes: from the cache, else the map card (one still good, or any it has while off a network), else its
    // server (kept on the card too, for as long as the server lets it be), and the card's old one if that fails.
    // `missing`: off a network and not on the card; `fetched_failed`: its server failed it.
    struct Got {
      Cached *tile = nullptr;
      std::string error;
      bool missing = false, fetched_failed = false;
    };
    auto obtain = [&](const tiles::Key &key) {
      Got g;
      g.tile = cache.find(key, millis());
      if (g.tile) ++tiles_from_cache;
      const uint32_t clock = unix_now();
      const bool on_card = card::cacheable(key) && card_io::mounted();
      bool stale = false;
      auto from_card = [&](bool any_age) {
        const int64_t from = esp_timer_get_time();
        card::Header h;
        if (!card_io::read(key, h, body)) return false;
        times.card.add(esp_timer_get_time() - from);
        if (any_age || card::fresh(h, clock)) {
          g.tile = cache.keep(key, h.empty ? nullptr : body.data, h.empty ? 0 : body.size, millis());
          if (g.tile) ++card_state.read;
        } else {
          stale = true;
        }
        body.clear();
        return g.tile != nullptr;
      };
      if (!g.tile && on_card) from_card(!connected);
      if (!g.tile && !connected) {
        g.missing = true;
      } else if (!g.tile) {
        ui::worker_phase = ui::TILE_FETCH;
        const int64_t from = esp_timer_get_time();
        const http::Result r = http::get(tiles::url(settings, key), body, MOST_TILE_BYTES, agent_,
                                         "image/png,image/jpeg");
        ui::worker_phase = ui::IDLE;
        const bool empty = r.status == 404 || r.status == 204;
        if (r.status == 200) {
          times.fetch.add(esp_timer_get_time() - from);
          ++tiles_fetched;
          tile_bytes_fetched += body.size;
          g.tile = cache.keep(key, body.data, body.size, millis());
        }
        // No tile there (outside a chart's country): remembered as empty, drawn as the ground.
        else if (empty) g.tile = cache.keep(key, nullptr, 0, millis());
        else g.error = r.error;
        const uint32_t lifetime = card::lifetime_s(key.style, r.max_age_s);
        if (g.tile && on_card && card_room && lifetime) {
          if (card_io::write(key, card::header_for(clock, lifetime, empty), empty ? nullptr : body.data,
                             empty ? 0 : body.size)) {
            ++card_state.written;
            if (++card_writes % CARD_SPACE_EVERY == 0) card_space();
          } else {
            ++card_state.failed;
          }
        }
        body.clear();
        if (!g.tile && stale) from_card(true);
        g.fetched_failed = !g.tile;
      }
      return g;
    };
    // A tile's bytes painted into `frame` where `p` puts it; false (with `error`) for bytes that cannot be read, which
    // are not kept, so the next try fetches them again.
    auto paint_tile = [&](Cached *tile, const tiles::Plan &p, const tiles::Key &key, uint16_t *frame,
                          std::string &error) {
      const geo::TileOrigin at = geo::tile_origin(p.view, key.z, key.x, key.y);
      decode::Times t;
      ui::worker_phase = ui::TILE_DECODE;
      const bool drawn = decode::draw(tile->data, tile->size, frame, width, height, at, tiles::filter_of(settings),
                                      error, &t);
      ui::worker_phase = ui::IDLE;
      if (drawn) {
        (t.png ? times.png : times.jpeg).add(t.decode_us);
        if (!t.direct) times.lay.add(t.lay_us);
      } else {
        cache.forget(key);
      }
      return drawn;
    };
    auto ground = [&]() {
      const uint32_t g = colors::palette(settings.theme == LIGHT).ground;
      return tiles::rgb565(g >> 16 & 0xFF, g >> 8 & 0xFF, g & 0xFF);
    };

    // ---- The test API's benchmark of the tile decoder (POST /api/bench), once the map shown is whole: its tiles
    // drawn again into a frame of its own, each way decode::Options has, from the old way up to all of them, each
    // tile `bench_runs` times after one to warm up (a filter's table built, a decoder's state made), its median kept.
    // The aircraft are not asked for meanwhile; between two tiles the other tasks run.
    if (bench_rev != bench_seen && pending.empty() && painting_rev == plan_rev) {
      bench_seen = bench_rev;
      {
        std::lock_guard<std::mutex> guard(lock_);
        shared_.bench_busy = true;
      }
      JsonDocument doc;
      JsonObject out = doc.to<JsonObject>();
      out["map"] = MAP_STYLES[settings.map];
      out["theme"] = settings.theme == LIGHT ? "light" : "dark";
      out["zoom"] = plan.view.zoom;
      out["tile_zoom"] = plan.tile_z;
      out["runs"] = bench_runs;
#if defined(ARDUINO_ARCH_ESP32) && __has_include("dsps_fft2r_platform.h")
      out["jpeg_simd"] = true;
#else
      out["jpeg_simd"] = false;
#endif
      // The tiles' bytes, copied to PSRAM so a cache dropping them meanwhile changes nothing; with no room for one, the
      // benchmark is told so rather than the Skyscope running out.
      struct Sample {
        tiles::Key key;
        uint8_t *data;
        size_t size;
        bool png;
      };
      std::vector<Sample> samples;
      bool short_of_room = false;
      for (const tiles::Key &key : plan.keys) {
        Got got = obtain(key);
        if (!got.tile || !got.tile->size) continue;
        const size_t size = got.tile->size;
        const bool png = tiles::format_of(got.tile->data, size) == tiles::PNG;
        auto *data = static_cast<uint8_t *>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!data) {
          short_of_room = true;
          break;
        }
        std::memcpy(data, got.tile->data, size);
        samples.push_back({key, data, size, png});
      }
      int pngs = 0;
      for (const auto &s : samples) pngs += s.png;
      out["tiles"] = samples.size();
      out["png_tiles"] = pngs;
      out["jpeg_tiles"] = (int) samples.size() - pngs;
      out["state_bytes_png"] = decode::state_bytes(true);
      out["state_bytes_jpeg"] = decode::state_bytes(false);
      const size_t bytes = (size_t) width * height * 2;
      auto *frame = static_cast<uint16_t *>(cache.room(bytes));
      if (!frame || short_of_room || samples.empty()) {
        out["error"] = !frame ? "no memory for a frame" : short_of_room ? "no memory for the tiles" : "no tiles";
      } else {
        std::fill(frame, frame + width * height, ground());
        struct Way {
          const char *name;
          decode::Options options;
        };
        const Way ways[] = {
            {"before (0.9.0)", {false, false, false, false, false, false}},
            {"+ filter table", {false, true, false, false, false, false}},
            {"+ PNGdec", {true, true, false, false, false, false}},
            {"+ opaque laying", {true, true, false, true, false, false}},
            {"+ lean", {true, true, true, true, false, false}},
            {"+ JPEG direct (now)", {true, true, true, true, true, false}},
            {"+ state in internal RAM", {true, true, true, true, true, true}},
        };
        const tiles::Filter filter = tiles::filter_of(settings);
        JsonArray rows = out["ways"].to<JsonArray>();
        for (const Way &way : ways) {
          if (way.options.internal) {
            // Only with room to spare: internal RAM has run out before.
            const size_t want = decode::state_bytes(true) + decode::state_bytes(false) + 48 * 1024;
            if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < want) {
              JsonObject row = rows.add<JsonObject>();
              row["way"] = way.name;
              row["skipped"] = "not enough internal RAM";
              continue;
            }
          }
          double png_ms = 0, jpeg_ms = 0, lay_ms = 0;
          bool failed = false;
          for (const Sample &s : samples) {
            const geo::TileOrigin at = geo::tile_origin(plan.view, s.key.z, s.key.x, s.key.y);
            std::vector<int64_t> decodes, lays;
            for (int run = 0; run <= bench_runs; ++run) {
              decode::Times t;
              std::string error;
              if (!decode::draw(s.data, s.size, frame, width, height, at, filter, error, &t, way.options)) {
                failed = true;
                break;
              }
              if (run) {
                decodes.push_back(t.decode_us);
                lays.push_back(t.lay_us);
              }
              vTaskDelay(1);
            }
            if (failed) break;
            auto median = [](std::vector<int64_t> &v) {
              std::sort(v.begin(), v.end());
              return v.empty() ? 0.0 : v[v.size() / 2] / 1000.0;
            };
            (s.png ? png_ms : jpeg_ms) += median(decodes);
            lay_ms += median(lays);
          }
          if (way.options.internal) decode::release_internal();
          JsonObject row = rows.add<JsonObject>();
          row["way"] = way.name;
          if (failed) {
            row["error"] = "a tile could not be drawn";
            continue;
          }
          // The whole map's tiles, each counted once: decoding (PNG, JPEG), laying, and all of it.
          row["png_ms"] = std::round(png_ms * 10) / 10;
          row["jpeg_ms"] = std::round(jpeg_ms * 10) / 10;
          row["lay_ms"] = std::round(lay_ms * 10) / 10;
          row["map_ms"] = std::round((png_ms + jpeg_ms + lay_ms) * 10) / 10;
        }
      }
      if (frame) heap_caps_free(frame);
      for (const Sample &s : samples) heap_caps_free(s.data);
      std::string text;
      serializeJson(doc, text);
      std::lock_guard<std::mutex> guard(lock_);
      shared_.bench_busy = false;
      shared_.bench_result = std::move(text);
    }

    // ---- The map, one tile a turn, so the aircraft keep coming while it fills.
    if (painting_rev != plan_rev) {
      painting_rev = plan_rev;
      // The frame just drawn is kept if it is whole; the frame wanted, if it is the one kept, comes back at once, with
      // no tile decoded (a map swiped away and back, a preview dropped). Frames older than the tiles kept are not.
      const std::string wanted = tiles::frame_key(settings, plan);
      // A frame with the radar on it is not kept: its scan goes old.
      const bool whole = !painting_key.empty() && pending.empty() && !gave_up && !radar_drawn;
      radar_drawn = false;
      radar_shown = 0;
      const uint32_t at = millis();
      bool again = false, from_ahead = false;
      {
        std::lock_guard<std::mutex> frame(frame_lock_);
        if (!kept_frame_ && whole)
          kept_frame_ = static_cast<uint16_t *>(cache.room(frame_bytes_));
        const bool ahead_ready = ahead_frame && !wanted.empty() && wanted == ahead_key &&
                                 std::find(ahead_done.begin(), ahead_done.end(), 1) != ahead_done.end();
        if (kept_frame_ && !wanted.empty() && wanted == kept_key && at - kept_at < TILE_TTL_MS) {
          std::swap(base_frame_, kept_frame_);
          kept_key = whole ? painting_key : "";
          kept_at = at;
          again = true;
        } else if (ahead_ready) {
          // The step drawn ahead: in at once, the frame before it kept as ever, the frame ahead free for the next.
          if (kept_frame_ && whole) {
            std::swap(base_frame_, kept_frame_);
            kept_key = painting_key;
            kept_at = at;
          }
          std::swap(base_frame_, ahead_frame);
          from_ahead = true;
        } else {
          if (kept_frame_ && whole) {
            std::swap(base_frame_, kept_frame_);
            kept_key = painting_key;
            kept_at = at;
          }
          // The ground where no tile is (yet): black in the dark appearance, a pale gray in the light one.
          std::fill(base_frame_, base_frame_ + width * height, ground());
        }
      }
      painting_key = wanted;
      gave_up = false;
      pending.clear();
      int ready = 0;
      if (from_ahead) {
        // Only the tiles the frame ahead did not get are left to draw.
        for (size_t i = 0; i < plan.keys.size(); ++i) {
          if (i < ahead_done.size() && ahead_done[i] == 1) ++ready;
          else pending.push_back({i});
        }
        ++times.frames_ahead;
        ahead_key.clear();
        ahead_done.clear();
      } else if (!again) {
        for (size_t i = 0; i < plan.keys.size(); ++i) pending.push_back({i});
      } else {
        ++frames_again;
      }
      frame_began_us = esp_timer_get_time();
      frame_drawn = 0;
      times.frame_from = again ? "kept" : from_ahead ? (pending.empty() ? "ahead" : "ahead, part") : "tiles";
      if (pending.empty()) {
        times.frame_ms = 0;
        times.frame_tiles = 0;
      }
      std::lock_guard<std::mutex> guard(lock_);
      shared_.frame_rev++;
      shared_.frame_plan_rev = plan_rev;
      shared_.tiles_done = again ? plan.keys.size() : ready;
      shared_.tile_times = times;
      shared_.tiles_total = plan.keys.size();
      shared_.tile_error.clear();
      shared_.card.missing = 0;
      shared_.frames_again = frames_again;
    }
    // The first tile due, nearest the middle first; one that failed waits its turn while the others load.
    auto due = std::find_if(pending.begin(), pending.end(),
                            [&](const Pending &p) { return (int32_t) (millis() - p.due) >= 0; });
    if (due != pending.end()) {
      Pending &job = *due;
      const tiles::Key key = plan.keys[job.index];
      Got got = obtain(key);
      Cached *tile = got.tile;
      std::string error = got.error;
      const bool missing = got.missing, fetched_failed = got.fetched_failed;
      bool drawn = tile && !tile->size;  // an empty square is done
      if (tile && tile->size) {
        std::lock_guard<std::mutex> frame(frame_lock_);
        drawn = paint_tile(tile, plan, key, base_frame_, error);
      }
      bool given_up = false;
      if (drawn) {
        pending.erase(due);
        ++frame_drawn;
      } else if (missing) {
        // Done as far as the card goes; the frame is not whole, so it is never kept as one.
        pending.erase(due);
        gave_up = true;
      } else {
        if (!fetched_failed) ++job.unreadable;
        ++job.failures;
        given_up = job.unreadable >= TILE_UNREADABLE_MOST;
        const uint32_t doubled = TILE_RETRY_FIRST_MS << std::min(job.failures - 1, 5);
        const uint32_t wait = std::min<uint32_t>(TILE_RETRY_MOST_MS, doubled);
        ESP_LOGW(TAG, "Tile %u/%u/%u%s: %s; %s", key.z, (unsigned) key.x, (unsigned) key.y, key.layer ? " (names)" : "",
                 error.c_str(), given_up ? "given up" : ("again in " + std::to_string(wait / 1000) + " s").c_str());
        if (given_up) {
          pending.erase(due);
          gave_up = true;
        }
        else job.due = millis() + wait;
      }
      std::lock_guard<std::mutex> guard(lock_);
      shared_.cached_tiles = cache.size();
      shared_.cache_bytes = cache.bytes();
      shared_.tiles_fetched = tiles_fetched;
      shared_.tiles_from_cache = tiles_from_cache;
      shared_.tile_bytes_fetched = tile_bytes_fetched;
      shared_.card.read = card_state.read;
      shared_.card.written = card_state.written;
      shared_.card.failed = card_state.failed;
      shared_.card.free = card_state.free;
      shared_.card.mounted = card_io::mounted();
      // The frame whole (or as whole as it gets): how long it took, from its plan to its last tile.
      if (pending.empty()) {
        times.frame_ms = (uint32_t) ((esp_timer_get_time() - frame_began_us) / 1000);
        times.frame_tiles = frame_drawn;
        if (std::strcmp(times.frame_from, "tiles") == 0) times.frames.add(esp_timer_get_time() - frame_began_us);
      }
      shared_.tile_times = times;
      if (shared_.frame_plan_rev == plan_rev) {
        if (missing) shared_.card.missing++;
        if (drawn || missing) shared_.tiles_done++;
        if (!drawn && !missing) shared_.tile_error = error.empty() ? std::string("tile server") : error;
        else if (pending.empty() || std::none_of(pending.begin(), pending.end(),
                                                 [](const Pending &p) { return p.failures; }))
          shared_.tile_error.clear();
        shared_.frame_rev++;
      }
      continue;
    }

    // ---- The radar over the map (radar.h), once the map is whole: each scan drawn over a copy of the map kept
    // without it, so the map is never drawn again for it.
    const bool radar_wanted = settings.radar_overlay && !plan.keys.empty();
    if (radar_wanted && (int32_t) (millis() - radar_check_due) >= 0) {
      body.clear();
      const http::Result r = http::get(radar::LATEST_URL, body, 4096, agent_, "application/json");
      JsonDocument doc;
      const uint32_t latest =
          r.status == 200 ? radar::read_latest(reinterpret_cast<const char *>(body.data), body.size, doc) : 0;
      body.clear();
      if (latest) radar_latest = latest;
      else ESP_LOGW(TAG, "Radar: no latest scan (%s)", r.error.empty() ? "unreadable" : r.error.c_str());
      radar_check_due = millis() + (latest ? radar::CHECK_MS : 60000);
    }
    if (pending.empty() && radar_wanted && radar_latest) {
      const size_t bytes = (size_t) width * height * 2;
      if (clean_key != painting_key || !clean_frame_) {
        if (!clean_frame_)
          clean_frame_ = static_cast<uint16_t *>(cache.room(frame_bytes_));
        if (clean_frame_) {
          std::lock_guard<std::mutex> frame(frame_lock_);
          std::memcpy(clean_frame_, base_frame_, bytes);
          clean_key = painting_key;
        }
        overlays.clear();  // of another map
      }
      const std::vector<uint32_t> frames = radar::frames(radar_latest, settings.radar_loop);
      // The loop switched on or off: on at once, from its first scan; off, what its scans changed goes.
      if (settings.radar_loop != radar_looping) {
        radar_looping = settings.radar_loop;
        radar_step_due = millis();
        radar_index = frames.size() - 1;
        if (!radar_looping) std::vector<radar::Overlay>().swap(overlays);
      }
      if (clean_frame_ && !frames.empty() && (int32_t) (millis() - radar_step_due) >= 0) {
        // The loop's next scan, or the latest alone.
        radar_index = settings.radar_loop ? (radar_index + 1) % frames.size() : frames.size() - 1;
        const uint32_t scan = frames[radar_index];
        // Scans gone out of the hour are forgotten.
        overlays.erase(std::remove_if(overlays.begin(), overlays.end(), [&](const radar::Overlay &o) {
                         return std::find(frames.begin(), frames.end(), o.scan) == frames.end();
                       }),
                       overlays.end());
        auto known = std::find_if(overlays.begin(), overlays.end(),
                                  [&](const radar::Overlay &o) { return o.scan == scan; });
        if (known != overlays.end() && (scan != radar_shown || !radar_drawn)) {
          // A scan drawn before: what it changed, put back over the map.
          {
            std::lock_guard<std::mutex> frame(frame_lock_);
            std::memcpy(base_frame_, clean_frame_, bytes);
            radar::apply(*known, base_frame_);
          }
          radar_shown = scan;
          radar_drawn = true;
          std::lock_guard<std::mutex> guard(lock_);
          shared_.frame_rev++;
          shared_.radar_scan = scan;
        } else if (scan != radar_shown || !radar_drawn) {
          const std::vector<tiles::Key> keys = radar::keys(plan, scan);
          // Its tiles first (fetched once: the cache keeps them), then all of them at once over the map.
          for (const tiles::Key &key : keys) {
            if (cache.find(key, millis())) {
              ++tiles_from_cache;
              continue;
            }
            body.clear();
            ui::worker_phase = ui::TILE_FETCH;
            const http::Result r = http::get(radar::tile_url(key), body, MOST_TILE_BYTES, agent_, "image/png");
            ui::worker_phase = ui::IDLE;
            if (r.status == 200) {
              ++tiles_fetched;
              tile_bytes_fetched += body.size;
              cache.keep(key, body.data, body.size, millis());
            } else if (r.status == 404 || r.status == 204) {
              cache.keep(key, nullptr, 0, millis());
            }
            body.clear();
          }
          {
            std::lock_guard<std::mutex> frame(frame_lock_);
            std::memcpy(base_frame_, clean_frame_, bytes);
            ui::worker_phase = ui::TILE_DECODE;
            for (const tiles::Key &key : keys) {
              Cached *tile = cache.find(key, millis());
              std::string error;
              if (tile && tile->size)
                decode::draw(tile->data, tile->size, base_frame_, width, height,
                             geo::tile_origin(plan.view, key.z, key.x, key.y), radar::filter(), error);
            }
            ui::worker_phase = ui::IDLE;
            // What it changed, kept for the loop's next time around while the loop's scans together fit.
            if (settings.radar_loop) {
              size_t used = 0;
              for (const radar::Overlay &o : overlays) used += o.pixels.size();
              radar::Overlay o;
              // Each more than 4 KB from the start, so they are PSRAM's: allocations of 4 KB or less are internal
              // RAM's (__init__.py), and twelve scans' runs took 140 KB of it.
              o.starts.reserve(radar::RESERVE_RUNS);
              o.lengths.reserve(radar::RESERVE_RUNS);
              o.pixels.reserve(radar::RESERVE_PIXELS);
              if (used < radar::MOST_OVERLAY_PIXELS &&
                  radar::difference(base_frame_, clean_frame_, (size_t) width * height,
                                    radar::MOST_OVERLAY_PIXELS - used, o)) {
                o.scan = scan;
                overlays.push_back(std::move(o));
              }
            }
          }
          radar_shown = scan;
          radar_drawn = true;
          std::lock_guard<std::mutex> guard(lock_);
          shared_.frame_rev++;
          shared_.radar_scan = scan;
          shared_.tiles_fetched = tiles_fetched;
          shared_.tiles_from_cache = tiles_from_cache;
          shared_.tile_bytes_fetched = tile_bytes_fetched;
          shared_.cache_bytes = cache.bytes();
          shared_.cached_tiles = cache.size();
        }
        const bool last = radar_index + 1 == frames.size();
        radar_step_due = millis() + (settings.radar_loop ? (last ? radar::LOOP_HOLD_MS : radar::LOOP_STEP_MS) : 30000);
      }
    } else if (pending.empty() && radar_drawn && clean_frame_ && clean_key == painting_key) {
      // Switched off: the map as it was, and no scan kept.
      std::vector<radar::Overlay>().swap(overlays);
      {
        std::lock_guard<std::mutex> frame(frame_lock_);
        std::memcpy(base_frame_, clean_frame_, (size_t) width * height * 2);
      }
      radar_drawn = false;
      radar_shown = 0;
      std::lock_guard<std::mutex> guard(lock_);
      shared_.frame_rev++;
      shared_.radar_scan = 0;
    }

    // ---- The next step's frame, drawn ahead (follow.h next_center): once the map shown is whole, a tile a turn, on
    // this core alone and with no lock on the glass's frame, so nothing the glass does waits for it. Only the one view
    // the aircraft is flying into, a minute or so ahead, so no tile is fetched that would not soon be looked at.
    if (pending.empty() && online && !ahead.keys.empty() && painting_rev == plan_rev) {
      if (ahead_fresh) {
        ahead_fresh = false;
        ahead_key = tiles::frame_key(settings, ahead);
        if (ahead_key == painting_key) ahead_key.clear();  // the frame shown already
        if (!ahead_key.empty() && !ahead_frame)
          ahead_frame = static_cast<uint16_t *>(cache.room(frame_bytes_));
        if (!ahead_frame) ahead_key.clear();
        if (!ahead_key.empty()) {
          std::fill(ahead_frame, ahead_frame + width * height, ground());
          ahead_done.assign(ahead.keys.size(), 0);
          ahead_next = 0;
        }
      }
      if (!ahead_key.empty() && ahead_next < ahead.keys.size()) {
        const size_t i = ahead_next++;
        const tiles::Key key = ahead.keys[i];
        Got got = obtain(key);
        std::string error = got.error;
        bool drawn = got.tile && !got.tile->size;
        if (got.tile && got.tile->size) drawn = paint_tile(got.tile, ahead, key, ahead_frame, error);
        ahead_done[i] = drawn ? 1 : 2;
        if (drawn) ++times.tiles_ahead;
        std::lock_guard<std::mutex> guard(lock_);
        shared_.tile_times = times;
        shared_.cached_tiles = cache.size();
        shared_.cache_bytes = cache.bytes();
        shared_.tiles_fetched = tiles_fetched;
        shared_.tiles_from_cache = tiles_from_cache;
        shared_.tile_bytes_fetched = tile_bytes_fetched;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}
}  // namespace esphome::skyscope
