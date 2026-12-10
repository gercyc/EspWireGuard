#include "wg_keys.h"

#include <LittleFS.h>
#include <sodium.h>  // crypto_scalarmult_curve25519_base, sodium_memzero (sem sodium_init)

namespace wg_keys {
namespace {

constexpr const char *kKeyPath = "/wg_key";
constexpr size_t kKeyLen = 32;

char privB64[48] = {0};
char pubB64[48] = {0};

// Base64 direto no buffer de destino: o base64::encode do core devolve uma
// String no heap, que seria liberada com a chave privada dentro (resto no
// heap livre). Aqui nada da chave passa pelo heap.
bool toB64(const uint8_t *data, size_t len, char *out, size_t outLen) {
  static const char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const size_t need = 4 * ((len + 2) / 3);
  if (need + 1 > outLen) return false;
  size_t o = 0;
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t b0 = data[i];
    const uint32_t b1 = i + 1 < len ? data[i + 1] : 0;
    const uint32_t b2 = i + 2 < len ? data[i + 2] : 0;
    const uint32_t v = (b0 << 16) | (b1 << 8) | b2;
    out[o++] = kTbl[(v >> 18) & 63];
    out[o++] = kTbl[(v >> 12) & 63];
    out[o++] = i + 1 < len ? kTbl[(v >> 6) & 63] : '=';
    out[o++] = i + 2 < len ? kTbl[v & 63] : '=';
  }
  out[o] = '\0';
  return true;
}

bool readKey(uint8_t *sk) {
  File f = LittleFS.open(kKeyPath, "r");
  if (!f) return false;
  const bool ok = f.size() == kKeyLen && f.read(sk, kKeyLen) == kKeyLen;
  f.close();
  if (!ok) Serial.println(F("[keys] /wg_key com tamanho invalido: gerando outra"));
  return ok;
}

bool writeKey(const uint8_t *sk) {
  File f = LittleFS.open(kKeyPath, "w");
  if (!f) return false;
  const bool ok = f.write(sk, kKeyLen) == kKeyLen;
  f.close();
  return ok;
}

}  // namespace

bool ensure() {
  uint8_t sk[kKeyLen];
  uint8_t pk[kKeyLen];
  if (!readKey(sk)) {
    ESP.random(sk, kKeyLen);
    sk[0] &= 248;  // clamp X25519, igual ao `wg genkey`
    sk[31] = (sk[31] & 127) | 64;
    if (!writeKey(sk)) {
      sodium_memzero(sk, sizeof(sk));
      Serial.println(F("[keys] ERRO: nao gravou /wg_key"));
      return false;
    }
    Serial.println(F("[keys] par novo gerado"));
  }
  const bool ok = crypto_scalarmult_curve25519_base(pk, sk) == 0 &&
                  toB64(sk, kKeyLen, privB64, sizeof(privB64)) &&
                  toB64(pk, kKeyLen, pubB64, sizeof(pubB64));
  sodium_memzero(sk, sizeof(sk));
  if (!ok) {
    sodium_memzero(privB64, sizeof(privB64));
    Serial.println(F("[keys] ERRO: X25519/base64"));
    return false;
  }
  Serial.printf("[keys] publica: %s\n", pubB64);
  return true;
}

const char *privateKeyB64() { return privB64; }

const char *publicKeyB64() { return pubB64; }

}  // namespace wg_keys
