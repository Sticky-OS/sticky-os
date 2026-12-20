// The owner's Home Assistant (Settings: hass.url, hass.token) for the installed app on screen whose
// manifest asks for it ("needs": {"hass": true}; app interface v5). Its own task holds the websocket
// while that app is open and logs in itself, so the token never reaches the app. The loop hands the
// app what comes (sdapps.ino: STICKY_EV_HASS) and queues what it sends.
#pragma once
#include <stddef.h>
#include <stdint.h>

bool hassConfigured();        // an address and a token are set
void hassBegin();             // the app opened: connect (again, if it was)
void hassEnd();               // the app closed: let go of the connection
int hassSend(const char *json);              // 0 queued; -1 not logged in; -2 too long; -3 no memory
int hassState(char *why, uint32_t n);        // STICKY_HASS_*
// On the loop: true once after the connection changed since the last call.
bool hassStateChanged();
// On the loop: the oldest message not yet handed over (the caller frees it with hassFree), or null.
char *hassTake(size_t *len);
void hassFree(char *msg);
// Logged in, something came, and nothing more for quietMs: what was asked for has come (a timer wake's end).
bool hassSettled(uint32_t quietMs);
