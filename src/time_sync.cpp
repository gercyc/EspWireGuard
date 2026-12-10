#include "time_sync.h"

#include <coredecls.h>  // settimeofday_cb
#include <time.h>

#ifndef BUILD_EPOCH
#define BUILD_EPOCH 1765000000
#endif

namespace time_sync {
namespace {

constexpr time_t kBuildEpoch = static_cast<time_t>(BUILD_EPOCH);
constexpr time_t kMaxAheadS = 20LL * 365 * 24 * 3600;

volatile uint32_t lastSyncMs = 0;
String serverName;  // configTime guarda o ponteiro: precisa viver

}  // namespace

void begin(const String &server) {
  serverName = server;
  settimeofday_cb([]() { lastSyncMs = millis(); });
  configTime(0, 0, serverName.c_str());
  Serial.printf("[ntp] servidor %s\n", serverName.c_str());
}

bool valid() {
  const time_t now = time(nullptr);
  return now >= kBuildEpoch && now < kBuildEpoch + kMaxAheadS;
}

uint32_t syncedAtMs() { return lastSyncMs; }

}  // namespace time_sync
