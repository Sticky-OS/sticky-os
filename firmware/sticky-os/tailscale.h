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
// The apps reach the tailnet through netclient.h, which asks tsTunnelTo().
#pragma once
#include <Arduino.h>

void tsBegin();          // setup(): reads the settings; starts the task if enabled
void tsLogout();         // leaves, and forgets the login; restart the board after it
time_t tsLoginEnds();    // when the login expires; 0: it doesn't, or not known
bool tsHasKey();         // an auth key is set, so no login by QR code
void tsSet(bool on);     // the switch in Settings: joins or leaves now (the caller keeps the setting)
bool tsEnabled();        // switched on
bool tsUsed();           // on, or was once: tailscale.enabled is set, whatever to
bool tsConnected();      // on the tailnet now
String tsStatus();       // for the log: "off", "waiting for WiFi", "connecting", "auth key rejected", "100.x.y.z"

// What Settings and the status bar show.
enum TsShown { TS_SHOWN_OFF, TS_SHOWN_NO_WIFI, TS_SHOWN_CONNECTING, TS_SHOWN_LOGIN, TS_SHOWN_KEY_REFUSED, TS_SHOWN_FAILED, TS_SHOWN_UP };
TsShown tsShown();
String tsAddress();      // "100.x.y.z", "" when not on the tailnet
String tsHostName();     // the board's name there: as the tailnet gave it ("sticky-1"), else as asked for

// The address (host byte order) to connect to for `host` through the tunnel, which is then up to
// that machine; 0: not a machine on the tailnet, or not reachable that way. May wait: for the board
// to join (8 s at most) and for the machine to answer (6 s).
uint32_t tsTunnelTo(const char *host);

// May `host` be reached without TLS outside the tunnel? Not a tailnet name, nor a short name that is
// (or may be) a tailnet machine's (tsroute.h).
bool tsPlainMayGoDirect(const char *host);
void tsNamesLoad();  // setup(), before the first connection: the short names known so far
void tsNamesSave();  // loop(): keeps new ones (it writes flash, so not from an app's task)

// The login link while Tailscale waits for one (no auth key); false otherwise.
bool tsLoginUrl(char *out, size_t cap);
// True once after the login link appeared or went: the loop redraws (loop()).
bool tsTakeScreenChange();

// Dev command (the serial port): "status", or "get <url>".
void tsDevCommand(const String &args);
