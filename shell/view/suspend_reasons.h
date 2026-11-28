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

#ifndef SHELL_VIEW_SUSPEND_REASONS_H_
#define SHELL_VIEW_SUSPEND_REASONS_H_

#include <atomic>
#include <cstdint>

namespace ivi {

/**
 * @brief Independent reasons a FlutterView must stop producing frames.
 *
 * More than one thing can ask a view to go quiet at the same time: its output
 * can disappear (the original suspend reason, driven by output events on the
 * Wayland reactor thread) while the application hides its window (driven by a
 * platform-channel call on the platform thread). A single bool cannot hold
 * both: the first party to clear it would unpark a view the other party still
 * needs parked.
 *
 * The reasons are a bitmask; the view is parked while ANY bit is set. Only the
 * transition between "no reasons" and "some reason" is visible to the outside
 * world (the backend's park call and the platform-view notification), so
 * changing a reason while already parked is silent.
 *
 * Thread-safety: Set() is a compare-exchange loop, so concurrent calls from
 * different threads are safe, and exactly one caller observes a given parked
 * transition -- the one that must act on it. There is deliberately no lock:
 * the transition itself is decided atomically.
 */
class SuspendReasons {
 public:
  enum Reason : uint32_t {
    /// The application asked for its window to be hidden (Dart's
    /// sigg_launcher/window `hide`), typically while a game subprocess runs.
    kAppHidden = 1u << 0,
    /// This view's output went away (App::ApplyOnDisconnect). The original
    /// Suspend()/Resume() reason.
    kOutputDisconnected = 1u << 1,
  };

  /**
   * Set (@p on true) or clear (@p on false) @p reason.
   *
   * @return true exactly when the parked state flipped: no reasons -> parked
   *         (set the first reason) or parked -> no reasons (clear the last).
   *         False when the bitmask still says the same thing about parking,
   *         which includes setting a reason that was already set.
   */
  bool Set(const uint32_t reason, const bool on) {
    uint32_t old = bits_.load(std::memory_order_acquire);
    uint32_t next;
    do {
      next = on ? (old | reason) : (old & ~reason);
      if (next == old) {
        return false;  // this reason was already in the requested state
      }
    } while (!bits_.compare_exchange_weak(old, next,
                                          std::memory_order_acq_rel,
                                          std::memory_order_acquire));
    return (old == 0) != (next == 0);
  }

  /// True while at least one reason is set: the view is parked.
  [[nodiscard]] bool Any() const {
    return bits_.load(std::memory_order_acquire) != 0;
  }

  /// Whether @p reason specifically is set.
  [[nodiscard]] bool Has(const uint32_t reason) const {
    return (bits_.load(std::memory_order_acquire) & reason) != 0;
  }

  /// The raw mask, for logs and tests.
  [[nodiscard]] uint32_t Value() const {
    return bits_.load(std::memory_order_acquire);
  }

 private:
  std::atomic<uint32_t> bits_{0};
};

}  // namespace ivi

#endif  // SHELL_VIEW_SUSPEND_REASONS_H_
