// ---------------------------------------------------------------- connections, by the tailnet or not
//
// NetPlain and NetSecure are WiFiClient and WiFiClientSecure that pick the way by themselves: a
// machine on the tailnet (its short name, its *.ts.net name, its 100.x address, or a name of yours
// that points to one) is reached through Tailscale's tunnel when the board is on the tailnet;
// anything else, or when the tunnel doesn't come up, the normal way. Use them for every connection
// an app makes. The choice is made while connecting, never after: a request is never sent twice.
//
// TLS checks the certificate against the name asked for, whichever way it goes. Without TLS a
// tailnet name or address, or a short name that is or may be a tailnet machine's, is only reached
// through the tunnel (tsroute.h): `refused` is then set.
#pragma once
#include <WiFi.h>
#include <WiFiClientSecure.h>

class NetPlain : public WiFiClient {
 public:
  using WiFiClient::connect;
  int connect(const char *host, uint16_t port) override { return connect(host, port, _timeout); }
  int connect(const char *host, uint16_t port, int32_t timeoutMs) override;
  bool refused = false;  // the last connect: a tailnet machine, not on the tailnet, and no TLS
};

class NetSecure : public WiFiClientSecure {
 public:
  using WiFiClientSecure::connect;
  int connect(const char *host, uint16_t port) override { return connect(host, port, _timeout); }
  int connect(const char *host, uint16_t port, int32_t timeoutMs) override;
};
