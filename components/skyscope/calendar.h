#pragma once
// Flights from a calendar: a person (a pilot, or someone who wants to watch a pilot's day) puts flights in a calendar,
// gives the Skyscope its iCal address, and the Skyscope follows each one (follow.h) from a little before it is due to
// leave. Google Calendar ("Secret address in iCal format"), Apple's iCloud Calendar (a calendar shared as a public
// calendar, its webcal:// address) and Outlook (a published calendar) all give such an address, so one way serves them
// all, with no account, no sign-in and nothing for the Skyscope to keep but the address.
//
// A calendar can be large (Google's has every event the calendar ever had), so the Reader takes it a piece at a time as
// it comes and keeps only the events that name a flight and leave about now: nothing else of the calendar is kept, and
// nothing of a flight's event but its flight and its times. A flight is named in an event's title or place: an airline's
// flight number ("UA 1234", "UA1234 SFO-ORD", "DH DL123"), an airline's callsign (UAL1234), or anything at all in
// brackets ("[SKW5123]", "[N12345]"), for a flight that flies under another callsign than its number (a regional
// airline's, or BA's letters) or an airline the Skyscope does not know.
//
// Times come three ways: in UTC ("...Z"), in a zone the calendar describes itself (TZID=, with its VTIMEZONE: iCloud's
// and Outlook's), or floating, in no zone, which is taken as the Skyscope's own (settings.h timezone). Nothing here
// fetches or keeps the time, so the tests run on a PC.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "follow.h"
#include "schedule.h"

namespace sky::calendar {

// ---- The calendar of days, from 1970 on, as a calendar's times need it (Howard Hinnant's days_from_civil).
inline int64_t days_from_civil(int64_t y, int m, int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}
inline void civil_from_days(int64_t z, int &y, int &m, int &d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int64_t doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  d = (int) (doy - (153 * mp + 2) / 5 + 1);
  m = (int) (mp < 10 ? mp + 3 : mp - 9);
  y = (int) (yoe + era * 400 + (m <= 2));
}
inline int64_t floor_div(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }
// The day of the week of a day from 1970, 0 for Sunday (1 January 1970 was a Thursday).
inline int weekday(int64_t days) { return (int) ((days % 7 + 11) % 7); }
inline int days_in_month(int y, int m) {
  static const int DAYS[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
  return m == 2 && leap ? 29 : DAYS[m - 1];
}
// The day of `month` that is the `week`th `wday` of it (1 to 4, 5 or -1 for the last), as a day from 1970.
inline int64_t nth_weekday(int y, int month, int week, int wday) {
  if (week < 0 || week >= 5) {
    const int64_t last = days_from_civil(y, month, days_in_month(y, month));
    return last - (weekday(last) - wday + 7) % 7;
  }
  const int64_t first = days_from_civil(y, month, 1);
  return first + (wday - weekday(first) + 7) % 7 + 7 * (std::max(week, 1) - 1);
}

// "Wall" seconds: a time of day on a date as a clock on a wall shows it, counted from 1970 as if that clock were in UTC.
// A zone's offset (seconds east of UTC) turns one into a Unix time: unix = wall - offset.

// A calendar's date or time ("20261201T143000Z", "20261201T143000", "20261201") as wall seconds; `utc` for one in UTC,
// `date_only` for a day with no time (an event all day). False for anything else.
inline bool read_time(const std::string &v, int64_t &wall, bool &utc, bool &date_only) {
  auto digits = [&](size_t at, size_t n, int &out) {
    if (at + n > v.size()) return false;
    out = 0;
    for (size_t i = at; i < at + n; ++i) {
      if (!std::isdigit((unsigned char) v[i])) return false;
      out = out * 10 + (v[i] - '0');
    }
    return true;
  };
  int y, mo, d, h = 0, mi = 0, s = 0;
  if (!digits(0, 4, y) || !digits(4, 2, mo) || !digits(6, 2, d) || mo < 1 || mo > 12 || d < 1 ||
      d > days_in_month(y, mo))
    return false;
  date_only = v.size() == 8;
  utc = false;
  if (!date_only) {
    if (v.size() < 15 || v[8] != 'T' || !digits(9, 2, h) || !digits(11, 2, mi) || !digits(13, 2, s) || h > 23 ||
        mi > 59 || s > 60)
      return false;
    if (v.size() == 16 && (v[15] == 'Z' || v[15] == 'z')) utc = true;
    else if (v.size() != 15) return false;
  }
  wall = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
  return true;
}

// An offset as a calendar writes it ("+0100", "-0500", "+053000"), in seconds east of UTC; false for anything else.
inline bool read_offset(const std::string &v, int32_t &out) {
  if ((v.size() != 5 && v.size() != 7) || (v[0] != '+' && v[0] != '-')) return false;
  int parts[3] = {0, 0, 0};
  for (size_t i = 1, n = 0; i < v.size(); i += 2, ++n) {
    if (!std::isdigit((unsigned char) v[i]) || !std::isdigit((unsigned char) v[i + 1])) return false;
    parts[n] = (v[i] - '0') * 10 + (v[i + 1] - '0');
  }
  out = (parts[0] * 3600 + parts[1] * 60 + parts[2]) * (v[0] == '-' ? -1 : 1);
  return true;
}

// The Skyscope's own zone (schedule.h, POSIX) at a wall time: its offset east of UTC, summer time and all. Only the
// rules POSIX writes as M (a month's nth weekday), which is what every zone the web page offers uses; another kind is
// taken as no summer time.
inline int32_t home_offset(const schedule::Zone &z, int64_t wall) {
  const int32_t standard = -z.std_offset_seconds, summer = -z.dst_offset_seconds;
  if (z.dst_start.type != schedule::MONTH_WEEK_DAY || z.dst_end.type != schedule::MONTH_WEEK_DAY) return standard;
  int y, m, d;
  civil_from_days(floor_div(wall, 86400), y, m, d);
  auto at = [&](const schedule::Rule &r) {
    return nth_weekday(y, r.month, r.week >= 5 ? -1 : r.week, r.day_of_week) * 86400 + r.time_seconds;
  };
  const int64_t start = at(z.dst_start), end = at(z.dst_end);
  const bool in_summer = start < end ? wall >= start && wall < end : wall >= start || wall < end;
  return in_summer ? summer : standard;
}

// ---- A zone a calendar describes (VTIMEZONE): its onsets (STANDARD and DAYLIGHT), each the offset from a time on,
// once or every year by a rule.
struct Onset {
  int64_t start = 0;  // wall seconds of its first time
  int32_t from = 0, to = 0;  // the offsets before and after it, seconds east of UTC
  bool yearly = false;
  int month = 0, week = 0, wday = -1, monthday = 0;  // the rule's: BYMONTH, the n of BYDAY (-1 last), its day, BYMONTHDAY
  int last_year = 99999;  // the rule's UNTIL or COUNT
  std::vector<int64_t> dates;  // RDATE, wall seconds
  // Its latest time at or before `wall`; false for none.
  bool latest(int64_t wall, int64_t &out) const {
    bool found = false;
    auto take = [&](int64_t t) {
      if (t <= wall && t >= start && (!found || t > out)) {
        out = t;
        found = true;
      }
    };
    take(start);
    for (int64_t t : dates) take(t);
    if (yearly && month >= 1 && month <= 12) {
      int y, m, d;
      civil_from_days(floor_div(wall, 86400), y, m, d);
      const int64_t time_of_day = start - floor_div(start, 86400) * 86400;
      for (int year = y; year >= y - 1; --year) {
        if (year > last_year) continue;
        int64_t day;
        if (wday >= 0 && monthday > 0) {
          // BYDAY=SU;BYMONTHDAY=8,9,...,14: the first such weekday on or after the first of the days.
          const int64_t from_day = days_from_civil(year, month, std::min(monthday, days_in_month(year, month)));
          day = from_day + (wday - weekday(from_day) + 7) % 7;
        } else if (wday >= 0) {
          day = nth_weekday(year, month, week, wday);
        } else if (monthday > 0) {
          day = days_from_civil(year, month, std::min(monthday, days_in_month(year, month)));
        } else {
          int sy, sm, sd;
          civil_from_days(floor_div(start, 86400), sy, sm, sd);
          day = days_from_civil(year, month, std::min(sd, days_in_month(year, month)));
        }
        take(day * 86400 + time_of_day);
      }
    }
    return found;
  }
};
struct Zone {
  std::string id;
  std::vector<Onset> onsets;
  // Its offset at a wall time: the latest onset's before it, or the first onset's own before that.
  int32_t offset_at(int64_t wall) const {
    const Onset *best = nullptr;
    int64_t best_at = 0;
    for (const Onset &o : onsets) {
      int64_t t;
      if (o.latest(wall, t) && (!best || t > best_at)) {
        best = &o;
        best_at = t;
      }
    }
    if (best) return best->to;
    const Onset *first = nullptr;
    for (const Onset &o : onsets)
      if (!first || o.start < first->start) first = &o;
    return first ? first->from : 0;
  }
};

// A yearly RRULE of a zone's onset into `o`: FREQ=YEARLY;BYMONTH=3;BYDAY=2SU, with UNTIL or COUNT. Another kind of rule
// leaves the onset as a single time.
inline void read_rule(const std::string &rule, Onset &o) {
  static const char *const DAYS[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
  bool yearly = false;
  size_t at = 0;
  while (at < rule.size()) {
    size_t end = rule.find(';', at);
    if (end == std::string::npos) end = rule.size();
    const std::string part = rule.substr(at, end - at);
    at = end + 1;
    const size_t eq = part.find('=');
    if (eq == std::string::npos) continue;
    std::string key = part.substr(0, eq), value = part.substr(eq + 1);
    for (char &c : key) c = (char) std::toupper((unsigned char) c);
    for (char &c : value) c = (char) std::toupper((unsigned char) c);
    if (key == "FREQ") {
      yearly = value == "YEARLY";
    } else if (key == "BYMONTH") {
      o.month = std::atoi(value.c_str());
    } else if (key == "BYMONTHDAY") {
      o.monthday = std::atoi(value.c_str());  // the first of a list: the smallest, as zones write them
    } else if (key == "BYDAY") {
      // "2SU", "-1SU" or "SU".
      const std::string day = value.size() >= 2 ? value.substr(value.size() - 2) : "";
      for (int i = 0; i < 7; ++i)
        if (day == DAYS[i]) o.wday = i;
      const std::string n = value.substr(0, value.size() >= 2 ? value.size() - 2 : 0);
      o.week = n.empty() ? 0 : std::atoi(n.c_str());
      if (o.week < 0) o.week = -1;
    } else if (key == "UNTIL") {
      if (value.size() >= 4) o.last_year = std::atoi(value.substr(0, 4).c_str());
    } else if (key == "COUNT") {
      int y, m, d;
      civil_from_days(floor_div(o.start, 86400), y, m, d);
      o.last_year = y + std::max(1, std::atoi(value.c_str())) - 1;
    }
  }
  o.yearly = yearly && o.month >= 1 && o.month <= 12;
  if (o.wday >= 0 && o.monthday == 0 && o.week == 0) o.week = 1;
}

// ---- A flight named in an event's words.

// An airline's ICAO code (AAL) for its own callsigns, among the airlines follow.h knows.
inline bool icao_airline_known(const std::string &icao) {
  for (const auto &a : follow::AIRLINES)
    if (icao == a.icao) return true;
  return false;
}

// A flight's number with no airline, as an airline's own crew calendar writes its pilot's flights ("Flight: 2183
// PHX-BOI"): one to four digits (and at most one capital after them) after the word Flight or Flt, or at the very start
// of the text when a route follows ("2183 PHX-BOI"). "" for none.
inline std::string bare_number_in(const std::string &text) {
  auto alnum = [&](size_t i) { return i < text.size() && std::isalnum((unsigned char) text[i]); };
  auto upper = [&](size_t i) { return i < text.size() && std::isupper((unsigned char) text[i]); };
  auto digit = [&](size_t i) { return i < text.size() && std::isdigit((unsigned char) text[i]); };
  // The number at `at`, and where it ends.
  auto number_at = [&](size_t at, size_t &end) {
    end = at;
    while (digit(end)) ++end;
    if (end == at || end - at > 4) return std::string();
    if (upper(end) && !alnum(end + 1)) ++end;
    return alnum(end) ? std::string() : text.substr(at, end - at);
  };
  for (size_t i = 0; i < text.size(); ++i) {
    if (i > 0 && alnum(i - 1)) continue;
    size_t at = i;
    while (alnum(at)) ++at;
    std::string word = text.substr(i, at - i);
    for (char &c : word) c = (char) std::toupper((unsigned char) c);
    if (word != "FLIGHT" && word != "FLT") continue;
    while (at < text.size() && (text[at] == ' ' || text[at] == '.' || text[at] == ':' || text[at] == '#')) ++at;
    size_t end;
    const std::string number = number_at(at, end);
    if (!number.empty()) return number;
  }
  // At the start, before a route of two airports ("PHX-BOI", "PHX BOI", "PHX/BOI").
  size_t first = 0;
  while (first < text.size() && text[first] == ' ') ++first;
  size_t end;
  const std::string number = number_at(first, end);
  if (number.empty()) return "";
  while (end < text.size() && text[end] == ' ') ++end;
  const bool route = upper(end) && upper(end + 1) && upper(end + 2) && end + 3 < text.size() &&
                     (text[end + 3] == '-' || text[end + 3] == ' ' || text[end + 3] == '/') && upper(end + 4) &&
                     upper(end + 5) && upper(end + 6) && !alnum(end + 7);
  return route ? number : "";
}

// Whether a flight of `airline` (an IATA code, "AA", or an ICAO code, "AAL" or a regional's "ENY") can be followed:
// an ICAO code is the callsign's own start, and an IATA code is turned into one only for the airlines follow.h knows.
inline bool airline_followable(const std::string &airline) {
  return airline.size() == 3 || (airline.size() == 2 && follow::icao_airline(airline));
}

// The flight `text` names, as it is followed (settings.h follow_id): in brackets anything ("[SKW5123]" SKW5123),
// else an airline's callsign ("UAL 1234" UAL1234) or flight number ("UA 1234", "UA1234" UA1234), the first of them. A
// flight number of an airline the Skyscope does not know is taken only at the very start of the text, as a calendar's
// flight is written, and `known` is false for it: listed, not followed, as its callsign cannot be told. Last, a number
// with no airline (bare_number_in) is taken as one of `airline`, the person's own; with none set it is listed alone,
// not followed. "" for none.
inline std::string flight_in(const std::string &text, bool &known, const std::string &airline = "") {
  known = false;
  // In brackets: whatever is there, as it would be typed to follow it.
  for (size_t open = text.find('['); open != std::string::npos; open = text.find('[', open + 1)) {
    const size_t close = text.find(']', open);
    if (close == std::string::npos) break;
    // Only what an aircraft is named by: letters, digits and dashes, with a digit or a dash among them, so a word in
    // brackets ("[External]", as mail puts in a description) is no aircraft.
    const std::string inside = text.substr(open + 1, close - open - 1);
    bool plain = !inside.empty(), marked = false;
    for (char c : inside) {
      if (!std::isalnum((unsigned char) c) && c != '-') plain = false;
      if (std::isdigit((unsigned char) c) || c == '-') marked = true;
    }
    const std::string id = follow_id(inside.c_str());
    if (plain && marked && id.size() >= 2 && id.size() <= 10) {
      known = true;
      return id;
    }
  }
  auto alnum = [&](size_t i) { return i < text.size() && std::isalnum((unsigned char) text[i]); };
  auto upper = [&](size_t i) { return i < text.size() && std::isupper((unsigned char) text[i]); };
  auto digit = [&](size_t i) { return i < text.size() && std::isdigit((unsigned char) text[i]); };
  // The number after an airline's code at `at`: an optional space or dash, one to four digits, at most one capital
  // after them, then the end of the word. Its digits and letter into `number`; false for none.
  auto number_at = [&](size_t at, std::string &number) {
    if (at < text.size() && (text[at] == ' ' || text[at] == '-') && digit(at + 1)) ++at;
    size_t end = at;
    while (digit(end)) ++end;
    if (end == at || end - at > 4) return false;
    number = text.substr(at, end - at);
    if (upper(end) && !alnum(end + 1)) number += text[end++];
    return !alnum(end);
  };
  std::string unknown;
  for (size_t i = 0; i < text.size(); ++i) {
    if (i > 0 && alnum(i - 1)) continue;  // only where a word starts
    std::string number;
    if (upper(i) && upper(i + 1) && upper(i + 2) && number_at(i + 3, number)) {
      const std::string icao = text.substr(i, 3);
      if (icao_airline_known(icao)) {
        known = true;
        return icao + number;
      }
    }
    const bool code = (upper(i) || digit(i)) && (upper(i + 1) || digit(i + 1)) && !(digit(i) && digit(i + 1));
    if (code && number_at(i + 2, number)) {
      const std::string iata = text.substr(i, 2);
      if (follow::icao_airline(iata)) {
        known = true;
        return iata + number;
      }
      // Unknown, written close ("XY123") at the very start: a flight still, if not one the Skyscope can follow.
      // ("Q3 2027 plans" is none.)
      size_t first = 0;
      while (first < text.size() && text[first] == ' ') ++first;
      if (i == first && unknown.empty() && digit(i + 2)) unknown = iata + number;
    }
  }
  if (!unknown.empty()) return unknown;
  const std::string number = bare_number_in(text);
  if (number.empty()) return "";
  known = !airline.empty() && airline_followable(airline);
  return airline + number;
}

// ---- The legs read from a calendar.
struct Leg {
  std::string flight;  // as it is followed: "UA1234", "SKW5123"
  bool known = true;   // its callsign can be told; one that cannot is listed and not followed
  int64_t departs = 0, arrives = 0;  // Unix seconds
  bool operator==(const Leg &o) const {
    return flight == o.flight && known == o.known && departs == o.departs && arrives == o.arrives;
  }
};

// A leg with no end in its event is taken to fly this long.
constexpr int64_t DEFAULT_LEG_S = 3 * 3600;
// The most legs kept, and the most events naming a flight held while a calendar is read (a calendar of nothing but
// flights, read for its next two days).
constexpr size_t MOST_LEGS = 16, MOST_HELD = 200;
// A line longer than this is cut there (a long description), and a calendar larger than MOST_BYTES is not read.
constexpr size_t MOST_LINE = 1024;
constexpr size_t MOST_BYTES = 4 * 1024 * 1024;
// The legs kept: from those that arrived up to KEPT_BEFORE_S ago to those leaving within KEPT_AHEAD_S.
constexpr int64_t KEPT_BEFORE_S = 12 * 3600, KEPT_AHEAD_S = 48 * 3600;

// A calendar read a piece at a time (feed()), its legs at the end (finish()). `now` (Unix seconds) chooses the legs
// kept; `home` is the zone of a time given in none.
class Reader {
 public:
  // `airline`: the person's own (settings.h calendar_airline), for a flight written by its number alone.
  Reader(int64_t now, const schedule::Zone &home, const std::string &airline = "")
      : now_(now), home_(home), airline_(airline) {}
  void feed(const char *data, size_t size) {
    for (size_t i = 0; i < size; ++i) {
      const char c = data[i];
      if (c == '\n') {
        end_physical_();
      } else if (physical_.size() < MOST_LINE) {
        physical_ += c;
      }
    }
  }
  // The legs, earliest first, at most MOST_LEGS of them.
  std::vector<Leg> finish() {
    if (!physical_.empty()) end_physical_();
    if (have_pending_) take_(pending_);
    have_pending_ = false;
    std::vector<Leg> out;
    for (const Held &h : held_) {
      Leg leg;
      leg.flight = h.flight;
      leg.known = h.known;
      leg.departs = unix_of_(h.start);
      if (h.end.set) leg.arrives = unix_of_(h.end);
      else if (h.duration_s > 0) leg.arrives = leg.departs + h.duration_s;
      if (leg.arrives <= leg.departs) leg.arrives = leg.departs + DEFAULT_LEG_S;
      if (leg.arrives < now_ - KEPT_BEFORE_S || leg.departs > now_ + KEPT_AHEAD_S) continue;
      if (std::find(out.begin(), out.end(), leg) == out.end()) out.push_back(leg);
    }
    std::sort(out.begin(), out.end(), [](const Leg &a, const Leg &b) {
      return a.departs != b.departs ? a.departs < b.departs : a.flight < b.flight;
    });
    if (out.size() > MOST_LEGS) out.resize(MOST_LEGS);
    return out;
  }
  // Whether it was a calendar at all (BEGIN:VCALENDAR), and how many events it had.
  bool calendar() const { return calendar_; }
  size_t events() const { return events_; }

 private:
  struct Time {
    bool set = false, utc = false;
    int64_t wall = 0;
    std::string zone;  // its TZID; "" for UTC or floating
  };
  struct Held {
    std::string flight;
    bool known = true;
    Time start, end;
    int64_t duration_s = 0;
  };

  // A physical line ended: one that starts with a space or a tab goes on the line before it (RFC 5545's folding);
  // another means the line before it is whole.
  void end_physical_() {
    if (!physical_.empty() && physical_.back() == '\r') physical_.pop_back();
    if (!physical_.empty() && (physical_[0] == ' ' || physical_[0] == '\t')) {
      if (have_pending_ && pending_.size() < MOST_LINE) pending_.append(physical_, 1, MOST_LINE - pending_.size());
    } else {
      if (have_pending_) take_(pending_);
      pending_.swap(physical_);
      have_pending_ = true;
    }
    physical_.clear();
  }

  // One whole line: NAME;PARAM=VALUE;...:VALUE.
  void take_(const std::string &line) {
    size_t colon = std::string::npos;
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
      if (line[i] == '"') quoted = !quoted;
      else if (line[i] == ':' && !quoted) {
        colon = i;
        break;
      }
    }
    if (colon == std::string::npos) return;
    const size_t name_end = std::min(colon, line.find(';'));
    std::string name = line.substr(0, name_end);
    for (char &c : name) c = (char) std::toupper((unsigned char) c);
    const std::string value = line.substr(colon + 1);
    const std::string params = name_end < colon ? line.substr(name_end, colon - name_end) : "";
    if (name == "BEGIN" || name == "END") {
      std::string what = value;
      for (char &c : what) c = (char) std::toupper((unsigned char) c);
      while (!what.empty() && what.back() == ' ') what.pop_back();
      if (name == "BEGIN") begin_(what);
      else end_(what);
      return;
    }
    if (depth_ == 0) return;
    const std::string &inside = stack_.back();
    if (inside == "VEVENT") event_line_(name, params, value);
    else if (inside == "VTIMEZONE") {
      if (name == "TZID") zone_.id = value;
    } else if (inside == "STANDARD" || inside == "DAYLIGHT") {
      onset_line_(name, value);
    }
  }

  void begin_(const std::string &what) {
    if (what == "VCALENDAR") calendar_ = true;
    if (stack_.size() < 8) stack_.push_back(what);
    depth_ = stack_.size();
    if (what == "VEVENT") event_ = Event{};
    else if (what == "VTIMEZONE") zone_ = Zone{};
    else if (what == "STANDARD" || what == "DAYLIGHT") onset_ = OnsetBeingRead{};
  }
  void end_(const std::string &what) {
    if (stack_.empty() || stack_.back() != what) {
      // An END that is not the innermost: back out to it, if it is there at all.
      auto it = std::find(stack_.rbegin(), stack_.rend(), what);
      if (it == stack_.rend()) return;
      stack_.resize(stack_.rend() - it);
    }
    stack_.pop_back();
    depth_ = stack_.size();
    if (what == "VEVENT") {
      ++events_;
      event_done_();
    } else if (what == "VTIMEZONE") {
      if (!zone_.id.empty() && zones_.size() < 32) zones_.push_back(std::move(zone_));
    } else if (what == "STANDARD" || what == "DAYLIGHT") {
      if (onset_.rule.size()) read_rule(onset_.rule, onset_.onset);
      if (onset_.set && zone_.onsets.size() < 16) zone_.onsets.push_back(onset_.onset);
    }
  }

  struct Event {
    std::string summary, location, description;
    Time start, end;
    int64_t duration_s = 0;
    bool cancelled = false, all_day = false;
  };
  struct OnsetBeingRead {
    Onset onset;
    std::string rule;
    bool set = false;
  };

  static std::string param_(const std::string &params, const char *key) {
    // ";TZID=America/Chicago;VALUE=DATE-TIME": the value of `key`, its quotes off.
    std::string upper = params;
    for (char &c : upper) c = (char) std::toupper((unsigned char) c);
    const std::string want = std::string(";") + key + "=";
    const size_t at = upper.find(want);
    if (at == std::string::npos) return "";
    size_t from = at + want.size(), to = from;
    if (from < params.size() && params[from] == '"') {
      to = params.find('"', from + 1);
      return params.substr(from + 1, to == std::string::npos ? std::string::npos : to - from - 1);
    }
    to = params.find(';', from);
    return params.substr(from, to == std::string::npos ? std::string::npos : to - from);
  }

  // Unescaped text (RFC 5545: \n, \, \; \\).
  static std::string text_(const std::string &v) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
      if (v[i] == '\\' && i + 1 < v.size()) {
        const char c = v[++i];
        out += c == 'n' || c == 'N' ? ' ' : c;
      } else {
        out += v[i];
      }
    }
    return out;
  }

  void event_line_(const std::string &name, const std::string &params, const std::string &value) {
    if (name == "SUMMARY") event_.summary = text_(value);
    else if (name == "LOCATION") event_.location = text_(value);
    else if (name == "DESCRIPTION") event_.description = text_(value);
    else if (name == "STATUS") event_.cancelled = value.rfind("CANCELLED", 0) == 0;
    else if (name == "DTSTART" || name == "DTEND") {
      Time &t = name == "DTSTART" ? event_.start : event_.end;
      bool date_only = false;
      if (!read_time(value, t.wall, t.utc, date_only)) return;
      if (date_only && name == "DTSTART") event_.all_day = true;
      t.zone = t.utc ? "" : param_(params, "TZID");
      t.set = true;
    } else if (name == "DURATION") {
      event_.duration_s = duration_(value);
    }
  }

  // An event's DURATION ("PT2H30M", "P1DT2H") in seconds; 0 for one it cannot read.
  static int64_t duration_(const std::string &v) {
    int64_t total = 0, n = 0;
    bool any = false;
    for (char c : v) {
      if (std::isdigit((unsigned char) c)) {
        n = n * 10 + (c - '0');
        any = true;
      } else {
        const char u = (char) std::toupper((unsigned char) c);
        if (u == 'W') total += n * 7 * 86400;
        else if (u == 'D') total += n * 86400;
        else if (u == 'H') total += n * 3600;
        else if (u == 'M') total += n * 60;
        else if (u == 'S') total += n;
        n = 0;
      }
    }
    return any && v.find('-') == std::string::npos ? total : 0;
  }

  void onset_line_(const std::string &name, const std::string &value) {
    if (name == "DTSTART") {
      bool utc, date_only;
      onset_.set = read_time(value, onset_.onset.start, utc, date_only);
    } else if (name == "TZOFFSETFROM") {
      read_offset(value, onset_.onset.from);
    } else if (name == "TZOFFSETTO") {
      read_offset(value, onset_.onset.to);
    } else if (name == "RRULE") {
      onset_.rule = value;
    } else if (name == "RDATE") {
      for (size_t at = 0; at < value.size();) {
        size_t end = value.find(',', at);
        if (end == std::string::npos) end = value.size();
        int64_t wall;
        bool utc, date_only;
        if (read_time(value.substr(at, end - at), wall, utc, date_only) && onset_.onset.dates.size() < 64)
          onset_.onset.dates.push_back(wall);
        at = end + 1;
      }
    }
  }

  // An event whole: kept when it names a flight, has a time (not all day), is not canceled, and leaves about now (two
  // days' leeway either way for its zone, which may not be read yet).
  void event_done_() {
    const Event e = std::move(event_);
    event_ = Event{};
    if (e.cancelled || e.all_day || !e.start.set) return;
    bool known = false;
    std::string flight;
    // Brackets anywhere first: a person who wrote one meant it. Then the title, then the place.
    for (const std::string *words : {&e.summary, &e.location, &e.description}) {
      if (words->find('[') == std::string::npos) continue;
      flight = flight_in(*words, known, airline_);
      if (known) break;
      flight.clear();
    }
    if (flight.empty()) flight = flight_in(e.summary, known, airline_);
    if (flight.empty()) flight = flight_in(e.location, known, airline_);
    if (flight.empty()) return;
    const int64_t slack = 2 * 86400;
    if (e.start.wall < now_ - KEPT_BEFORE_S - slack - 86400 || e.start.wall > now_ + KEPT_AHEAD_S + slack) return;
    if (held_.size() >= MOST_HELD) return;
    held_.push_back({flight, known, e.start, e.end, e.duration_s});
  }

  int64_t unix_of_(const Time &t) const {
    if (t.utc) return t.wall;
    if (!t.zone.empty()) {
      for (const Zone &z : zones_)
        if (z.id == t.zone) return t.wall - z.offset_at(t.wall);
      std::string id = t.zone;
      for (char &c : id) c = (char) std::toupper((unsigned char) c);
      if (id == "UTC" || id == "GMT" || id == "ETC/UTC" || id == "ETC/GMT" || id == "Z") return t.wall;
    }
    // Floating, or a zone the calendar names and does not describe: the Skyscope's own.
    return t.wall - home_offset(home_, t.wall);
  }

  int64_t now_;
  schedule::Zone home_;
  std::string airline_;
  std::string physical_, pending_;
  bool have_pending_ = false, calendar_ = false;
  std::vector<std::string> stack_;
  size_t depth_ = 0, events_ = 0;
  Event event_;
  Zone zone_;
  OnsetBeingRead onset_;
  std::vector<Zone> zones_;
  std::vector<Held> held_;
};

// A calendar's address as it is asked for: webcal:// (Apple's) is https.
inline std::string fetch_url(const std::string &url) {
  if (url.rfind("webcal://", 0) == 0 || url.rfind("webcals://", 0) == 0)
    return "https://" + url.substr(url.find("://") + 3);
  return url;
}

// ---- Following the legs.

// A leg not found by this long after it was due to arrive is given up: canceled, or flying under another callsign.
constexpr int64_t GIVE_UP_AFTER_S = 2 * 3600;

enum Do : uint8_t { NOTHING, START, STOP };
struct Step {
  Do what = NOTHING;
  Leg leg;  // START's
};

// What the calendar does now (Unix seconds), `lead_s` before each leg leaves. `follow` is the aircraft followed ("" for
// none), `mine` the one the calendar itself last began following and `last` that leg's departure: a follow other than
// the calendar's is the person's own, and is left alone; a leg that leaves no later than `last` has been begun already
// (and has landed, or was stopped by hand) and is not begun again. `found` is whether the aircraft followed has been
// found.
//
// - Nothing followed: the next leg due (its lead time come, not yet given up) is begun.
// - The calendar's leg followed and found: left to fly; following stops by itself once it has landed, and the next
//   leg is begun then. A late leg is not cut short by the next one's time.
// - The calendar's leg followed and not found yet: the next leg due takes over (a leg that never showed is no reason to
//   miss the next), and with none due, it is given up GIVE_UP_AFTER_S after it was due to arrive, or at once if the
//   calendar no longer has it.
inline Step next_step(const std::vector<Leg> &legs, int64_t now, int lead_s, const std::string &follow,
                      const std::string &mine, int64_t last, bool found) {
  Step step;
  const Leg *due = nullptr;
  for (const Leg &l : legs) {
    if (!l.known || l.departs <= last) continue;
    if (now >= l.departs - lead_s && now < l.arrives + GIVE_UP_AFTER_S) {
      due = &l;
      break;
    }
  }
  if (!follow.empty() && follow != mine) return step;
  if (follow.empty()) {
    if (due) step = {START, *due};
    return step;
  }
  if (found) return step;
  if (due) return {START, *due};
  const Leg *current = nullptr;
  for (const Leg &l : legs)
    if (l.flight == follow && l.departs == last) current = &l;
  if (!current || now >= current->arrives + GIVE_UP_AFTER_S) step.what = STOP;
  return step;
}

// The next leg still to be begun (one that can be followed, leaving after `last`, not yet over), nullptr for none: for the status line, the web
// page and Home Assistant.
inline const Leg *next_leg(const std::vector<Leg> &legs, int64_t now, int64_t last) {
  for (const Leg &l : legs)
    if (l.known && l.departs > last && now < l.arrives + GIVE_UP_AFTER_S) return &l;
  return nullptr;
}

// A Unix time on the Skyscope's clock in `home`, as the glass and Home Assistant say it: "14:05" today, "Tue 14:05"
// within the week, "Dec 3 14:05" further.
inline std::string when(int64_t unix, int64_t now, const schedule::Zone &home) {
  auto wall_of = [&](int64_t t) {
    // The offset at the wall time near t: read at t's UTC, then once again at the wall time it gives.
    const int32_t first = home_offset(home, t);
    return t + home_offset(home, t + first);
  };
  const int64_t wall = wall_of(unix), wall_now = wall_of(now);
  const int64_t day = floor_div(wall, 86400), today = floor_div(wall_now, 86400);
  const int64_t minute = (wall - day * 86400) / 60;
  char text[32];
  if (day == today) {
    std::snprintf(text, sizeof(text), "%02d:%02d", (int) (minute / 60), (int) (minute % 60));
  } else if (day > today && day - today < 7) {
    static const char *const DAYS[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    std::snprintf(text, sizeof(text), "%s %02d:%02d", DAYS[weekday(day)], (int) (minute / 60), (int) (minute % 60));
  } else {
    static const char *const MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int y, m, d;
    civil_from_days(day, y, m, d);
    std::snprintf(text, sizeof(text), "%s %d %02d:%02d", MONTHS[m - 1], d, (int) (minute / 60), (int) (minute % 60));
  }
  return text;
}

}  // namespace sky::calendar
