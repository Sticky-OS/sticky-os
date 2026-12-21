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

// A board's name as a machine's name: lower case letters, digits and single hyphens ("Studio Mac":
// "studio-mac"), at most 63; "sticky" when nothing is left.
void tsNameFrom(const char *name, char *out, size_t cap);
