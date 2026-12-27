# Vendored drivers

Copied from Seeed's code, MIT (see LICENSE), and kept as close to it as we can:

- the e-paper panel component (SSD1677 / SSD2677 / UC8179), from
  https://github.com/limengdu/reterminal_sticky_handwriting_pad, commit c01e2d6;
- the GT911 touch driver and app_debug_log.h, from Seeed's
  https://github.com/Seeed-Projects/sticky-esp-idf-dashboard, commit 1a28b2a.
  Its reset holds INT low 60 ms before letting go, which the controller needs
  before it reports touches; the older copy skipped that and never saw one. They use ESP-IDF
APIs only (spi_master, i2c_master), which arduino-esp32 3.x ships.

Changed here since (CONTRIBUTING.md says how a change gets in):

- the GT911 driver reads each touch point's track id from that point's own bytes (8 bytes a
  point from 0x814F: id, x, y, size), as Linux's `goodix.c` does, so a second finger can be
  told from the first. Draw needs it; every app's touch goes through it.
- from Seeed's https://github.com/Seeed-Projects/sticky-esp-idf-peripherals
  (commit 2c43a26), `seeed_epaper_panel_set_external_temperature()` (and `_clear_`): the
  SSD2677 picks its waveforms for the board's SHT40 reading instead of its own sensor.
  Not yet tried on an SSD2677 board (ours have SSD1677s); it only runs on one.
