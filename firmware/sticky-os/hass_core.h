// Home Assistant's websocket API, the part with no Arduino in it (tested on a computer:
// firmware/test/hass). hass.cpp holds the connection; an app (api v5, "needs": {"hass": true})
// talks through it with hass_send and STICKY_EV_HASS, and never sees the token.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

struct HassUrl {
  bool tls = false;
  std::string host;
  uint16_t port = 0;
  std::string path;  // where the websocket is: "<base path>/api/websocket"
};

// The address in Settings (hass.url) as where its websocket is: "http://192.168.1.100:8123",
// "https://abc.ui.nabu.casa", "homeassistant.local:8123" (http), a path prefix kept. why: what's wrong.
bool hassParseUrl(const char *url, HassUrl &out, std::string &why);

// The client's opening request; key: 16 random bytes in base64 (24 characters).
std::string wsHandshake(const HassUrl &u, const char *key);
// Whether the server's answer (its status line and headers) switched to the websocket.
bool wsHandshakeOk(const std::string &head, std::string &why);

enum { WS_CONT = 0, WS_TEXT = 1, WS_BINARY = 2, WS_CLOSE = 8, WS_PING = 9, WS_PONG = 10 };
// One whole frame from the client: masked with mask, as a client's must be.
void wsFrame(int opcode, const char *data, size_t n, const uint8_t mask[4], std::string &out);

// The server's frames, put back together into messages.
class WsReader {
 public:
  enum Kind { NONE, TEXT, PING, CLOSE, ERROR };
  explicit WsReader(size_t maxMessage) : max_(maxMessage) {}
  void push(const uint8_t *p, size_t n) { buf_.append((const char *)p, n); }
  // The next whole message, ping or close, if the bytes so far hold one. ERROR: a frame breaking the
  // rules or a message over the limit (out says which); the connection is no good after it.
  Kind next(std::string &out);
  size_t buffered() const { return buf_.size(); }

 private:
  size_t max_;
  std::string buf_, msg_;
  bool inMsg_ = false;
};

// {"type":"auth","access_token":"..."}
std::string hassAuthMessage(const char *token);
// The "type" of a message from Home Assistant ("auth_required", "auth_ok", "result", ...), "" if none.
std::string hassType(const std::string &json);
// A string field at the top of a message (its "message" when auth_invalid), unescaped plainly.
std::string hassField(const std::string &json, const char *key);
