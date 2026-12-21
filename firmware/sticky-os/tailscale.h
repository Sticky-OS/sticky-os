// ---------------------------------------------------------------- tailscale
//
// Experimental: the board as a node on your tailnet, through MicroLink
// (firmware/libraries/MicroLink, an unofficial Tailscale-compatible client).
// Off unless tailscale.enabled. With tailscale.auth_key the board joins by
// itself; without one, Tailscale gives a login link and the QR codes app
// shows it: scan it, approve, and the board is on the tailnet (it keeps its
// node key, so this happens once). It runs only while the board is awake
// and on WiFi: asleep, the board is off the tailnet.
//
// "Tailscale links": tsHttpGet() fetches http://<tailnet machine>[:port]/path
// over the tunnel, by the machine's short name, its MagicDNS name or its
// 100.x.y.z address (looked up in the tailnet's peer list, not DNS).
#pragma once
#include <Arduino.h>

void tsBegin();          // setup(): reads the settings; starts the task if enabled
bool tsEnabled();        // tailscale.enabled
bool tsConnected();      // on the tailnet now
String tsStatus();       // "off", "waiting for WiFi", "connecting", "auth key rejected", "100.x.y.z"

// The login link while Tailscale waits for one (no auth key); false otherwise.
bool tsLoginUrl(char *out, size_t cap);
// True once after the login link appeared or went: the loop redraws (loop()).
bool tsTakeScreenChange();

// Dev command (the serial port): "status", or "get <url>".
void tsDevCommand(const String &args);

// True if url is http:// and its host is a machine on the tailnet.
bool tsIsTailnetUrl(const char *url);

// GET url over the tunnel. body: the response body, up to maxBody bytes.
// false: not connected, not a tailnet machine, or no answer (error says which).
bool tsHttpGet(const char *url, int &status, String &body, String &error,
               size_t maxBody = 16384, uint32_t timeoutMs = 10000);
