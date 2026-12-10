#include "card.h"

#include <Arduino.h>

#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#include "pins.h"

static sdmmc_card_t *card;
static unsigned generation;
// The slot's switch bounces as a card slides in or out: every change is counted and timed here, so a
// card is mounted only once the switch has been still a while, and one swapped between two calls is
// mounted afresh rather than used through the old handle.
static volatile uint32_t switchChanges, switchAt;
static uint32_t mountedAtChange;
static const uint32_t SETTLE_MS = 500;
static void IRAM_ATTR onSwitch() { switchChanges++, switchAt = millis(); }
bool cardSettling() { return switchChanges && millis() - switchAt < SETTLE_MS; }

bool cardIn() { return digitalRead(PIN_SD_DETECT) == LOW; }
unsigned cardGeneration() { return generation; }

bool cardMount() {
  static bool watching;
  if (!watching) {
    pinMode(PIN_SD_DETECT, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_SD_DETECT), onSwitch, CHANGE);
    watching = true;
  }
  if (card && switchChanges != mountedAtChange) {  // out and in again since it was mounted: that handle is stale
    esp_vfs_fat_sdcard_unmount(CARD_ROOT, card);
    card = nullptr;
    Serial.println("card: swapped: mounting it again");
  }
  if (!cardIn()) {
    if (card) {  // taken out: let go of it, so the next one mounts cleanly
      esp_vfs_fat_sdcard_unmount(CARD_ROOT, card);
      card = nullptr;
      Serial.println("card: taken out");
    }
    return false;
  }
  if (card) return true;
  if (cardSettling()) return false;  // still going in: try again on the next call
  // The screen already set up SPI2; the card is one more device on it.
  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = SPI2_HOST;
  sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot.gpio_cs = (gpio_num_t)PIN_SD_CS;
  slot.host_id = SPI2_HOST;
  esp_vfs_fat_sdmmc_mount_config_t mount = {};
  mount.max_files = 8;  // Books: the book, its text, contents and cover while it's first opened, and the library's own
  esp_err_t err = esp_vfs_fat_sdspi_mount(CARD_ROOT, &host, &slot, &mount, &card);
  if (err != ESP_OK) {
    card = nullptr;
    Serial.printf("card: mount failed: %s\n", esp_err_to_name(err));
    return false;
  }
  mountedAtChange = switchChanges;
  generation++;
  Serial.printf("card: mounted, %llu MB\n", (unsigned long long)card->csd.capacity * card->csd.sector_size / (1024 * 1024));
  return true;
}
