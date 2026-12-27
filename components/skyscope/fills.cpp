#include "esphome/core/defines.h"
#ifdef USE_ESP32_VARIANT_ESP32P4
// LVGL fills plain areas with the P4's graphics hardware where it can (from ESP-IDF 6.0 on), and that starved the panel:
// a fill only writes, as fast as the PSRAM takes it, and the panel's own reading of its frame came too late. The glass
// flashed, about once for every time the whole of it was drawn. __init__.py has the linker send LVGL's one call that
// takes the hardware up here, so the program fills as it draws the rest. Turning the picture (ESPHome's, on a board
// that lies on its side) stays with the hardware: it reads as much as it writes, and leaves the panel its turn.
extern "C" void __wrap_lv_draw_ppa_init() {}
#endif
