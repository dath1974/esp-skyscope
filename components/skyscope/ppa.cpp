// The P4's graphics hardware (the PPA) is kept from turning the picture. ESP-IDF 5.5's driver can wait forever for a
// turn of 90 or 270 degrees to end, with the frame going out to the glass meanwhile: the Skyscope froze within minutes
// of its start, until the watchdog restarted it (https://github.com/espressif/esp-idf/issues/19096, mended in ESP-IDF
// 6.1.1). LVGL asks for the hardware once, at its setup, and turns the picture in the program when it is refused: the
// linker sends that one request here (__init__.py, --wrap). Take both away once ESPHome builds with an ESP-IDF that has
// the fix.
#include "esphome/core/defines.h"
#ifdef USE_ESP32_VARIANT_ESP32P4
#include "driver/ppa.h"

extern "C" esp_err_t __wrap_ppa_register_client(const ppa_client_config_t *config, ppa_client_handle_t *client) {
  return ESP_ERR_NOT_SUPPORTED;
}
#endif
