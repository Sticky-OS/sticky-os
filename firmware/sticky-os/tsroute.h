// Which way a connection goes when the board is on a tailnet: the part with no Arduino in it
// (tested on a computer: firmware/test/tsroute). netclient.h does the connecting.
#pragma once
#include <stddef.h>
#include <stdint.h>

// 100.64.0.0/10, host byte order: a tailnet machine's address.
bool tsIsTailnetIp(uint32_t ip);
// "homeserver.tail1234.ts.net": a machine's full name on a tailnet (its own, or a public Funnel).
bool tsIsTailnetName(const char *host);
// "homeserver": no dots, so a machine on this network or on the tailnet.
bool tsIsShortName(const char *host);

// May this connection go the normal way, outside the tunnel? With TLS always: the certificate is
// checked against the name asked for. Without it, never to a tailnet name or address: on the
// internet *.ts.net leads to Tailscale's public relays and 100.64/10 to whoever has it there, and
// a token or password would go to them readable. ip: 0 when not looked up yet.
bool tsMayGoDirect(bool tls, const char *host, uint32_t ip);

// A short name says nothing about where the machine is: "homeserver" away from home can be anyone's.
// So the board keeps a list of those it has looked up on the tailnet: "+homeserver -printer " (on it,
// not on it). A name once on the tailnet stays so: a machine missing from the list for a moment must
// not send a token the other way.
enum TsKnown { TS_NAME_UNKNOWN, TS_NAME_TAILNET, TS_NAME_LOCAL };
TsKnown tsKnown(const char *list, const char *name);
// Notes a name; the oldest make room. False: nothing changed.
bool tsRemember(char *list, size_t cap, const char *name, bool tailnet);
// May a short name be used without TLS outside the tunnel? on: Tailscale is switched on.
bool tsShortMayGoDirect(TsKnown known, bool on);

// A board's name as a machine's name: lower case letters, digits and single hyphens ("Studio Mac":
// "studio-mac"), at most 63; "sticky" when nothing is left.
void tsNameFrom(const char *name, char *out, size_t cap);
