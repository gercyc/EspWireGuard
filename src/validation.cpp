#include "validation.h"

#include <cstring>

namespace validation {
namespace {

bool isB64Char(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' ||
         c == '/';
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

constexpr uint32_t kTunnelNet = (10u << 24) | (99u << 16);  // 10.99.0.0
constexpr uint32_t kTunnelMask = 0xFFFFFF00u;               // /24

}  // namespace

bool isValidWgKey(const char *s) {
  if (s == nullptr || std::strlen(s) != 44 || s[43] != '=') return false;
  for (int i = 0; i < 43; i++)
    if (!isB64Char(s[i])) return false;
  // 32 bytes = 256 bits; o ultimo caractere util carrega 4 bits e os 2 de
  // padding precisam ser zero.
  return std::strchr("AEIMQUYcgkosw048", s[42]) != nullptr;
}

bool parseIPv4(const char *s, uint32_t &out) {
  if (s == nullptr) return false;
  uint32_t value = 0;
  for (int octet = 0; octet < 4; octet++) {
    if (!isDigit(*s)) return false;
    if (*s == '0' && isDigit(s[1])) return false;  // zero a esquerda
    uint32_t n = 0;
    int digits = 0;
    while (isDigit(*s)) {
      n = n * 10 + static_cast<uint32_t>(*s - '0');
      if (++digits > 3 || n > 255) return false;
      s++;
    }
    value = (value << 8) | n;
    if (octet < 3) {
      if (*s != '.') return false;
      s++;
    }
  }
  if (*s != '\0') return false;
  out = value;
  return true;
}

bool ipInSubnet(uint32_t ip, uint32_t net, uint32_t mask) { return (ip & mask) == (net & mask); }

bool isValidTopicSegment(const char *s) {
  if (s == nullptr) return false;
  const size_t n = std::strlen(s);
  if (n == 0 || n > 32) return false;
  for (size_t i = 0; i < n; i++) {
    const char c = s[i];
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || isDigit(c) || c == '_' ||
                    c == '-';
    if (!ok) return false;
  }
  return true;
}

bool isValidHostname(const char *s) {
  if (s == nullptr) return false;
  const size_t n = std::strlen(s);
  if (n == 0 || n > 32 || s[0] == '-' || s[n - 1] == '-') return false;
  for (size_t i = 0; i < n; i++) {
    const char c = s[i];
    if (!((c >= 'a' && c <= 'z') || isDigit(c) || c == '-')) return false;
  }
  return true;
}

bool isValidPort(long p) { return p >= 1 && p <= 65535; }

bool isValidHost(const char *s) {
  if (s == nullptr) return false;
  uint32_t ip = 0;
  if (parseIPv4(s, ip)) return true;
  const size_t n = std::strlen(s);
  if (n == 0 || n > 64) return false;
  if (s[0] == '.' || s[0] == '-' || s[n - 1] == '.' || s[n - 1] == '-') return false;
  bool allDigitsOrDots = true;
  for (size_t i = 0; i < n; i++) {
    const char c = s[i];
    const bool alnum = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || isDigit(c);
    if (!alnum && c != '.' && c != '-') return false;
    if (c == '.' && s[i + 1] == '.') return false;
    if (!isDigit(c) && c != '.') allDigitsOrDots = false;
  }
  return !allDigitsOrDots;  // "1.2.3" ou "999.1.1.1" nao sao nomes
}

bool isPrintable(const char *s, unsigned maxLen) {
  if (s == nullptr) return false;
  const size_t n = std::strlen(s);
  if (n > maxLen) return false;
  for (size_t i = 0; i < n; i++)
    if (static_cast<unsigned char>(s[i]) < 0x20 || static_cast<unsigned char>(s[i]) > 0x7E)
      return false;
  return true;
}

bool parseCidr(const char *s, uint32_t &net, uint32_t &mask) {
  if (s == nullptr) return false;
  constexpr size_t kMaxLen = 18;  // "255.255.255.255/32"
  const char *slash = std::strchr(s, '/');
  const size_t ipLen = slash ? static_cast<size_t>(slash - s) : std::strlen(s);
  if (ipLen == 0 || ipLen > kMaxLen) return false;
  char ipBuf[kMaxLen + 1];
  std::memcpy(ipBuf, s, ipLen);
  ipBuf[ipLen] = '\0';
  uint32_t ip = 0;
  if (!parseIPv4(ipBuf, ip)) return false;
  uint32_t bits = 32;
  if (slash != nullptr) {
    const char *p = slash + 1;
    if (!isDigit(p[0]) || p[0] == '0') return false;  // vazio, /0 ou zero a esquerda
    bits = 0;
    for (int digits = 0; isDigit(*p); p++) {
      if (++digits > 2) return false;
      bits = bits * 10 + static_cast<uint32_t>(*p - '0');
    }
    if (*p != '\0' || bits > 32) return false;
  }
  mask = bits == 32 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> bits);
  net = ip & mask;
  return true;
}

bool isValidBridgePort(long p) {
  constexpr long kWebPort = 80;
  constexpr long kOtaPort = 8266;
  return isValidPort(p) && p != kWebPort && p != kOtaPort;
}

bool isValidTunnelAddress(const char *s) {
  uint32_t ip = 0;
  if (!parseIPv4(s, ip) || !ipInSubnet(ip, kTunnelNet, kTunnelMask)) return false;
  const uint32_t host = ip & 0xFFu;
  return host >= 2 && host <= 254;
}

}  // namespace validation
