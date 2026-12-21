// ---------------------------------------------------------------- tlsmem
//
// Where mbedTLS's memory comes from, for every TLS connection on the board
// (weather, calendar, updates, Home Assistant, MQTT, Tailscale's relay).
// The core allocates it in internal RAM; a connection holds ~40 KB of it,
// in blocks of up to 16 KB, so a few at once can starve the screen, WiFi
// and the rest. tlsMemBegin() sends it to PSRAM instead (falling back to
// internal RAM if PSRAM is ever full). Call it first thing in setup().
#pragma once
#include <Arduino.h>

void tlsMemBegin();
// Live and peak bytes, internal and PSRAM (the "tls mem" and "ts mem" commands).
void tlsMemStats(int32_t &liveInternal, int32_t &peakInternal, int32_t &livePsram, int32_t &peakPsram);
// Dev command (serial): "mem", "mode psram|internal" (until a restart), "test <host>" (a TLS handshake, timed).
void tlsDevCommand(const String &args);
