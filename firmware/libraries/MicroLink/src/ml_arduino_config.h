/*
 * MicroLink's Kconfig settings for the Arduino build (which has no Kconfig).
 * firmware/tools/vendor-microlink.sh copies this into the library and makes
 * every MicroLink source file include it first.
 *
 * The values are what ESP-IDF 5.5's Kconfig resolves for MicroLink 2.3.0 with
 * these choices; the core's sdkconfig (esp32s3-libs 3.3.11) provides the
 * options they depend on (certificate bundle, rollback, IPv6 input hook).
 * Nothing personal: the auth key comes from the board's settings at run time.
 */
#pragma once
#include "sdkconfig.h"

#define CONFIG_ML_MAX_PEERS 16
#define CONFIG_ML_DERP_VERIFY_CERT 1
#define CONFIG_ML_DERP_REGION 4            /* Frankfurt; the control plane may move it */
#define CONFIG_ML_PRIORITY_PEER_IP ""
#define CONFIG_ML_NVS_MAX_PEERS 8           /* 92 bytes each in NVS: Sticky OS has only 20 KB of it */
#define CONFIG_ML_H2_BUFFER_SIZE_KB 512    /* PSRAM */
#define CONFIG_ML_JSON_BUFFER_SIZE_KB 512  /* PSRAM */
#define CONFIG_ML_PACKET_FILTER_ENFORCE 1
#define CONFIG_ML_FILTER_MAX_ENTRIES 4096
#define CONFIG_ML_UDP_RX_TASK_PRIO 7
#define CONFIG_ML_STOP_TIMEOUT_MS 30000
/* The core is built with errors-only logging; keep MicroLink's state lines.
 * ESP-IDF's CMake would pass LOG_LOCAL_LEVEL for this; here it is defined
 * before esp_log.h. Compiled in, but shown only after "ts log on". */
#define LOG_LOCAL_LEVEL 3
#define CONFIG_ML_LOG_LEVEL_INFO 1
#define CONFIG_ML_LOG_LEVEL 3
#define CONFIG_ML_WIFI_SSID ""
#define CONFIG_ML_WIFI_PASSWORD ""
#define CONFIG_ML_TAILSCALE_AUTH_KEY ""
#define CONFIG_ML_DEVICE_NAME "sticky"
#define CONFIG_ML_CTRL_HOST "controlplane.tailscale.com"
#define CONFIG_ML_CTRL_NOISE_PUBKEY_HEX ""

/* Internal RAM (Sticky OS keeps it for the screen, WiFi and TLS).
 * Task stacks measured on a board with 11 peers (ts mem): net_io ~2.9 KB,
 * derp_tx ~4.1 KB, coord ~6.8 KB, wg_mgr ~3.0 KB used.
 * net_io, derp_tx and coord never touch flash: their stacks go to PSRAM
 * (patch 01-psram-stacks). wg_mgr writes the peer cache to NVS, so it stays
 * internal, trimmed from 8 KB. */
#define ML_PSRAM_STACK_TASKS (ML_TASK_BIT_NET_IO | ML_TASK_BIT_DERP_TX | ML_TASK_BIT_COORD)
#define ML_TASK_WG_MGR_STACK (6 * 1024)
/* The control-plane task (handshakes, the tailnet map's JSON) and the
 * WireGuard manager share core 1 with Arduino's loop(), the UI. At their
 * upstream priorities (5, 7) a join held loop() up for ~750 ms. At loop()'s
 * own priority, FreeRTOS time-slices them: the UI keeps going, and they still
 * get the core whenever loop() waits (most of the time). */
#define ML_TASK_COORD_PRIO 1
#define ML_TASK_WG_MGR_PRIO 1
/* The DERP relay's sender runs on core 0 and does a TLS handshake (~1.5 s of
 * crypto) at a join: at its upstream 5 it starves Sticky OS's tasks there
 * (touch, the screen). At 1, below them. */
#define ML_TASK_DERP_TX_PRIO 1
