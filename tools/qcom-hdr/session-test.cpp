/**
 * @file tools/qcom-hdr/session-test.cpp
 * @brief Hardware-free boundary and late-callback tests for Windows ARM64.
 */
#include "../../src/platform/windows/qcom_hevc.h"

#include <cassert>
#include <cstdio>
#include <thread>

using namespace video::qcom;

/// Exercise the same mode limits, status propagation and cookie lookup as the UMD callback.
int main() {
  assert(valid_mode(1920, 1080, 5994, 100));
  assert(valid_mode(3840, 2160, 240, 1));
  assert(valid_mode(2944, 1840, 60, 1));
  assert(!valid_mode(3840, 2400, 60, 1));
  assert(!valid_mode(1440, 2560, 60, 1));
  assert(!valid_mode(1921, 1080, 60, 1));
  assert(!valid_mode(1920, 1080, 241, 1));
  assert(!valid_mode(1920, 1080, 1, 0));
  assert(!valid_mode(1920, 1080, 0, 1));
  std::array<U32, 144> event {};
  auto state = std::make_unique<Completion>();
  auto key = callbacks().add(*state);
  std::memcpy(event.data() + 0x238 / 4, &key, sizeof(key));
  event[0] = 5;
  event[1] = 123;
  assert(onEvent(event.data()) == S_OK);
  assert(state->flushed && state->flush_status == 123);
  event[0] = 1;
  event[1] = 0;
  event[20] = 99;
  assert(onEvent(event.data()) == S_OK && state->frame_done && state->id == 99);
  std::thread worker([&]() {
    for (unsigned i = 0; i < 10000; ++i) {
      onEvent(event.data());
    }
  });
  callbacks().remove(key);
  state.reset();
  Completion next;
  auto next_key = callbacks().add(next);
  assert(next_key != key);
  worker.join();
  assert(onEvent(event.data()) == S_OK && !next.frame_done);
  callbacks().remove(next_key);
  std::puts("PASS mode validation, flush status, concurrent removal and late callbacks");
}
