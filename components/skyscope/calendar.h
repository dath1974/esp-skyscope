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
#include "psram.h"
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

// ---- An event that repeats (RRULE, RFC 5545): the days it falls on.

// A rule read: how often, every how many, how many times or until when, and on which days.
struct Rule {
  enum Freq : uint8_t { NONE, DAILY, WEEKLY, MONTHLY, YEARLY } freq = NONE;
  int interval = 1, count = 0;  // count 0: no count
  bool has_until = false, until_utc = false, until_date = false;
  int64_t until = 0;            // wall clock (UTC when until_utc)
  std::vector<std::pair<int, int>> by_day;  // (n, weekday 0 Sunday): n 0 for every one, 2 the second, -1 the last
  std::vector<int> by_month_day, by_month;
  std::vector<int> by_set_pos;  // of the days a period has, only these: 1 the first, -1 the last
  int week_start = 1;  // Monday, as RFC 5545 has it unless WKST says otherwise
};
inline Rule read_repeat(const std::string &text) {
  static const char *const DAYS[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
  Rule r;
  auto day_of = [&](const std::string &two) {
    for (int i = 0; i < 7; ++i)
      if (two == DAYS[i]) return i;
    return -1;
  };
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find(';', at);
    if (end == std::string::npos) end = text.size();
    std::string part = text.substr(at, end - at);
    at = end + 1;
    for (char &c : part) c = (char) std::toupper((unsigned char) c);
    const size_t eq = part.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = part.substr(0, eq), value = part.substr(eq + 1);
    auto list = [&](auto each) {
      size_t from = 0;
      while (from <= value.size()) {
        size_t to = value.find(',', from);
        if (to == std::string::npos) to = value.size();
        if (to > from) each(value.substr(from, to - from));
        from = to + 1;
      }
    };
    if (key == "FREQ") {
      r.freq = value == "DAILY" ? Rule::DAILY : value == "WEEKLY" ? Rule::WEEKLY : value == "MONTHLY" ? Rule::MONTHLY
             : value == "YEARLY" ? Rule::YEARLY : Rule::NONE;
    } else if (key == "INTERVAL") {
      r.interval = std::max(1, std::atoi(value.c_str()));
    } else if (key == "COUNT") {
      r.count = std::max(0, std::atoi(value.c_str()));
    } else if (key == "UNTIL") {
      r.has_until = read_time(value, r.until, r.until_utc, r.until_date);
    } else if (key == "WKST") {
      if (day_of(value) >= 0) r.week_start = day_of(value);
    } else if (key == "BYDAY") {
      list([&](const std::string &d) {
        if (d.size() < 2 || day_of(d.substr(d.size() - 2)) < 0) return;
        r.by_day.push_back({std::atoi(d.substr(0, d.size() - 2).c_str()), day_of(d.substr(d.size() - 2))});
      });
    } else if (key == "BYMONTHDAY") {
      list([&](const std::string &d) {
        const int n = std::atoi(d.c_str());
        if (n != 0 && n >= -31 && n <= 31) r.by_month_day.push_back(n);
      });
    } else if (key == "BYMONTH") {
      list([&](const std::string &d) {
        const int n = std::atoi(d.c_str());
        if (n >= 1 && n <= 12) r.by_month.push_back(n);
      });
    } else if (key == "BYSETPOS") {
      list([&](const std::string &d) {
        const int n = std::atoi(d.c_str());
        if (n != 0 && n >= -366 && n <= 366) r.by_set_pos.push_back(n);
      });
    }
  }
  return r;
}

// The days (from 1970) of month `m` of year `y` that `r`'s BYDAY or BYMONTHDAY pick (both: the days of the month that
// are such a weekday, Friday the 13th), or `day` alone for neither.
inline std::vector<int64_t> days_of_month(const Rule &r, int y, int m, int day) {
  std::vector<int64_t> out;
  const int dim = days_in_month(y, m);
  const int64_t first = days_from_civil(y, m, 1);
  if (!r.by_month_day.empty()) {
    for (int n : r.by_month_day) {
      const int d = n > 0 ? n : dim + n + 1;
      if (d < 1 || d > dim) continue;
      bool on = r.by_day.empty();
      for (const auto &bd : r.by_day) on = on || bd.second == weekday(first + d - 1);
      if (on) out.push_back(first + d - 1);
    }
  } else if (!r.by_day.empty()) {
    for (const auto &[n, wd] : r.by_day) {
      const int first_of = 1 + (wd - weekday(first) + 7) % 7;  // the first such weekday's date
      if (n == 0) {
        for (int d = first_of; d <= dim; d += 7) out.push_back(first + d - 1);
      } else if (n > 0) {
        const int d = first_of + (n - 1) * 7;
        if (d <= dim) out.push_back(first + d - 1);
      } else {
        const int last_of = first_of + (dim - first_of) / 7 * 7;
        const int d = last_of + (n + 1) * 7;
        if (d >= 1) out.push_back(first + d - 1);
      }
    }
  } else if (day <= dim) {
    out.push_back(first + day - 1);
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

// Of a period's days, in order, those BYSETPOS picks ("the last weekday of the month" is every weekday of it, and -1);
// all of them for none.
inline std::vector<int64_t> picked(const Rule &r, std::vector<int64_t> days) {
  if (r.by_set_pos.empty()) return days;
  std::vector<int64_t> out;
  const int n = (int) days.size();
  for (int pos : r.by_set_pos) {
    const int i = pos > 0 ? pos - 1 : n + pos;
    if (i >= 0 && i < n) out.push_back(days[i]);
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

// The starts (wall clock) of the occurrences of an event first at `first` (wall clock) repeating by `r`, those from
// `from` to `to` (wall clock), at most `most` of them: the first among them, as the event itself is the first.
// `unix_of` turns a wall time into Unix seconds, for an UNTIL written in UTC. COUNT counts from the first, whether or
// not it is wanted. `most` is of those wanted alone: a daily event years old still has its days about now.
template<typename UnixOf>
std::vector<int64_t> occurrences(const Rule &r, int64_t first, int64_t to, size_t most, UnixOf unix_of,
                                 int64_t from = INT64_MIN) {
  std::vector<int64_t> out;
  const int64_t day0 = floor_div(first, 86400), time_of_day = first - day0 * 86400;
  int y0, m0, d0;
  civil_from_days(day0, y0, m0, d0);
  int counted = 0;
  bool done = false;
  // One occurrence on `day`: kept unless it is before the first, past UNTIL or `to`, or past COUNT.
  auto take = [&](int64_t day) {
    if (done || day < day0) return;
    const int64_t wall = day * 86400 + time_of_day;
    if (wall < from) {
      if (r.count && ++counted >= r.count) done = true;
      return;
    }
    if (r.has_until) {
      const bool past = r.until_date ? day > floor_div(r.until, 86400)
                        : r.until_utc ? unix_of(wall) > r.until
                                      : wall > r.until;
      if (past) {
        done = true;
        return;
      }
    }
    if (wall > to || (r.count && counted >= r.count) || out.size() >= most) {
      done = true;
      return;
    }
    ++counted;
    out.push_back(wall);
  };
  auto month_ok = [&](int m) {
    return r.by_month.empty() || std::find(r.by_month.begin(), r.by_month.end(), m) != r.by_month.end();
  };
  if (r.freq == Rule::NONE) {
    take(day0);
    return out;
  }
  // Each period in turn, at most this many: a rule of no end is cut off by `to` long before. With no COUNT to keep,
  // those well before `from` are passed over at once (the longest a period can be, and one to spare).
  int64_t begin = 0;
  if (!r.count && from > first) {
    const int longest = r.freq == Rule::DAILY ? 1 : r.freq == Rule::WEEKLY ? 7 : r.freq == Rule::MONTHLY ? 31 : 366;
    begin = std::max<int64_t>(0, (floor_div(from, 86400) - day0) / longest / r.interval - 1);
  }
  for (int64_t k = begin; k < begin + 20000 && !done; ++k) {
    if (r.freq == Rule::DAILY) {
      const int64_t day = day0 + k * r.interval;
      int y, m, d;
      civil_from_days(day, y, m, d);
      bool on = month_ok(m);
      if (on && !r.by_day.empty()) {
        on = false;
        for (const auto &bd : r.by_day) on = on || bd.second == weekday(day);
      }
      if (on) take(day);
      else if (day * 86400 > to) done = true;
    } else if (r.freq == Rule::WEEKLY) {
      const int64_t week = day0 - (weekday(day0) - r.week_start + 7) % 7 + k * 7 * r.interval;
      std::vector<int64_t> days;
      if (r.by_day.empty()) days.push_back(week + (weekday(day0) - r.week_start + 7) % 7);
      for (const auto &bd : r.by_day) days.push_back(week + (bd.second - r.week_start + 7) % 7);
      std::sort(days.begin(), days.end());
      days.erase(std::unique(days.begin(), days.end()), days.end());
      for (int64_t day : picked(r, std::move(days))) take(day);
      if (week * 86400 > to) done = true;
    } else {
      const bool monthly = r.freq == Rule::MONTHLY;
      const int64_t step = k * r.interval;
      const int year = monthly ? (int) (y0 + (m0 - 1 + step) / 12) : (int) (y0 + step);
      std::vector<int> months;
      if (monthly) months.push_back((int) ((m0 - 1 + step) % 12) + 1);
      else if (r.by_month.empty()) months.push_back(m0);
      else months = r.by_month;
      std::sort(months.begin(), months.end());
      std::vector<int64_t> days;
      for (int m : months) {
        if (monthly && !month_ok(m)) continue;
        for (int64_t day : days_of_month(r, year, m, d0)) days.push_back(day);
      }
      for (int64_t day : picked(r, std::move(days))) take(day);
      if (days_from_civil(year, monthly ? months.back() : 12, 1) * 86400 > to) done = true;
    }
  }
  return out;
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
// ---- Every event about now, for the calendar's own view (calpage.cpp).

// An event as the view shows it: its title, its times, and the flight it names. Plain bytes, kept in PSRAM (psram.h):
// a calendar's month of events is more than internal RAM can spare.
struct Entry {
  int64_t start = 0, end = 0;  // Unix seconds; all day: from midnight on the Skyscope's clock to the midnight after
  bool all_day = false;
  bool known = false;     // its flight can be followed
  char flight[12] = {};   // as it is followed; "" for none
  char title[64] = {};    // cut at a whole character
};
using Entries = std::vector<Entry, InPsram<Entry>>;
// The most events kept, and the span they are kept for: the month before (a month's page begins up to five weeks back)
// and the two after.
constexpr size_t MOST_ENTRIES = 500, MOST_PENDING = 800;
// The most times left out of one series, and of them all: those about now, a daily event's at most one a day.
constexpr size_t MOST_LEFT_OUT = 120, MOST_LEFT_OUT_ALL = 4000;
constexpr int64_t SHOWN_BEFORE_S = 35 * 86400, SHOWN_AHEAD_S = 63 * 86400;

// `text` into `out` (`size` bytes with its end), cut where a whole character ends.
inline void copy_cut(char *out, size_t size, const std::string &text) {
  size_t n = std::min(text.size(), size - 1);
  while (n > 0 && n < text.size() && ((unsigned char) text[n] & 0xC0) == 0x80) --n;  // not in a character's middle
  std::memcpy(out, text.data(), n);
  out[n] = 0;
}

class Reader {
 public:
  // `airline`: the person's own (settings.h calendar_airline), for a flight written by its number alone.
  // `entries`: every event about now kept for the calendar's view too (entries()), not only the flights.
  Reader(int64_t now, const schedule::Zone &home, const std::string &airline = "", bool entries = false)
      : now_(now), home_(home), airline_(airline), keep_entries_(entries) {}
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
      for (int64_t wall : starts_(h.series, h.start, now_ - KEPT_BEFORE_S - 3 * 86400, now_ + KEPT_AHEAD_S + 86400)) {
        Leg leg;
        leg.flight = h.flight;
        leg.known = h.known;
        leg.departs = unix_of_(moved_by_(h.start, wall - h.start.wall));
        if (h.end.set) leg.arrives = unix_of_(moved_by_(h.end, wall - h.start.wall));
        else if (h.duration_s > 0) leg.arrives = leg.departs + h.duration_s;
        if (leg.arrives <= leg.departs) leg.arrives = leg.departs + DEFAULT_LEG_S;
        if (leg.arrives < now_ - KEPT_BEFORE_S || leg.departs > now_ + KEPT_AHEAD_S) continue;
        if (std::find(out.begin(), out.end(), leg) == out.end()) out.push_back(leg);
      }
    }
    std::sort(out.begin(), out.end(), [](const Leg &a, const Leg &b) {
      return a.departs != b.departs ? a.departs < b.departs : a.flight < b.flight;
    });
    if (out.size() > MOST_LEGS) out.resize(MOST_LEGS);
    if (keep_entries_) make_entries_();
    return out;
  }
  // Every event from SHOWN_BEFORE_S before now to SHOWN_AHEAD_S after, a repeating one at each time it falls,
  // earliest first, at most MOST_ENTRIES; made by finish().
  Entries &entries() { return entries_; }
  // Whether it was a calendar at all (BEGIN:VCALENDAR), and how many events it had.
  bool calendar() const { return calendar_; }
  size_t events() const { return events_; }

 private:
  struct Time {
    bool set = false, utc = false;
    int64_t wall = 0;
    std::string zone;  // its TZID; "" for UTC or floating
  };
  // A time a series leaves out (EXDATE), or that another event of it takes the place of (RECURRENCE-ID): as the
  // calendar wrote it, its zone by its place in zone_names_, as the zones may be read only later. `day` for a date
  // alone.
  struct LeftOut {
    int64_t wall = 0;
    uint8_t zone = 255;
    bool utc = false, day = false;
  };
  // How an event repeats: its rule ("" for once), its series, and what it leaves out, by its place in left_out_.
  struct Series {
    std::string rule;
    uint32_t uid = 0;
    uint16_t left_at = 0, left_count = 0;
    bool all_day = false;
  };
  struct Held {
    std::string flight;
    bool known = true;
    Time start, end;
    int64_t duration_s = 0;
    Series series;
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
    std::string rule, uid;     // how it repeats (RRULE), and the series it is of
    Time moved_from;           // RECURRENCE-ID: the time of its series' occurrence it stands in place of
    bool moved_day = false;    // a date alone
    std::vector<LeftOut> not_on;  // EXDATE: occurrences left out, those about now
  };
  // An event kept for the view until the calendar has been read whole (its zones may come after it). Plain bytes in
  // PSRAM, with its zones by their place in zone_names_ (255 for none).
  struct PendingEntry {
    int64_t start = 0, end = 0, duration_s = 0;  // wall clock
    bool start_utc = false, end_utc = false, end_set = false, all_day = false, known = false;
    uint8_t start_zone = 255, end_zone = 255;
    uint16_t left_at = 0, left_count = 0;
    uint32_t uid = 0;
    char flight[12] = {}, title[64] = {}, rule[100] = {};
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
    } else if (name == "RRULE") {
      event_.rule = value;
    } else if (name == "UID") {
      event_.uid = value;
    } else if (name == "RECURRENCE-ID") {
      Time &t = event_.moved_from;
      t.set = read_time(value, t.wall, t.utc, event_.moved_day);
      t.zone = t.utc ? "" : param_(params, "TZID");
    } else if (name == "EXDATE") {
      // Only those about now are kept: a meeting of many years can have left out hundreds.
      const std::string zone = param_(params, "TZID");
      for (size_t at = 0; at < value.size() && event_.not_on.size() < MOST_LEFT_OUT;) {
        size_t end = value.find(',', at);
        if (end == std::string::npos) end = value.size();
        LeftOut l;
        if (read_time(value.substr(at, end - at), l.wall, l.utc, l.day) && about_now_(l.wall)) {
          l.zone = l.utc ? 255 : zone_index_(zone);
          event_.not_on.push_back(l);
        }
        at = end + 1;
      }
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
    if (!e.start.set) return;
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
    // In place of a series' occurrence: that occurrence is left out of it (and canceled, it leaves it empty).
    if (e.moved_from.set && !e.uid.empty() && moved_.size() < 400 && about_now_(e.moved_from.wall)) {
      const Time &t = e.moved_from;
      moved_.push_back({hash_(e.uid), {t.wall, zone_index_(t.zone), t.utc, e.moved_day}});
    }
    if (e.cancelled) return;
    const int64_t slack = 2 * 86400, before = now_ - KEPT_BEFORE_S - slack - 86400, ahead = now_ + KEPT_AHEAD_S + slack;
    const bool leg = !flight.empty() && !e.all_day && held_.size() < MOST_HELD &&
                     falls_in_(e, e.start.wall, before, ahead);
    const int64_t end = std::max(e.start.wall, e.end.set ? e.end.wall : e.start.wall + e.duration_s);
    const bool entry = keep_entries_ && pending_entries_.size() < MOST_PENDING &&
                       falls_in_(e, end, now_ - SHOWN_BEFORE_S - slack, now_ + SHOWN_AHEAD_S + slack);
    if (!leg && !entry) return;
    Series series;
    series.uid = hash_(e.uid);
    series.all_day = e.all_day;
    if (repeats_(e)) {
      series.rule = e.rule;
      series.left_at = (uint16_t) left_out_.size();
      for (const LeftOut &l : e.not_on)
        if (left_out_.size() < MOST_LEFT_OUT_ALL) left_out_.push_back(l);
      series.left_count = (uint16_t) (left_out_.size() - series.left_at);
    }
    if (entry) keep_entry_(e, series, flight, known);
    if (leg) held_.push_back({flight, known, e.start, e.end, e.duration_s, series});
  }

  // Whether a wall time is within what is kept at all, with room for its zone.
  bool about_now_(int64_t wall) const {
    return wall >= now_ - SHOWN_BEFORE_S - 5 * 86400 && wall <= now_ + SHOWN_AHEAD_S + 5 * 86400;
  }
  static bool repeats_(const Event &e) { return !e.rule.empty() && !e.moved_from.set; }
  // Whether an event may fall between two wall times: once, by its start and its end (`end`); one that repeats, when
  // its series may still run then.
  static bool falls_in_(const Event &e, int64_t end, int64_t from, int64_t to) {
    if (e.start.wall > to) return false;
    if (!repeats_(e)) return end >= from;
    const Rule r = read_repeat(e.rule);
    return r.freq != Rule::NONE && !(r.has_until && r.until < from);
  }

  static uint32_t hash_(const std::string &text) {
    uint32_t h = 2166136261u;  // FNV-1a
    for (char c : text) h = (h ^ (uint8_t) c) * 16777619u;
    return h;
  }
  uint8_t zone_index_(const std::string &zone) {
    if (zone.empty()) return 255;
    for (size_t i = 0; i < zone_names_.size(); ++i)
      if (zone_names_[i] == zone) return (uint8_t) i;
    if (zone_names_.size() >= 32) return 255;  // more zones than a calendar has: taken as the Skyscope's own
    zone_names_.push_back(zone);
    return (uint8_t) (zone_names_.size() - 1);
  }
  Time time_of_(int64_t wall, bool utc, uint8_t zone) const {
    Time t;
    t.set = true;
    t.wall = wall;
    t.utc = utc;
    if (zone < zone_names_.size()) t.zone = zone_names_[zone];
    return t;
  }

  // `t` that much later on its own clock.
  static Time moved_by_(Time t, int64_t seconds) {
    t.wall += seconds;
    return t;
  }
  // The starts (wall clock) from `from` to `to` of an event that first begins at `start`: its own when it does not
  // repeat, else those of its series, without the ones left out or moved.
  std::vector<int64_t> starts_(const Series &s, const Time &start, int64_t from, int64_t to) const {
    if (s.rule.empty()) return {start.wall};
    // All day: on the Skyscope's own clock, whatever zone it names.
    auto unix_at = [&](int64_t wall) {
      return s.all_day ? wall - home_offset(home_, wall) : unix_of_(moved_by_(start, wall - start.wall));
    };
    std::vector<int64_t> starts = occurrences(read_repeat(s.rule), start.wall, to, 400, unix_at, from);
    // Compared in Unix seconds, as the calendar may write them in UTC or in another zone than the series; by the day
    // where either has no time.
    std::vector<int64_t> times, days;
    auto leave_out = [&](const LeftOut &l) {
      if (l.day || s.all_day) days.push_back(floor_div(l.wall, 86400));
      else times.push_back(unix_of_(time_of_(l.wall, l.utc, l.zone)));
    };
    for (size_t i = 0; i < s.left_count; ++i) leave_out(left_out_[s.left_at + i]);
    for (const auto &[uid, l] : moved_)
      if (uid == s.uid) leave_out(l);
    if (times.empty() && days.empty()) return starts;
    starts.erase(std::remove_if(starts.begin(), starts.end(), [&](int64_t wall) {
      return std::find(days.begin(), days.end(), floor_div(wall, 86400)) != days.end() ||
             (!times.empty() && std::find(times.begin(), times.end(), unix_at(wall)) != times.end());
    }), starts.end());
    return starts;
  }

  // An event kept for the view.
  void keep_entry_(const Event &e, const Series &series, const std::string &flight, bool known) {
    PendingEntry p;
    p.start = e.start.wall;
    p.start_utc = e.start.utc;
    p.start_zone = zone_index_(e.start.zone);
    p.end_set = e.end.set;
    p.end = e.end.wall;
    p.end_utc = e.end.utc;
    p.end_zone = zone_index_(e.end.zone);
    p.duration_s = e.duration_s;
    p.all_day = e.all_day;
    p.known = known;
    p.uid = series.uid;
    p.left_at = series.left_at;
    p.left_count = series.left_count;
    copy_cut(p.flight, sizeof(p.flight), flight);
    copy_cut(p.title, sizeof(p.title), e.summary.empty() ? std::string("(No title)") : e.summary);
    // A rule too long to keep whole is not kept at all: the event shows once, as it would with none.
    if (series.rule.size() < sizeof(p.rule)) copy_cut(p.rule, sizeof(p.rule), series.rule);
    pending_entries_.push_back(p);
  }

  // The kept events turned into the view's entries: in Unix seconds, each repeating one at each time it falls.
  void make_entries_() {
    entries_.clear();
    const int64_t from = now_ - SHOWN_BEFORE_S, to = now_ + SHOWN_AHEAD_S;
    for (const PendingEntry &p : pending_entries_) {
      // All day: its dates on the Skyscope's own clock, whatever zone it names.
      auto unix_at = [&](int64_t wall, bool utc, uint8_t zone) {
        return p.all_day ? wall - home_offset(home_, wall) : unix_of_(time_of_(wall, utc, zone));
      };
      const int64_t length = p.end_set ? p.end - p.start : p.all_day ? 86400 : std::max<int64_t>(p.duration_s, 0);
      Series series;
      series.rule = p.rule;
      series.uid = p.uid;
      series.left_at = p.left_at;
      series.left_count = p.left_count;
      series.all_day = p.all_day;
      // From as far back as one still going on would begin, to `to` on the event's own clock, with a day to spare.
      for (int64_t wall : starts_(series, time_of_(p.start, p.start_utc, p.start_zone),
                                  from - std::max<int64_t>(length, 0) - 2 * 86400, to + 2 * 86400 + 14 * 3600)) {
        Entry en;
        en.start = unix_at(wall, p.start_utc, p.start_zone);
        // Its end as much later as its start, on the end's own clock: a flight lands in another zone than it left.
        if (p.end_set) en.end = unix_at(p.end + (wall - p.start), p.end_utc, p.end_zone);
        else if (p.all_day) en.end = unix_at(wall + length, false, 255);
        else en.end = en.start + length;
        if (en.end < en.start) en.end = en.start;
        if (en.end < from || en.start > to) continue;
        en.all_day = p.all_day;
        en.known = p.known;
        std::memcpy(en.flight, p.flight, sizeof(en.flight));
        std::memcpy(en.title, p.title, sizeof(en.title));
        entries_.push_back(en);
      }
    }
    std::sort(entries_.begin(), entries_.end(), [](const Entry &a, const Entry &b) {
      if (a.start != b.start) return a.start < b.start;
      if (a.all_day != b.all_day) return a.all_day;
      return std::strcmp(a.title, b.title) < 0;
    });
    // The same event twice (a calendar that lists an occurrence and its series both): once.
    entries_.erase(std::unique(entries_.begin(), entries_.end(), [](const Entry &a, const Entry &b) {
      return a.start == b.start && a.end == b.end && std::strcmp(a.title, b.title) == 0;
    }), entries_.end());
    // Too many: those nearest now kept, earliest first still.
    if (entries_.size() > MOST_ENTRIES) {
      size_t first = 0;
      while (first < entries_.size() && entries_[first].end < now_) ++first;
      size_t begin = first > MOST_ENTRIES / 4 ? first - MOST_ENTRIES / 4 : 0;
      begin = std::min(begin, entries_.size() - MOST_ENTRIES);
      entries_.erase(entries_.begin() + begin + MOST_ENTRIES, entries_.end());
      entries_.erase(entries_.begin(), entries_.begin() + begin);
    }
    pending_entries_.clear();
    pending_entries_.shrink_to_fit();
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
  bool keep_entries_ = false;
  std::vector<PendingEntry, InPsram<PendingEntry>> pending_entries_;
  std::vector<std::string> zone_names_;
  std::vector<std::pair<uint32_t, LeftOut>> moved_;  // (series, when) of occurrences another event replaces
  std::vector<LeftOut, InPsram<LeftOut>> left_out_;  // every kept series' EXDATEs, each series' together
  Entries entries_;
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

// ---- The calendar's view (calpage.cpp): days on the Skyscope's clock.

inline constexpr const char *WEEKDAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
inline constexpr const char *MONTHS[] = {"January", "February", "March",     "April",   "May",      "June",
                                         "July",    "August",   "September", "October", "November", "December"};

// The Skyscope's wall clock at a Unix time.
inline int64_t wall_of(int64_t unix, const schedule::Zone &home) {
  const int32_t first = home_offset(home, unix);
  return unix + home_offset(home, unix + first);
}
// The day (from 1970) a Unix time falls on, on the Skyscope's clock.
inline int64_t day_of(int64_t unix, const schedule::Zone &home) { return floor_div(wall_of(unix, home), 86400); }
// The Unix time of the midnight that begins `day` on the Skyscope's clock.
inline int64_t midnight(int64_t day, const schedule::Zone &home) {
  const int64_t wall = day * 86400;
  return wall - home_offset(home, wall);
}
// The Sunday that begins the week of `day`, as an American calendar's weeks begin.
inline int64_t week_of(int64_t day) { return day - weekday(day); }
// The first of the month of `day`, and the first of the month `months` after it.
inline int64_t month_of(int64_t day, int months = 0) {
  int y, m, d;
  civil_from_days(day, y, m, d);
  const int64_t index = (int64_t) y * 12 + (m - 1) + months;
  return days_from_civil(floor_div(index, 12), (int) (index - floor_div(index, 12) * 12) + 1, 1);
}

// The entries on `day`, any part of them, by their place in `e`. One of no length is on the day it begins.
inline std::vector<size_t> on_day(const Entries &e, int64_t day, const schedule::Zone &home) {
  const int64_t from = midnight(day, home), to = midnight(day + 1, home);
  std::vector<size_t> out;
  for (size_t i = 0; i < e.size(); ++i) {
    const Entry &en = e[i];
    if (en.start < to && (en.end > from || (en.end == en.start && en.start >= from))) out.push_back(i);
  }
  return out;
}

// Whether `en` is the flight being followed, `follow`: of a flight that repeats, the one time it flies now. `begun` is
// when the one the calendar began was to leave (settings.h calendar_last), 0 for a flight followed by hand; a flight
// moved in the calendar since is still the one.
constexpr int64_t SAME_FLIGHT_S = 12 * 3600, BY_HAND_S = 4 * 3600;
inline bool followed(const Entry &en, const std::string &follow, int64_t begun, int64_t now) {
  if (!en.flight[0] || follow != en.flight) return false;
  if (begun) return std::llabs(en.start - begun) < SAME_FLIGHT_S;
  return now >= en.start - BY_HAND_S && now < en.end + BY_HAND_S;
}

// "14:05": a Unix time on the Skyscope's clock.
inline std::string clock_of(int64_t unix, const schedule::Zone &home) {
  const int64_t wall = wall_of(unix, home), minute = (wall - floor_div(wall, 86400) * 86400) / 60;
  char text[8];
  std::snprintf(text, sizeof(text), "%02d:%02d", (int) (minute / 60), (int) (minute % 60));
  return text;
}
// An entry's time on `day`, as the view writes it: "09:00-09:15", "09:00" (no length), "All day", "From 22:00" (on
// to the next day), "To 11:00" (from the day before), "All day" (through it).
inline std::string span_on(const Entry &en, int64_t day, const schedule::Zone &home) {
  if (en.all_day) return "All day";
  const int64_t from = midnight(day, home), to = midnight(day + 1, home);
  const bool before = en.start < from, after = en.end > to;
  if (before && after) return "All day";
  if (before) return "To " + clock_of(en.end, home);
  if (after) return "From " + clock_of(en.start, home);
  if (en.end <= en.start) return clock_of(en.start, home);
  return clock_of(en.start, home) + "-" + clock_of(en.end, home);
}

// What a view is called: a day "Tuesday, December 1", a week "Nov 29 - Dec 5", a month "December 2026".
inline std::string day_title(int64_t day) {
  int y, m, d;
  civil_from_days(day, y, m, d);
  return std::string(WEEKDAYS[weekday(day)]) + ", " + MONTHS[m - 1] + " " + std::to_string(d);
}
inline std::string short_date(int64_t day) {
  int y, m, d;
  civil_from_days(day, y, m, d);
  return std::string(MONTHS[m - 1]).substr(0, 3) + " " + std::to_string(d);
}
inline std::string week_title(int64_t day) {
  const int64_t first = week_of(day);
  return short_date(first) + " - " + short_date(first + 6);
}
inline std::string month_title(int64_t day) {
  int y, m, d;
  civil_from_days(day, y, m, d);
  return std::string(MONTHS[m - 1]) + " " + std::to_string(y);
}

}  // namespace sky::calendar
