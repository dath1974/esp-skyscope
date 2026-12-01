#pragma once
// What the radio's samples look like, for the Spectrum tab of the radio's page (radiopage.cpp): the 2 MHz around
// 1090 MHz split into frequencies (an FFT, averaged), from which the page draws a line and a waterfall; and how much
// of the stick's range its samples use, and how many hit its ends.
//
// Interference shows plainly here. A clock or a switching supply nearby is a narrow line standing above the rest (a
// spur); noise from everywhere at once lifts the whole floor. ADS-B itself is short bursts spread across the middle.
// Plain C++, so the host tests can try it; radio.cpp feeds it while the page is open.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sky::spectrum {

constexpr int BINS = 256;          // frequencies across the 2 MHz: 7.8 kHz each
constexpr float CENTER_MHZ = 1090.0f, SPAN_MHZ = 2.0f;
constexpr int LEVELS = 32;         // the samples' levels, from silence to the stick's ends
constexpr float QUIETEST_DB = -100.0f;

// An FFT in place over n complex points, n a power of two: radix 2, decimation in time.
inline void fft(std::complex<float> *x, int n) {
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(x[i], x[j]);
  }
  for (int len = 2; len <= n; len <<= 1) {
    const float angle = -2.0f * 3.14159265358979f / (float) len;
    const std::complex<float> step(std::cos(angle), std::sin(angle));
    for (int i = 0; i < n; i += len) {
      std::complex<float> w(1.0f, 0.0f);
      for (int k = 0; k < len / 2; ++k) {
        const std::complex<float> a = x[i + k], b = x[i + k + len / 2] * w;
        x[i + k] = a + b;
        x[i + k + len / 2] = a - b;
        w *= step;
      }
    }
  }
}

// A frequency on the line (its bin, 0 the lowest) in MHz.
inline float mhz_of(int bin) { return CENTER_MHZ + (bin - BINS / 2) * SPAN_MHZ / BINS; }

// Each bin's power, averaged over as many FFTs as are fed, in dBFS: a tone as loud as the stick can tell is 0.
class Analyzer {
 public:
  Analyzer() {
    // A Hann window, so a strong tone does not smear across the line.
    float sum = 0;
    for (int i = 0; i < BINS; ++i) {
      window_[i] = 0.5f - 0.5f * std::cos(2.0f * 3.14159265358979f * i / (BINS - 1));
      sum += window_[i];
    }
    full_scale_ = 127.5f * sum;
    full_scale_ *= full_scale_;
    clear();
  }
  // I/Q pairs (bytes around 127.5), as the stick hands them over: up to `most` whole FFTs taken from their start.
  void add(const uint8_t *iq, size_t pairs, int most) {
    for (int f = 0; f < most && (size_t) (f + 1) * BINS <= pairs; ++f) {
      const uint8_t *p = iq + 2 * (size_t) f * BINS;
      for (int i = 0; i < BINS; ++i)
        points_[i] = std::complex<float>((p[2 * i] - 127.5f) * window_[i], (p[2 * i + 1] - 127.5f) * window_[i]);
      fft(points_, BINS);
      // The FFT has the middle frequency first: turned so that the lowest comes first and 1090 MHz is in the middle.
      for (int k = 0; k < BINS; ++k) sums_[(k + BINS / 2) % BINS] += std::norm(points_[k]);
      ++count_;
    }
  }
  int count() const { return count_; }
  // The averaged line in dBFS, lowest frequency first; the sums started again.
  void take(float *out) {
    for (int i = 0; i < BINS; ++i) {
      const double p = count_ ? sums_[i] / count_ / full_scale_ : 0;
      out[i] = p > 0 ? std::max(QUIETEST_DB, (float) (10.0 * std::log10(p))) : QUIETEST_DB;
    }
    clear();
  }
  void clear() {
    std::fill(std::begin(sums_), std::end(sums_), 0.0);
    count_ = 0;
  }

 private:
  float window_[BINS];
  float full_scale_ = 1;
  double sums_[BINS];
  int count_ = 0;
  std::complex<float> points_[BINS];
};

// The floor of a line: its median, which a few spurs and bursts cannot move.
inline float floor_of(const float *line) {
  std::vector<float> sorted(line, line + BINS);
  std::nth_element(sorted.begin(), sorted.begin() + BINS / 2, sorted.end());
  return sorted[BINS / 2];
}

// The strongest bin above the floor, away from the middle: the stick has a spike of its own at its center frequency
// (its DC offset), which is no interference.
struct Spur {
  int bin = -1;
  float over_db = 0;
};
constexpr int DC_BINS = 2;  // either side of the middle, left out
inline Spur strongest_spur(const float *line, float floor) {
  Spur s;
  for (int i = 0; i < BINS; ++i) {
    if (std::abs(i - BINS / 2) <= DC_BINS) continue;
    if (s.bin < 0 || line[i] - floor > s.over_db) {
      s.bin = i;
      s.over_db = line[i] - floor;
    }
  }
  return s;
}

// The waterfall's color for a power `over` dB above the floor: the background at the floor and under, rising
// through the accent at +12 dB to white at +24 and over. Colors are 0xRRGGBB.
constexpr float HEAT_ACCENT_DB = 12.0f, HEAT_WHITE_DB = 24.0f;
inline uint32_t heat(float over, uint32_t ground, uint32_t accent) {
  auto mix = [](uint32_t a, uint32_t b, float t) {
    t = std::max(0.0f, std::min(1.0f, t));
    uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
      const float ca = (float) ((a >> shift) & 0xFF), cb = (float) ((b >> shift) & 0xFF);
      out |= (uint32_t) std::lround(ca + (cb - ca) * t) << shift;
    }
    return out;
  };
  if (over <= HEAT_ACCENT_DB) return mix(ground, accent, over / HEAT_ACCENT_DB);
  return mix(accent, 0xFFFFFF, (over - HEAT_ACCENT_DB) / (HEAT_WHITE_DB - HEAT_ACCENT_DB));
}

// How loud the samples are: how many fall at each level (the larger of I's and Q's distance from the middle, in 32
// steps of 4 out of 127.5), and how many hit an end of the stick's range (a byte of 0 or 255), clipped. A gain too
// high clips the strongest messages and lifts the noise until the weak ones drown; too low, and the weak ones are
// lost under the stick's own noise.
struct Levels {
  uint64_t bins[LEVELS] = {};
  uint64_t samples = 0, clipped = 0;
  void add(const uint8_t *iq, size_t pairs) {
    for (size_t i = 0; i < pairs; ++i) {
      const uint8_t a = iq[2 * i], b = iq[2 * i + 1];
      const int da = a >= 128 ? a - 128 : 127 - a, db = b >= 128 ? b - 128 : 127 - b;  // 0 to 127
      ++bins[std::max(da, db) / 4];
      if (a == 0 || a == 255 || b == 0 || b == 255) ++clipped;
    }
    samples += pairs;
  }
  void clear() { *this = Levels{}; }
  // Of every sample, in percent.
  float clipped_percent() const { return samples ? 100.0f * (float) clipped / (float) samples : 0.0f; }
  // The level that this share of the samples stay at or under, as a percent of the stick's range.
  int percentile(double share) const {
    if (!samples) return 0;
    const uint64_t want = (uint64_t) std::ceil(share * (double) samples);
    uint64_t seen = 0;
    for (int i = 0; i < LEVELS; ++i) {
      seen += bins[i];
      if (seen >= want) return (int) std::lround(100.0 * (i + 1) / LEVELS);
    }
    return 100;
  }
  int typical() const { return percentile(0.5); }         // the median
  int strongest() const { return percentile(0.9999); }   // all but the odd one in ten thousand
};

// A level's bar out of `room`, on a scale of counts by their logarithm: the rare loud samples are a sliver, not
// nothing, beside the many quiet ones.
inline int level_bar(uint64_t count, uint64_t most, int room) {
  if (!count || !most) return 0;
  const double share = std::log10(1.0 + (double) count) / std::log10(1.0 + (double) most);
  return std::max(1, std::min(room, (int) std::lround(share * room)));
}

}  // namespace sky::spectrum
