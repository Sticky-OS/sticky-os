// Sticky OS: the Kconfig choices for Espressif's elf_loader (vendored from
// the component registry, espressif/elf_loader 2.1.0, Apache-2.0), which
// Arduino can't read. Apps run from PSRAM, and an app may call nothing in the
// firmware by name: no libc or ESP-IDF symbol tables, only the API table it is
// handed (src/sdapp/sticky_app.h).
#pragma once
#include "sdkconfig.h"
#define CONFIG_ELF_LOADER 1
#define CONFIG_ELF_LOADER_BUS_ADDRESS_MIRROR 1
#define CONFIG_ELF_LOADER_LOAD_PSRAM 1
#define CONFIG_ELF_LOADER_CACHE_OFFSET 1
#define CONFIG_ELF_LOADER_NUMBER_SYMBOLS 4
#define ELF_LOADER_VER_MAJOR 2
#define ELF_LOADER_VER_MINOR 1
#define ELF_LOADER_VER_PATCH 0
