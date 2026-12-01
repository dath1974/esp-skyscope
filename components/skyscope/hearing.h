#pragma once
// How well the Skyscope's radio hears (radio.h), for the radio's page on the glass (radiopage.cpp) and its gain setting:
// the gains the stick's tuner can be set to, its powers in decibels below full scale, and what it heard each second for
// the last minute. Plain C++, so the host tests can try it; the radio itself lives in radio.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace sky::hearing {

// ---------------------------------------------------------------- the tuner's gain

// The R820T's gain, in tenths of a dB, is that of its LNA and its mixer, each set in steps: these are what each step
// adds, as the osmocom rtl-sdr project measured them (librtlsdr's r82xx driver). The tuner takes a step of the LNA,
// then one of the mixer, and so on until the gain asked for is reached.
inline constexpr int LNA_STEPS[16] = {0, 9, 13, 40, 38, 13, 31, 22, 26, 31, 26, 14, 19, 5, 35, 13};
inline constexpr int MIXER_STEPS[16] = {0, 5, 10, 10, 19, 9, 10, 25, 17, 10, 8, 16, 13, 6, 3, -8};
inline constexpr int AUTO = -1;        // the tuner's own automatic gain
inline constexpr int MOST_GAIN = 496;  // 49.6 dB, its highest

// The LNA's and the mixer's steps for a gain asked for, and the gain they make: the first at or above it, or the most.
struct Steps {
  uint8_t lna = 0, mix = 0;
  int total = 0;
};
inline Steps steps_for(int tenths) {
  Steps s;
  for (int i = 0; i < 15; ++i) {
    if (s.total >= tenths) break;
    s.total += LNA_STEPS[++s.lna];
    if (s.total >= tenths) break;
    s.total += MIXER_STEPS[++s.mix];
  }
  return s;
}

// Every gain the tuner can be set to, lowest first: 0, 0.9, 1.4 ... 49.6 dB.
inline const std::vector<int> &gains() {
  static const std::vector<int> all = [] {
    std::vector<int> g;
    for (int asked = 0; asked <= MOST_GAIN; ++asked) {
      const int got = steps_for(asked).total;
      if (got <= MOST_GAIN && (g.empty() || g.back() != got)) g.push_back(got);
    }
    return g;
  }();
  return all;
}

// The gain the tuner gives for one asked for (automatic stays automatic).
inline int snapped(int tenths) {
  if (tenths < 0) return AUTO;
  for (int g : gains())
    if (g >= tenths) return g;
  return gains().back();
}

// A step of the page's arrows from a gain, down (dir < 0) or up: to the next the tuner has, held at either end. From
// automatic, down starts from the top and up stays at the top.
inline int stepped(int tenths, int dir) {
  const std::vector<int> &g = gains();
  if (tenths < 0) return g.back();
  const int now = snapped(tenths);
  const auto at = std::find(g.begin(), g.end(), now);
  if (dir < 0) return at == g.begin() ? *at : *(at - 1);
  return at + 1 == g.end() ? *at : *(at + 1);
}

// "Automatic" or "49.6 dB".
inline std::string gain_words(int tenths) {
  if (tenths < 0) return "Automatic";
  char t[16];
  std::snprintf(t, sizeof(t), "%d.%d dB", tenths / 10, tenths % 10);
  return t;
}

// ---------------------------------------------------------------- powers

// The demodulator's powers (modes.h Powers): half the sum of I and Q squared, each measured from the middle of its
// byte, so a full-scale sample is 127.5 squared, about 16256.
inline constexpr float FULL_SCALE = 16256.0f;
// A power in decibels below full scale ("dBFS"): 0 the loudest the stick can tell, -40 a whisper. None at all reads
// as -60, the bottom of every scale on the page.
inline constexpr float QUIETEST_DB = -60.0f;
inline float dbfs(uint32_t power) {
  if (power == 0) return QUIETEST_DB;
  return std::max(QUIETEST_DB, 10.0f * std::log10((float) power / FULL_SCALE));
}

// ---------------------------------------------------------------- each second

// The radio's counts at one moment, as radio.h Stats gives them: most only ever grow.
struct Snapshot {
  uint32_t ms = 0;
  uint64_t samples = 0;
  uint32_t preambles = 0;  // starts of a message found in the noise
  uint32_t messages = 0;   // messages whose checksum passed
  uint32_t rejected = 0;   // starts of a message whose checksum failed
  uint32_t unknown = 0;    // messages that passed but were of no use (an address never heard by itself)
  uint32_t noise = 0;      // the noise floor now, in powers
  uint32_t peak = 0, mean = 0;  // the strongest message of the last second and the mean of them, 0 for none
};

// What the radio heard between two snapshots, a second or so apart: rates a second, and powers in dBFS.
struct Second {
  float samples = 0, preambles = 0, messages = 0, rejected = 0, unknown = 0;
  float noise_db = QUIETEST_DB;
  bool heard = false;  // a message came, so peak_db and mean_db say something
  float peak_db = QUIETEST_DB, mean_db = QUIETEST_DB;
  // Set by the page, not by between(): the gain, the aircraft an exchange listed nearby and of those the ones heard
  // (online -1 while no exchange has answered), the farthest aircraft placed, and a mark made this second.
  int gain = 0;
  int online = -1, online_heard = 0;
  float farthest_nm = -1;
  bool mark = false;
};
inline Second between(const Snapshot &a, const Snapshot &b) {
  Second s;
  const float seconds = (b.ms - a.ms) / 1000.0f;
  // A count that went back (a radio started afresh) counts nothing that second.
  auto rate = [&](uint64_t from, uint64_t to) {
    return seconds > 0 && to >= from ? (float) (to - from) / seconds : 0.0f;
  };
  s.samples = rate(a.samples, b.samples);
  s.preambles = rate(a.preambles, b.preambles);
  s.messages = rate(a.messages, b.messages);
  s.rejected = rate(a.rejected, b.rejected);
  s.unknown = rate(a.unknown, b.unknown);
  s.noise_db = dbfs(b.noise);
  s.heard = b.peak > 0;
  s.peak_db = dbfs(b.peak);
  s.mean_db = dbfs(b.mean);
  return s;
}

// The last minute, a second each, oldest first.
class History {
 public:
  static constexpr size_t SECONDS = 60;
  void add(const Second &s) {
    if (seconds_.size() == SECONDS) seconds_.erase(seconds_.begin());
    seconds_.push_back(s);
  }
  void clear() { seconds_.clear(); }
  size_t size() const { return seconds_.size(); }
  const Second &at(size_t i) const { return seconds_[i]; }
  const Second *last() const { return seconds_.empty() ? nullptr : &seconds_.back(); }
  float most_messages() const {
    float most = 0;
    for (const Second &s : seconds_) most = std::max(most, s.messages);
    return most;
  }
  // The messages of the whole minute, and a second's on average.
  float messages() const {
    float sum = 0;
    for (const Second &s : seconds_) sum += s.messages;
    return sum;
  }
  // The noise floor's lowest and highest in the minute; both QUIETEST_DB with nothing yet.
  void noise_range(float &low, float &high) const {
    low = high = QUIETEST_DB;
    for (size_t i = 0; i < seconds_.size(); ++i) {
      const float n = seconds_[i].noise_db;
      if (i == 0 || n < low) low = n;
      if (i == 0 || n > high) high = n;
    }
  }
  // The strongest message of the minute, and whether there was one.
  bool loudest(float &db) const {
    bool any = false;
    db = QUIETEST_DB;
    for (const Second &s : seconds_)
      if (s.heard && (!any || s.peak_db > db)) {
        db = s.peak_db;
        any = true;
      }
    return any;
  }

 private:
  std::vector<Second> seconds_;
};

// A bar's height for the noise chart, out of `room`: the noise between the minute's lowest less a dB and its highest
// plus one, so a change of a dB or two can be seen; at least a sliver.
inline int noise_bar(float db, float low, float high, int room) {
  const float bottom = low - 1.0f, top = high + 1.0f;
  const float share = (db - bottom) / (top - bottom);
  return std::max(1, std::min(room, (int) std::lround(share * room)));
}

// A rate as the page writes it: "0", "0.4", "12".
inline std::string rate_words(float per_second) {
  char t[16];
  if (per_second < 0.05f) return "0";
  if (per_second < 10) std::snprintf(t, sizeof(t), "%.1f", per_second);
  else std::snprintf(t, sizeof(t), "%.0f", per_second);
  return t;
}
// A power in dBFS as the page writes it: "-17.3 dBFS"; the minus a true one (U+2212).
inline std::string db_words(float db) {
  char t[24];
  std::snprintf(t, sizeof(t), "%s%.1f dBFS", db < -0.05f ? "\xE2\x88\x92" : "", std::fabs(db));
  return t;
}
// Two powers as a range: "−18.1 to −16.4 dBFS".
inline std::string range_words(float low, float high) {
  std::string from = db_words(low);
  from.resize(from.size() - 5);  // " dBFS"
  return from + " to " + db_words(high);
}
// A difference in dB: "12.4 dB".
inline std::string over_words(float db) {
  char t[16];
  std::snprintf(t, sizeof(t), "%.1f dB", std::max(0.0f, db));
  return t;
}

// ---------------------------------------------------------------- set against an exchange

// What the radio could hear: the aircraft an exchange (adsb.fi or adsb.lol) lists within REACH_NM of the place, in the
// air (an aircraft on the ground is seldom heard far off), set against those the radio heard in the last minute. Many
// listed and none heard is a deaf radio; none listed is an empty sky.
constexpr int REACH_NM = 100;
constexpr uint32_t ASK_EVERY_MS = 30000;  // the exchange asked this often, and only while the page is open
constexpr int BANDS = 3;
inline constexpr int BAND_NM[BANDS] = {25, 50, REACH_NM};
struct Online {
  uint32_t address = 0;
  float nm = 0;
};
struct Coverage {
  int online[BANDS] = {}, heard[BANDS] = {};
};
// `heard` the addresses heard, in any order.
inline Coverage cover(const std::vector<Online> &online, std::vector<uint32_t> heard) {
  std::sort(heard.begin(), heard.end());
  Coverage c;
  for (const Online &o : online) {
    const bool got = std::binary_search(heard.begin(), heard.end(), o.address);
    for (int b = 0; b < BANDS; ++b)
      if (o.nm <= BAND_NM[b]) {
        ++c.online[b];
        if (got) ++c.heard[b];
      }
  }
  return c;
}
// "3 of 14", or "-" with none listed.
inline std::string of_words(int heard, int online) {
  if (online <= 0) return online == 0 ? "None up" : "-";
  return std::to_string(heard) + " of " + std::to_string(online);
}
// A hex address as an exchange writes it ("a1b2c3"), as a number; 0 for one made up (TIS-B's "~") or not hex.
inline uint32_t address_of(const std::string &hex) {
  if (hex.size() != 6) return 0;
  uint32_t a = 0;
  for (char c : hex) {
    const int d = c >= '0' && c <= '9'   ? c - '0'
                  : c >= 'a' && c <= 'f' ? c - 'a' + 10
                  : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                         : -1;
    if (d < 0) return 0;
    a = a << 4 | (uint32_t) d;
  }
  return a;
}

// ---------------------------------------------------------------- before and after a mark

// The seconds since the page opened or since the last mark, summed: what the page sets side by side when something is
// changed (the gain, the stick's place, an antenna). Averages over a minute or more mean far more than one second.
struct Tally {
  int seconds = 0;
  double noise_db = 0, messages = 0;
  int gain = 0;
  bool mixed_gain = false;  // the gain changed within it
  int online_seconds = 0;   // seconds with an exchange's list, and those listed and heard over them
  double online = 0, online_heard = 0;
  float farthest_nm = -1;
  void add(const Second &s) {
    if (seconds && s.gain != gain) mixed_gain = true;
    gain = s.gain;
    ++seconds;
    noise_db += s.noise_db;
    messages += s.messages;
    if (s.online > 0) {
      ++online_seconds;
      online += s.online;
      online_heard += s.online_heard;
    }
    farthest_nm = std::max(farthest_nm, s.farthest_nm);
  }
  float noise() const { return seconds ? (float) (noise_db / seconds) : QUIETEST_DB; }
  float rate() const { return seconds ? (float) (messages / seconds) : 0.0f; }
  // The share of the aircraft listed that were heard, 0 to 1; -1 with no list.
  float heard_share() const { return online > 0 ? (float) (online_heard / online) : -1.0f; }
};

class Trial {
 public:
  void add(const Second &s) { now_.add(s); }
  // A mark: what came before is kept to compare with what comes after.
  void mark() {
    before_ = now_;
    now_ = Tally{};
    marked_ = true;
  }
  void clear() { *this = Trial{}; }
  bool marked() const { return marked_; }
  const Tally &before() const { return before_; }
  const Tally &now() const { return now_; }

 private:
  Tally before_, now_;
  bool marked_ = false;
};

// A tally's cells for the page's table, in its columns' order: the gain, the noise, messages a second, the share of the
// listed aircraft heard, and the farthest placed.
constexpr int COLUMNS = 5;
inline constexpr const char *COLUMN_NAMES[COLUMNS] = {"Gain", "Noise", "Messages", "Heard", "Farthest"};
struct Cells {
  std::string text[COLUMNS];
  bool better[COLUMNS] = {};  // better than the tally it is set against
};
inline Cells cells(const Tally &t, const Tally *against = nullptr) {
  Cells c;
  char b[32];
  if (!t.seconds) {
    for (auto &x : c.text) x = "-";
    return c;
  }
  const std::string gain = gain_words(t.gain);
  c.text[0] = t.mixed_gain ? "Mixed" : t.gain < 0 ? "Auto" : gain.substr(0, gain.size() - 3);  // less " dB"
  std::snprintf(b, sizeof(b), "%s%.1f", t.noise() < -0.05f ? "\xE2\x88\x92" : "", std::fabs(t.noise()));
  c.text[1] = b;
  c.text[2] = rate_words(t.rate());
  if (t.heard_share() < 0) c.text[3] = "-";
  else {
    std::snprintf(b, sizeof(b), "%d %%", (int) std::lround(100 * t.heard_share()));
    c.text[3] = b;
  }
  if (t.farthest_nm < 0) c.text[4] = "-";
  else {
    std::snprintf(b, sizeof(b), "%d NM", (int) std::lround(t.farthest_nm));
    c.text[4] = b;
  }
  if (against && against->seconds) {
    // A noise floor half a dB lower, more messages, more of the listed aircraft heard, and farther: better.
    c.better[1] = t.noise() < against->noise() - 0.5f;
    c.better[2] = t.rate() > against->rate() * 1.1f && t.rate() - against->rate() >= 0.1f;
    c.better[3] =
        t.heard_share() >= 0 && against->heard_share() >= 0 && t.heard_share() > against->heard_share() + 0.05f;
    c.better[4] = t.farthest_nm > against->farthest_nm + 1;
  }
  return c;
}
// How long a tally ran: "45 s", "3:05", "1:02:00".
inline std::string duration_words(int seconds) {
  char b[24];
  if (seconds < 60) std::snprintf(b, sizeof(b), "%d s", seconds);
  else if (seconds < 3600) std::snprintf(b, sizeof(b), "%d:%02d", seconds / 60, seconds % 60);
  else std::snprintf(b, sizeof(b), "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
  return b;
}

}  // namespace sky::hearing
