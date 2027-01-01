// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa_mbedtls (cmake/deps/mbedtls): PSA crypto, which every TLS 1.3 handshake uses for its keys, from many threads at
// once. HttpPosix.cpp runs a handshake on each caller's thread, and a start runs several (FAF's sign-in, the release
// list); without MBEDTLS_THREADING_C the PSA key store is shared unguarded and one handshake can take another's keys.

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#include "psa/crypto.h"

namespace
{
  using Mac = std::array<std::uint8_t, PSA_HASH_LENGTH(PSA_ALG_SHA_256)>;

  /**
   * HMAC-SHA-256 of a fixed message under a key of 32 bytes of `seed`, through a key in the PSA key store.
   */
  psa_status_t MacUnder(
    const std::uint8_t seed,
    Mac& mac
  )
  {
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    std::array<std::uint8_t, 32> material{};
    material.fill(seed);
    psa_key_id_t key = 0;
    if (
      const psa_status_t imported = psa_import_key(&attributes, material.data(), material.size(), &key);
      imported != PSA_SUCCESS
    ) {
      return imported;
    }
    static constexpr std::uint8_t kMessage[] = {'s', 'c', 'f', 'a'};
    std::size_t length = 0;
    const psa_status_t computed =
      psa_mac_compute(key, PSA_ALG_HMAC(PSA_ALG_SHA_256), kMessage, sizeof(kMessage), mac.data(), mac.size(), &length);
    const psa_status_t destroyed = psa_destroy_key(key);
    return computed != PSA_SUCCESS ? computed : destroyed;
  }
} // namespace

TEST(
  OnlineTls,
  PsaKeysFromManyThreadsAtOnceStayEachThreadsOwn
)
{
  ASSERT_EQ(psa_crypto_init(), PSA_SUCCESS);
  constexpr int kThreads = 8;
  constexpr int kRounds = 2000;
  std::array<Mac, kThreads> expected{};
  for (int thread = 0; thread < kThreads; ++thread) {
    ASSERT_EQ(MacUnder(static_cast<std::uint8_t>(thread + 1), expected[thread]), PSA_SUCCESS);
  }
  std::atomic<int> failures{0};
  std::atomic<bool> go{false};
  std::vector<std::thread> threads;
  threads.reserve(kThreads);
  for (int thread = 0; thread < kThreads; ++thread) {
    threads.emplace_back([&, thread] {
      while (!go.load()) {
        std::this_thread::yield();
      }
      for (int round = 0; round < kRounds; ++round) {
        Mac mac{};
        if (MacUnder(static_cast<std::uint8_t>(thread + 1), mac) != PSA_SUCCESS || mac != expected[thread]) {
          failures.fetch_add(1);
        }
      }
    });
  }
  go = true;
  for (std::thread& thread : threads) {
    thread.join();
  }
  EXPECT_EQ(failures.load(), 0) << "of " << kThreads * kRounds << " key uses from " << kThreads << " threads";
}
