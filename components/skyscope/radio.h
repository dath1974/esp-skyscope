#pragma once
// The Skyscope's own radio: an RTL-SDR stick on the board's USB port (rtlsdr.h), listening at 1090 MHz. Three tasks on
// the worker's core (core 0), all above the worker so a tile decode cannot make the radio fall behind:
//
// - "usb": ESP-IDF's USB host library, which finds the stick when it is plugged in.
// - "radio": opens and tunes the stick, then keeps its bulk transfers coming, each one's bytes copied into a stream
//   buffer in PSRAM (half a second of samples) and the transfer sent again. A stick pulled out is waited for again.
// - "demod": takes the samples from the buffer, finds the messages in them (modes.h) and adds them to the aircraft
//   (adsb.h).
//
// The worker asks for the aircraft as it would ask an exchange (settings.h RADIO), and the web page for how the radio is
// doing (stats()). Neither waits on the radio for more than the copy.
#ifdef USE_SKYSCOPE_RADIO
#include <freertos/FreeRTOS.h>
#include <freertos/stream_buffer.h>
#include <freertos/task.h>
#include <usb/usb_host.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "adsb.h"
#include "feed.h"
#include "modes.h"
#include "rtlsdr.h"
#include "spectrum.h"

namespace esphome::skyscope {

class Radio {
 public:
  struct Config {
    int gain_tenths = 496;  // the tuner's gain in tenths of a dB; negative for its own automatic gain
    int ppm = 0;            // the stick's crystal, off by this many parts a million
  };
  // How the radio is doing, for /api/status.
  struct Stats {
    std::string state;      // what it is doing, in words
    bool streaming = false;
    const char *tuner = "none";
    int gain_tenths = 0;
    float samples_per_s = 0, messages_per_s = 0;
    uint32_t messages = 0, mended = 0, rejected = 0, unknown = 0;
    uint32_t positions = 0, bad_positions = 0;
    uint64_t dropped_bytes = 0;  // samples lost because the demodulator fell behind
    uint32_t transfer_errors = 0;
    uint32_t noise = 0;          // the demodulator's noise floor, in modes::Powers units
    uint32_t planes = 0, placed = 0;
    // For the radio's page (hearing.h): samples and starts of a message so far, and the strongest message of the last
    // whole second and the mean of them, in modes::Powers units (0 for none).
    uint64_t samples = 0;
    uint32_t preambles = 0;
    uint32_t signal_peak = 0, signal_mean = 0;
  };

  // The tasks started; the stick is opened whenever one is plugged in.
  void start(const Config &config);
  // Before a restart: the stream stopped, the stick closed and the port switched off, waited for a moment. A restart
  // with the stick's transfers still in flight hung until the chip's watchdog reset it, and the firmware just
  // installed was thrown away for it.
  void stop();
  // Listening: a stick streaming, or a test's made-up messages coming in (hear).
  bool streaming() const { return streaming_ || simulated(); }
  // Made-up messages heard in the last few seconds (hear): the aircraft are credited as simulated meanwhile.
  bool simulated() const;
  std::string state();
  // The aircraft heard with a place in the last minute.
  std::vector<sky::feed::Flight> flights(uint32_t now);
  // The receiver's place (the Skyscope's): surface positions are worked out from it, and far-off ones thrown away.
  void set_reference(double lat, double lon);
  // The tuner's gain, in tenths of a dB (negative for its own): taken by the stick at once while it streams, and by
  // any stick opened after.
  void set_gain(int tenths) { want_gain_ = tenths; }
  // For the radio's page: the spectrum and the samples' levels (spectrum.h), worked out only while it wants them, as
  // they cost the demodulator a little. A line newer than `seq` copied into `line` (spectrum::BINS of them) and `seq`
  // moved on; the levels of the last whole second; and the aircraft heard by their own address in the last minute.
  void set_analyzing(bool on) { analyzing_ = on; }
  bool spectrum(uint32_t &seq, float *line);
  sky::spectrum::Levels levels();
  std::vector<uint32_t> heard();
  // Where the aircraft heard put the Skyscope (locate.h), and how many aircraft it has to go on.
  sky::locate::Fix fix(size_t &heard);
  Stats stats();
#ifdef SKYSCOPE_TEST_API
  // Messages a test made up, as if the stick had heard them (POST /api/test {"radio": [...]}, tools/screenshots.py
  // for the pictures, which never show a real sky): each written in hex and checked as a heard one is (modes.h
  // from_hex), then added to the aircraft. How many were taken.
  int hear(const std::vector<std::string> &messages);
#endif

 private:
  static void usb_main(void *arg);
  static void radio_main(void *arg);
  static void demod_main(void *arg);
  static void on_client_event(const usb_host_client_event_msg_t *msg, void *arg);
  static void on_stream(usb_transfer_t *t);

  void set_state(const std::string &words);
  void run_stick(uint8_t address);

  Config config_;
  usb_host_client_handle_t client_ = nullptr;
  StreamBufferHandle_t stream_ = nullptr;
  StaticStreamBuffer_t stream_struct_{};
  uint8_t *stream_storage_ = nullptr;

  std::atomic<int> new_address_{0};  // a device just plugged in, or 0
  std::atomic<bool> gone_{false};    // the stick open now was pulled out
  std::atomic<bool> streaming_{false};
  std::atomic<bool> stopping_{false}, stopped_{false};  // a restart coming (stop()), and the radio ready for it
  bool streamed_ = false;  // run_stick got the stick streaming (the radio task's own)
  std::atomic<int> in_flight_{0};
  std::atomic<uint64_t> bytes_{0}, dropped_{0};
  std::atomic<uint32_t> transfer_errors_{0};
  static constexpr int NO_GAIN = -1000;  // want_gain_ with no change asked for
  std::atomic<int> want_gain_{NO_GAIN};
  std::atomic<bool> analyzing_{false};
  std::atomic<uint32_t> heard_at_{0};  // millis() of the last made-up message (hear), 0 for none
  uint32_t heard_ = 0;                 // made-up messages taken, under lock_
  uint32_t last_bytes_at_ = 0;

  std::mutex lock_;  // the tracker, the counts and the state words
  sky::adsb::Tracker tracker_;
  sky::modes::Counts demod_counts_;
  uint32_t noise_ = 0;
  uint32_t signal_peak_ = 0, signal_mean_ = 0;  // of the last whole second's messages
  float spectrum_line_[sky::spectrum::BINS] = {};
  uint32_t spectrum_seq_ = 0;  // 0 for no line yet
  sky::spectrum::Levels levels_;
  std::string state_ = "Starting";
  const char *tuner_ = "none";
  int gain_ = 0;
  // For the rates in stats(): the counts the last time it was asked.
  uint32_t rate_at_ = 0;
  uint64_t rate_samples_ = 0;
  uint32_t rate_messages_ = 0;
  float samples_per_s_ = 0, messages_per_s_ = 0;
};

}  // namespace esphome::skyscope
#endif
