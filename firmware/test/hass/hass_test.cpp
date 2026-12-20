// hass_core (the websocket to Home Assistant, without the network): ./run.sh
#include "hass_core.h"

#include <cstdio>
#include <cstring>
#include <vector>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static std::string serverFrame(int op, const std::string &p, bool fin = true) {  // unmasked, as a server sends
  std::string f;
  f.push_back((char)((fin ? 0x80 : 0) | op));
  if (p.size() < 126) f.push_back((char)p.size());
  else if (p.size() <= 0xFFFF) f.push_back(126), f.push_back((char)(p.size() >> 8)), f.push_back((char)(p.size() & 0xFF));
  else { f.push_back(127); for (int i = 7; i >= 0; i--) f.push_back((char)(((uint64_t)p.size() >> (8 * i)) & 0xFF)); }
  return f + p;
}

int main() {
  HassUrl u;
  std::string why;
  CHECK(hassParseUrl("http://192.168.1.100:8123", u, why) && !u.tls && u.host == "192.168.1.100" && u.port == 8123 && u.path == "/api/websocket");
  CHECK(hassParseUrl("https://abc.ui.nabu.casa/", u, why) && u.tls && u.port == 443 && u.path == "/api/websocket");
  CHECK(hassParseUrl("homeassistant.local", u, why) && !u.tls && u.port == 8123);
  CHECK(hassParseUrl("http://ha.lan:8123/lovelace/0", u, why) && u.path == "/lovelace/0/api/websocket");  // a prefix is kept...
  CHECK(hassParseUrl("ws://ha.lan:8123/api/websocket", u, why) && u.path == "/api/websocket");          // ...the websocket's own isn't doubled
  CHECK(hassParseUrl("https://h.example:8443/ha?x=1", u, why) && u.port == 8443 && u.path == "/ha/api/websocket");
  CHECK(!hassParseUrl("", u, why) && !why.empty());
  CHECK(!hassParseUrl("ftp://x", u, why));
  CHECK(!hassParseUrl("http://user:pw@x", u, why));
  CHECK(!hassParseUrl("http://x:99999", u, why));
  CHECK(!hassParseUrl("http://x y", u, why));

  hassParseUrl("http://192.168.1.100:8123", u, why);
  std::string h = wsHandshake(u, "dGhlIHNhbXBsZSBub25jZQ==");  // RFC 6455's sample nonce, not a secret. gitleaks:allow
  CHECK(h.find("GET /api/websocket HTTP/1.1\r\n") == 0 && h.find("Host: 192.168.1.100:8123\r\n") != std::string::npos);
  CHECK(h.find("Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n") != std::string::npos && h.size() > 4 && h.substr(h.size() - 4) == "\r\n\r\n");  // RFC 6455's sample nonce, not a secret. gitleaks:allow
  CHECK(wsHandshakeOk("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n", why));
  CHECK(!wsHandshakeOk("HTTP/1.1 404 Not Found\r\n\r\n", why) && why.find("404") != std::string::npos);
  CHECK(!wsHandshakeOk("HTTP/1.1 200 OK\r\n\r\n", why));
  CHECK(!wsHandshakeOk("garbage", why));

  // A client frame: masked, and the mask undoes it.
  const uint8_t mask[4] = {1, 2, 3, 4};
  std::string f;
  wsFrame(WS_TEXT, "hello", 5, mask, f);
  CHECK(f.size() == 2 + 4 + 5 && (uint8_t)f[0] == 0x81 && (uint8_t)f[1] == (0x80 | 5));
  CHECK((char)(f[6] ^ 1) == 'h' && (char)(f[10] ^ 1) == 'o');
  std::string big(70000, 'x');
  wsFrame(WS_TEXT, big.data(), big.size(), mask, f);
  CHECK((uint8_t)f[1] == (0x80 | 127) && f.size() == 2 + 8 + 4 + big.size());
  wsFrame(WS_TEXT, big.data(), 300, mask, f);
  CHECK((uint8_t)f[1] == (0x80 | 126) && (uint8_t)f[2] == 1 && (uint8_t)f[3] == 44);

  // The server's frames, byte by byte and in pieces.
  WsReader r(100000);
  std::string all = serverFrame(WS_TEXT, "{\"type\":\"auth_required\"}") + serverFrame(WS_PING, "p") +
                    serverFrame(WS_TEXT, "par", false) + serverFrame(WS_CONT, "t one ", false) + serverFrame(WS_CONT, "end") +
                    serverFrame(WS_TEXT, std::string(5000, 'y')) + serverFrame(WS_CLOSE, std::string("\x03\xe8" "bye", 5));
  std::string out;
  std::vector<std::pair<int, std::string>> got;
  for (char c : all) {
    r.push((const uint8_t *)&c, 1);
    for (WsReader::Kind k; (k = r.next(out)) != WsReader::NONE;) got.push_back({k, out});
  }
  CHECK(got.size() == 5);
  if (got.size() == 5) {
    CHECK(got[0].first == WsReader::TEXT && hassType(got[0].second) == "auth_required");
    CHECK(got[1].first == WsReader::PING && got[1].second == "p");
    CHECK(got[2].first == WsReader::TEXT && got[2].second == "part one end");
    CHECK(got[3].first == WsReader::TEXT && got[3].second.size() == 5000);
    CHECK(got[4].first == WsReader::CLOSE && got[4].second == "bye");
  }
  WsReader small(1000);
  std::string tooBig = serverFrame(WS_TEXT, std::string(2000, 'z'));
  small.push((const uint8_t *)tooBig.data(), 4);
  CHECK(small.next(out) == WsReader::ERROR && out.find("KB") != std::string::npos);  // said from the header alone
  WsReader pieces(1000);
  std::string grow = serverFrame(WS_TEXT, std::string(600, 'a'), false) + serverFrame(WS_CONT, std::string(600, 'b'));
  pieces.push((const uint8_t *)grow.data(), grow.size());
  CHECK(pieces.next(out) == WsReader::ERROR);
  WsReader masked(1000);
  uint8_t bad[] = {0x81, 0x81, 1, 2, 3, 4, 'x'};
  masked.push(bad, sizeof bad);
  CHECK(masked.next(out) == WsReader::ERROR);

  CHECK(hassAuthMessage("ab\"c\\d") == "{\"type\":\"auth\",\"access_token\":\"ab\\\"c\\\\d\"}");
  CHECK(hassType("{\"type\":\"auth_ok\",\"ha_version\":\"2026.12.1\"}") == "auth_ok");
  CHECK(hassType("{\"id\":3,\"result\":{\"type\":\"nested\"},\"type\":\"result\"}") == "result");  // the top level's, not a nested one
  CHECK(hassType("{\"result\":{\"type\":\"x\"}}") == "");
  CHECK(hassField("{ \"type\" : \"auth_invalid\", \"message\":\"Invalid access token or password\"}", "message") == "Invalid access token or password");
  CHECK(hassType("{\"a\":\"he said \\\"type\\\":\\\"x\\\"\",\"type\":\"event\"}") == "event");  // quotes inside strings

  if (fails) return printf("%d failed\n", fails), 1;
  puts("hass_core: all passed");
  return 0;
}
