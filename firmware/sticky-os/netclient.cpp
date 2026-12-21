// See netclient.h.
#include "netclient.h"

#include "tailscale.h"
#include "tsroute.h"

static uint32_t v4(const IPAddress &a) {  // host byte order; 0: IPv6 or none
  return a.type() == IPv4 ? ((uint32_t)a[0] << 24 | (uint32_t)a[1] << 16 | (uint32_t)a[2] << 8 | a[3]) : 0;
}
static IPAddress fromV4(uint32_t ip) { return IPAddress(ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255); }

enum Way { WAY_NONE, WAY_DIRECT, WAY_TUNNEL, WAY_REFUSED };

// The address to connect to, and which way that is. The tunnel to the machine is up for WAY_TUNNEL.
// tunnel false: only the normal way, after the tunnel's connection failed.
static Way pick(const char *host, bool tls, bool tunnel, IPAddress &to) {
  if (!host || !*host) return WAY_NONE;
  uint32_t ip = tunnel ? tsTunnelTo(host) : 0;
  if (ip) return to = fromV4(ip), WAY_TUNNEL;
  // A board that never used Tailscale may have a tailnet behind its router: nothing changes there.
  bool guard = tsUsed();
  if (guard && !tls && !tsPlainMayGoDirect(host)) return WAY_REFUSED;
  IPAddress asked;
  bool literal = asked.fromString(host);
  if (!Network.hostByName(host, to)) return WAY_NONE;
  ip = v4(to);
  if (tsIsTailnetIp(ip)) {
    if (!literal && tunnel && tsTunnelTo(to.toString().c_str())) return WAY_TUNNEL;  // a name of the owner's that points into the tailnet
    if (guard && !tsMayGoDirect(tls, host, ip)) return WAY_REFUSED;
    if (literal && !tunnel) return WAY_NONE;  // that is where the tunnel's connection just failed
  }
  return WAY_DIRECT;
}

static const int32_t TUNNEL_CONNECT_MS = 5000;

int NetPlain::connect(const char *host, uint16_t port, int32_t timeoutMs) {
  refused = false;
  for (bool tunnel : {true, false}) {
    IPAddress to;
    Way way = pick(host, false, tunnel, to);
    if (way == WAY_REFUSED && tunnel) {  // on the second round the tunnel is up, and the machine or its port didn't answer
      refused = true;
      Serial.printf("net: %s is or may be on the tailnet, and the tunnel to it isn't up: nothing sent without TLS\n", host);
    }
    if (way != WAY_DIRECT && way != WAY_TUNNEL) return 0;
    bool up = WiFiClient::connect(to, port, way == WAY_TUNNEL ? min(timeoutMs, TUNNEL_CONNECT_MS) : timeoutMs);
    // The tunnel may have gone between the choice and the connection: it must start at our address on it.
    if (up && way == WAY_TUNNEL && !tsIsTailnetIp(v4(localIP()))) stop(), up = false;
    if (up || way == WAY_DIRECT) return up;
    Serial.printf("net: no connection to %s:%u over Tailscale\n", host, port);
  }
  return 0;
}

int NetSecure::connect(const char *host, uint16_t port, int32_t timeoutMs) {
  int tunnelError = 0;
  for (bool tunnel : {true, false}) {
    IPAddress to;
    Way way = pick(host, true, tunnel, to);
    if (way != WAY_DIRECT && way != WAY_TUNNEL) {
      if (tunnelError) sslclient->last_error = tunnelError;
      return 0;
    }
    _timeout = way == WAY_TUNNEL ? min(timeoutMs, TUNNEL_CONNECT_MS) : timeoutMs;
    // The host goes along for the certificate's check and SNI, as WiFiClientSecure does by itself.
    int up = WiFiClientSecure::connect(to, port, host, _CA_cert, _cert, _private_key);
    _timeout = timeoutMs;
    if (up || way == WAY_DIRECT) return up;
    // -1: the connection itself. Anything else is TLS: it answered, and its certificate or
    // handshake failed; another way in wouldn't make that right.
    tunnelError = sslclient->last_error;
    Serial.printf("net: no connection to %s:%u over Tailscale (%d)\n", host, port, tunnelError);
    if (tunnelError != -1) return 0;
  }
  return 0;
}
