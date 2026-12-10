// Testes da logica pura de validation.cpp (pio test -e native).
#include <unity.h>

#include "validation.h"

using namespace validation;

void setUp() {}
void tearDown() {}

// --- isValidWgKey -----------------------------------------------------------

void test_wg_key_accepts_real_keys() {
  TEST_ASSERT_TRUE(isValidWgKey("zaOIfvb3TuU73RystnuJq3dgtlA7vca6n0fAKpdqQh0="));
  TEST_ASSERT_TRUE(isValidWgKey("RUZ+WhRJJk/BUn+pH/SrLNtNzXpiq4AMYVwkbHAz8is="));
}

void test_wg_key_rejects_bad_length_and_padding() {
  TEST_ASSERT_FALSE(isValidWgKey(nullptr));
  TEST_ASSERT_FALSE(isValidWgKey(""));
  TEST_ASSERT_FALSE(isValidWgKey("zaOIfvb3TuU73RystnuJq3dgtlA7vca6n0fAKpdqQh0"));    // 43
  TEST_ASSERT_FALSE(isValidWgKey("zaOIfvb3TuU73RystnuJq3dgtlA7vca6n0fAKpdqQh0=="));  // 45
  TEST_ASSERT_FALSE(isValidWgKey("zaOIfvb3TuU73RystnuJq3dgtlA7vca6n0fAKpdqQh0A"));   // sem '='
}

void test_wg_key_rejects_bad_chars_and_nonzero_padding_bits() {
  TEST_ASSERT_FALSE(isValidWgKey("zaOIfvb3TuU73RystnuJq3dgtlA7vca6n0fAKpdqQh-="));  // '-'
  TEST_ASSERT_FALSE(isValidWgKey("zaOIfvb3TuU73RystnuJq3dgtlA7vca6n0fAKpdq h0="));  // espaco
  TEST_ASSERT_FALSE(isValidWgKey("zaOIfvb3TuU73RystnuJq3dgtlA7vca6n0fAKpdqQh1="));  // bits sobrando
}

// --- parseIPv4 --------------------------------------------------------------

void test_parse_ipv4_valid() {
  uint32_t ip = 0;
  TEST_ASSERT_TRUE(parseIPv4("203.0.113.10", ip));  // RFC 5737 (documentacao)
  TEST_ASSERT_EQUAL_HEX32(0xCB00710Au, ip);
  TEST_ASSERT_TRUE(parseIPv4("0.0.0.0", ip));
  TEST_ASSERT_EQUAL_HEX32(0u, ip);
  TEST_ASSERT_TRUE(parseIPv4("255.255.255.255", ip));
  TEST_ASSERT_EQUAL_HEX32(0xFFFFFFFFu, ip);
}

void test_parse_ipv4_invalid() {
  uint32_t ip = 0xDEADBEEF;
  TEST_ASSERT_FALSE(parseIPv4(nullptr, ip));
  TEST_ASSERT_FALSE(parseIPv4("", ip));
  TEST_ASSERT_FALSE(parseIPv4("1.2.3", ip));
  TEST_ASSERT_FALSE(parseIPv4("1.2.3.4.5", ip));
  TEST_ASSERT_FALSE(parseIPv4("256.1.1.1", ip));
  TEST_ASSERT_FALSE(parseIPv4("01.2.3.4", ip));   // zero a esquerda
  TEST_ASSERT_FALSE(parseIPv4("1.2.3.4 ", ip));   // sobra
  TEST_ASSERT_FALSE(parseIPv4("1..3.4", ip));
  TEST_ASSERT_FALSE(parseIPv4("a.b.c.d", ip));
  TEST_ASSERT_FALSE(parseIPv4("1234.1.1.1", ip));
  TEST_ASSERT_EQUAL_HEX32(0xDEADBEEF, ip);       // nao altera em erro
}

// --- ipInSubnet / isValidTunnelAddress -------------------------------------

void test_ip_in_subnet_edges() {
  const uint32_t net = 0x0A630000u;   // 10.99.0.0
  const uint32_t mask = 0xFFFFFF00u;  // /24
  TEST_ASSERT_TRUE(ipInSubnet(0x0A630000u, net, mask));
  TEST_ASSERT_TRUE(ipInSubnet(0x0A6300FFu, net, mask));
  TEST_ASSERT_FALSE(ipInSubnet(0x0A630100u, net, mask));
  TEST_ASSERT_FALSE(ipInSubnet(0x0A62FFFFu, net, mask));
  TEST_ASSERT_TRUE(ipInSubnet(0x01020304u, 0, 0));  // /0 casa tudo
}

void test_tunnel_address() {
  TEST_ASSERT_TRUE(isValidTunnelAddress("10.99.0.2"));
  TEST_ASSERT_TRUE(isValidTunnelAddress("10.99.0.254"));
  TEST_ASSERT_FALSE(isValidTunnelAddress("10.99.0.1"));    // o hub
  TEST_ASSERT_FALSE(isValidTunnelAddress("10.99.0.0"));
  TEST_ASSERT_FALSE(isValidTunnelAddress("10.99.0.255"));
  TEST_ASSERT_FALSE(isValidTunnelAddress("10.99.1.2"));
  TEST_ASSERT_FALSE(isValidTunnelAddress("192.168.0.2"));
  TEST_ASSERT_FALSE(isValidTunnelAddress(""));
}

// --- segmentos, hostname, porta --------------------------------------------

void test_topic_segment() {
  TEST_ASSERT_TRUE(isValidTopicSegment("espwg"));
  TEST_ASSERT_TRUE(isValidTopicSegment("Esp_WG-1"));
  TEST_ASSERT_TRUE(isValidTopicSegment("abcdefghijabcdefghijabcdefghij12"));   // 32
  TEST_ASSERT_FALSE(isValidTopicSegment("abcdefghijabcdefghijabcdefghij123"));  // 33
  TEST_ASSERT_FALSE(isValidTopicSegment(""));
  TEST_ASSERT_FALSE(isValidTopicSegment(nullptr));
  TEST_ASSERT_FALSE(isValidTopicSegment("a/b"));
  TEST_ASSERT_FALSE(isValidTopicSegment("a+b"));
  TEST_ASSERT_FALSE(isValidTopicSegment("a#"));
  TEST_ASSERT_FALSE(isValidTopicSegment("a b"));
}

void test_hostname() {
  TEST_ASSERT_TRUE(isValidHostname("espwg-730922"));
  TEST_ASSERT_FALSE(isValidHostname("EspWG"));
  TEST_ASSERT_FALSE(isValidHostname("-espwg"));
  TEST_ASSERT_FALSE(isValidHostname("espwg-"));
  TEST_ASSERT_FALSE(isValidHostname("esp_wg"));
  TEST_ASSERT_FALSE(isValidHostname(""));
}

void test_port() {
  TEST_ASSERT_TRUE(isValidPort(1));
  TEST_ASSERT_TRUE(isValidPort(65535));
  TEST_ASSERT_FALSE(isValidPort(0));
  TEST_ASSERT_FALSE(isValidPort(65536));
  TEST_ASSERT_FALSE(isValidPort(-1));
}

void test_host() {
  TEST_ASSERT_TRUE(isValidHost("198.51.100.7"));
  TEST_ASSERT_TRUE(isValidHost("time.cloudflare.com"));
  TEST_ASSERT_TRUE(isValidHost("vpn.example.com.br"));
  TEST_ASSERT_TRUE(isValidHost("localhost"));
  TEST_ASSERT_FALSE(isValidHost(""));
  TEST_ASSERT_FALSE(isValidHost(nullptr));
  TEST_ASSERT_FALSE(isValidHost("999.1.1.1"));
  TEST_ASSERT_FALSE(isValidHost("1.2.3"));
  TEST_ASSERT_FALSE(isValidHost("http://x.com"));
  TEST_ASSERT_FALSE(isValidHost("a b.com"));
  TEST_ASSERT_FALSE(isValidHost("a..b"));
  TEST_ASSERT_FALSE(isValidHost(".a.com"));
  TEST_ASSERT_FALSE(isValidHost("a.com-"));
  TEST_ASSERT_FALSE(isValidHost("x\n.com"));
}

void test_printable() {
  TEST_ASSERT_TRUE(isPrintable("", 64));
  TEST_ASSERT_TRUE(isPrintable("Senha forte! #1", 64));
  TEST_ASSERT_FALSE(isPrintable("abc", 2));
  TEST_ASSERT_FALSE(isPrintable("tab\there", 64));
  TEST_ASSERT_FALSE(isPrintable("nova\nlinha", 64));
  TEST_ASSERT_FALSE(isPrintable("acentua\xc3\xa7\xc3\xa3o", 64));
  TEST_ASSERT_FALSE(isPrintable(nullptr, 64));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_wg_key_accepts_real_keys);
  RUN_TEST(test_wg_key_rejects_bad_length_and_padding);
  RUN_TEST(test_wg_key_rejects_bad_chars_and_nonzero_padding_bits);
  RUN_TEST(test_parse_ipv4_valid);
  RUN_TEST(test_parse_ipv4_invalid);
  RUN_TEST(test_ip_in_subnet_edges);
  RUN_TEST(test_tunnel_address);
  RUN_TEST(test_topic_segment);
  RUN_TEST(test_hostname);
  RUN_TEST(test_port);
  RUN_TEST(test_host);
  RUN_TEST(test_printable);
  return UNITY_END();
}
