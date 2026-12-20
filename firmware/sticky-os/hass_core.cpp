#include "hass_core.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static std::string lower(std::string s) {
  for (char &c : s) c = (char)tolower((unsigned char)c);
  return s;
}

bool hassParseUrl(const char *url, HassUrl &out, std::string &why) {
  out = HassUrl();
  if (!url || !*url) return why = "no Home Assistant address set", false;
  std::string s(url);
  while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
  size_t at = 0;
  std::string l = lower(s);
  if (l.compare(0, 7, "http://") == 0) at = 7;
  else if (l.compare(0, 8, "https://") == 0) at = 8, out.tls = true;
  else if (l.compare(0, 5, "ws://") == 0) at = 5;
  else if (l.compare(0, 6, "wss://") == 0) at = 6, out.tls = true;
  else if (l.find("://") != std::string::npos) return why = "the address must start with http:// or https://", false;
  size_t end = s.find_first_of("/?#", at);
  std::string hostport = s.substr(at, end == std::string::npos ? std::string::npos : end - at);
  std::string path = end == std::string::npos ? "" : s.substr(end);
  size_t q = path.find_first_of("?#");
  if (q != std::string::npos) path.erase(q);
  if (hostport.empty()) return why = "no host in the address", false;
  if (hostport.find('@') != std::string::npos) return why = "no user or password in the address: the token is set apart", false;
  size_t colon = hostport.rfind(':');
  if (colon != std::string::npos && hostport.find(']') == std::string::npos) {
    std::string p = hostport.substr(colon + 1);
    if (p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos) return why = "the port isn't a number", false;
    long v = atol(p.c_str());
    if (v < 1 || v > 65535) return why = "the port isn't between 1 and 65535", false;
    out.port = (uint16_t)v;
    hostport.erase(colon);
  }
  for (char c : hostport)
    if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_')) return why = "the host has characters a host name can't", false;
  if (hostport.empty() || hostport[0] == '.' || hostport[0] == '-') return why = "no host in the address", false;
  out.host = hostport;
  if (!out.port) out.port = out.tls ? 443 : 8123;  // Home Assistant's own port when none is said over http
  while (!path.empty() && path.back() == '/') path.pop_back();
  // Someone may paste the websocket's own address, or a dashboard's: keep only the base.
  size_t api = path.find("/api/websocket");
  if (api != std::string::npos) path.erase(api);
  out.path = path + "/api/websocket";
  return true;
}

std::string wsHandshake(const HassUrl &u, const char *key) {
  std::string host = u.host;
  if (!((u.tls && u.port == 443) || (!u.tls && u.port == 80))) host += ":" + std::to_string(u.port);
  return "GET " + u.path + " HTTP/1.1\r\nHost: " + host +
         "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key +
         "\r\nSec-WebSocket-Version: 13\r\nUser-Agent: StickyOS\r\n\r\n";
}

bool wsHandshakeOk(const std::string &head, std::string &why) {
  size_t eol = head.find("\r\n");
  std::string status = head.substr(0, eol);
  int code = 0;
  if (sscanf(status.c_str(), "HTTP/1.%*d %d", &code) != 1) return why = "not an answer from a web server", false;
  if (code == 404) return why = "no Home Assistant at that address (404)", false;
  if (code != 101) return why = "Home Assistant answered " + std::to_string(code) + " instead of opening the connection", false;
  std::string l = lower(head);
  if (l.find("\nupgrade: websocket") == std::string::npos) return why = "the server didn't switch to a websocket", false;
  return true;
}

void wsFrame(int opcode, const char *data, size_t n, const uint8_t mask[4], std::string &out) {
  out.clear();
  out.push_back((char)(0x80 | (opcode & 0x0F)));
  if (n < 126) {
    out.push_back((char)(0x80 | n));
  } else if (n <= 0xFFFF) {
    out.push_back((char)(0x80 | 126));
    out.push_back((char)(n >> 8)), out.push_back((char)(n & 0xFF));
  } else {
    out.push_back((char)(0x80 | 127));
    for (int i = 7; i >= 0; i--) out.push_back((char)(((uint64_t)n >> (8 * i)) & 0xFF));
  }
  out.append((const char *)mask, 4);
  size_t at = out.size();
  out.resize(at + n);
  for (size_t i = 0; i < n; i++) out[at + i] = (char)(data[i] ^ mask[i & 3]);
}

WsReader::Kind WsReader::next(std::string &out) {
  for (;;) {
    size_t have = buf_.size();
    if (have < 2) return NONE;
    const uint8_t *b = (const uint8_t *)buf_.data();
    bool fin = b[0] & 0x80;
    int op = b[0] & 0x0F;
    if (b[0] & 0x70) return out = "a frame with reserved bits set", ERROR;
    if (b[1] & 0x80) return out = "a masked frame from the server", ERROR;
    uint64_t len = b[1] & 0x7F;
    size_t head = 2;
    if (len == 126) {
      if (have < 4) return NONE;
      len = ((uint64_t)b[2] << 8) | b[3], head = 4;
    } else if (len == 127) {
      if (have < 10) return NONE;
      len = 0;
      for (int i = 0; i < 8; i++) len = (len << 8) | b[2 + i];
      head = 10;
    }
    bool control = op & 0x08;
    if (control && (len > 125 || !fin)) return out = "a control frame too long or in pieces", ERROR;
    if (!control && len > max_) return out = "a message bigger than " + std::to_string(max_ / 1024) + " KB", ERROR;
    if (have < head + len) return NONE;
    std::string payload = buf_.substr(head, (size_t)len);
    buf_.erase(0, head + (size_t)len);
    if (op == WS_PING) return out = payload, PING;
    if (op == WS_PONG) continue;
    if (op == WS_CLOSE) {
      out = payload.size() > 2 ? payload.substr(2) : "";
      return CLOSE;
    }
    if (op == WS_TEXT || op == WS_BINARY) {
      if (inMsg_) return out = "a new message before the last one ended", ERROR;
      msg_ = payload;
      inMsg_ = !fin;
    } else if (op == WS_CONT) {
      if (!inMsg_) return out = "a piece of a message that never started", ERROR;
      if (msg_.size() + payload.size() > max_) return out = "a message bigger than " + std::to_string(max_ / 1024) + " KB", ERROR;
      msg_ += payload;
      inMsg_ = !fin;
    } else {
      return out = "a frame of an unknown kind", ERROR;
    }
    if (!inMsg_) {
      out.swap(msg_);
      msg_.clear();
      return TEXT;
    }
  }
}

static void escapeInto(std::string &o, const char *s) {
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') o.push_back('\\'), o.push_back((char)c);
    else if (c < 0x20) {
      char u[8];
      snprintf(u, sizeof u, "\\u%04x", c);
      o += u;
    } else o.push_back((char)c);
  }
}

std::string hassAuthMessage(const char *token) {
  std::string o = "{\"type\":\"auth\",\"access_token\":\"";
  escapeInto(o, token ? token : "");
  return o + "\"}";
}

// The value of a string field at the object's top level (depth 1), escapes undone plainly.
std::string hassField(const std::string &j, const char *key) {
  int depth = 0;
  size_t n = j.size(), klen = strlen(key);
  for (size_t i = 0; i < n; i++) {
    char c = j[i];
    if (c == '{' || c == '[') depth++;
    else if (c == '}' || c == ']') depth--;
    else if (c == '"') {
      size_t s = i + 1, e = s;
      while (e < n && j[e] != '"') e += j[e] == '\\' ? 2 : 1;
      if (e >= n) return "";
      size_t k = e + 1;
      while (k < n && isspace((unsigned char)j[k])) k++;
      bool isKey = k < n && j[k] == ':';
      if (isKey && depth == 1 && e - s == klen && !j.compare(s, klen, key)) {
        k++;
        while (k < n && isspace((unsigned char)j[k])) k++;
        if (k >= n || j[k] != '"') return "";
        std::string v;
        for (size_t m = k + 1; m < n && j[m] != '"'; m++) {
          if (j[m] == '\\' && m + 1 < n) {
            m++;
            char x = j[m];
            v.push_back(x == 'n' ? '\n' : x == 't' ? '\t' : x);
          } else v.push_back(j[m]);
        }
        return v;
      }
      i = e;
    }
  }
  return "";
}

std::string hassType(const std::string &json) { return hassField(json, "type"); }
