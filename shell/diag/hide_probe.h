/*
 * Copyright 2026 Toyota Connected North America
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// DIAGNOSTICS ONLY (drop this commit before release).
//
// Counters and the env-driven hide/show probe used on the target to answer
// "did the window actually stop presenting while hidden?". Compile-time it is
// inert: every hook is a relaxed atomic increment behind a cached env check,
// and nothing runs unless SIGG_HIDE_PROBE=1 / IVI_HIDE_DIAG=1.

#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>

// Global-namespace shell types (FlutterView and TaskRunner are not in ivi).
class FlutterView;
class TaskRunner;

namespace ivi {
namespace diag {

struct HideProbeCounters {
  std::atomic<uint64_t> swaps{0};        // eglSwapBuffers/present commits
  std::atomic<uint64_t> presents{0};     // wp_presentation presented events
  std::atomic<uint64_t> batons{0};       // vsync batons handed to Flutter
  std::atomic<uint64_t> gate_skipped{0}; // presents skipped by Step 2 gate
  std::atomic<uint64_t> gate_close{0};   // gate close attempts
  std::atomic<uint64_t> gate_timeout{0}; // gate close timeouts
  std::atomic<uint64_t> gate_wait_ms{0}; // total gate close wait ms
  std::atomic<uint64_t> gate_exec_at_close{0}; // executing at close (sum)
  std::atomic<uint64_t> show_to_first_present_ms{0}; // last measured
  std::atomic<uint64_t> show_armed_ns{0};  // steady_clock ns, 0=disarmed
  std::atomic<uint64_t> first_swap_mark_armed{0}; // 1=emit HideMark around next swap
  std::atomic<uint64_t> stress_cycle{0};   // current stress cycle for marks, 0=none
};

inline HideProbeCounters& ProbeCounters() {
  static HideProbeCounters counters;
  return counters;
}

// True when either env switch is on, so the per-frame hooks can skip the
// atomic. Cached: the env does not change at runtime.
inline bool ProbeCountingEnabled() {
  static const bool enabled = [] {
    const char* probe = std::getenv("SIGG_HIDE_PROBE");
    const char* diag = std::getenv("IVI_HIDE_DIAG");
    return (probe != nullptr && std::string_view(probe) == "1") ||
           (diag != nullptr && std::string_view(diag) == "1");
  }();
  return enabled;
}

// Arms the probe timers on @p runner's io_context when SIGG_HIDE_PROBE=1:
// Hide() at SIGG_HIDE_AT_MS (default 2000), Show() after SIGG_HIDE_HOLD_MS
// (default 3000), each logging its outcome and the backend's parked state.
// With IVI_HIDE_DIAG=1 an independent one-second timer logs the deltas of
// swaps/presents/batons. No-op (and no timers) otherwise.
void StartHideProbeIfEnabled(FlutterView* view, TaskRunner* runner);

}  // namespace diag
}  // namespace ivi
