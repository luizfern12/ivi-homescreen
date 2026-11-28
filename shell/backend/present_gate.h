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

#ifndef SHELL_BACKEND_PRESENT_GATE_H_
#define SHELL_BACKEND_PRESENT_GATE_H_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace backend {

/// Gates buffer attach/swap/commit against window hide.
///
/// Threading model:
///  - Close()/Open() are called from the platform thread (FlutterView hide/show
///    posts/platform channel). Close() waits for in-flight presents to drain.
///  - TryEnter()/Exit() are called from the rasterizer thread (Flutter
///    present_with_info / present_layers / Vulkan present callbacks).
///
/// These two roles must not block on each other while a present is executing.
/// Proof:
///  - TryEnter() takes mu_ only long enough to observe closed_ and increment
///    active_; it never waits on the closer. If closed it returns false and
///    the caller returns success without swapping/committing.
///  - Exit() takes mu_ only to decrement active_ and notify cv_. It never
///    waits on the closer.
///  - Close() takes mu_, sets closed_, then releases mu_ while waiting on cv_
///    for active_==0 (condition_variable::wait_for). It does not hold mu_
///    while waiting, so TryEnter/Exit can always make progress.
///  - Open() takes mu_, clears closed_, releases mu_. No wait.
///
/// Therefore the raster thread cannot be blocked by Close() except for the
/// brief mu_ critical section, and Close() cannot be blocked indefinitely by
/// raster progress except through active_ not reaching zero (handled by
/// timeout).
class PresentGate {
 public:
  struct CloseResult {
    bool timed_out{false};
    uint32_t wait_ms{0};
    uint32_t executing_at_close{0};
  };

  class ScopedPresent {
   public:
    explicit ScopedPresent(PresentGate& gate)
        : gate_(gate), entered_(gate_.TryEnter()) {}
    // Adopt an already-entered gate slot (caller has called TryEnter and got
    // true). Used where acquire and present are separate callbacks.
    ScopedPresent(PresentGate& gate, bool adopt)
        : gate_(gate), entered_(adopt) {}
    ~ScopedPresent() {
      if (entered_) {
        gate_.Exit();
      }
    }
    ScopedPresent(const ScopedPresent&) = delete;
    ScopedPresent& operator=(const ScopedPresent&) = delete;
    [[nodiscard]] bool entered() const { return entered_; }

   private:
    PresentGate& gate_;
    bool entered_;
  };

  static constexpr uint32_t kGateCloseTimeoutMs = 200;

  CloseResult Close(uint32_t timeout_ms = kGateCloseTimeoutMs) {
    const auto start = std::chrono::steady_clock::now();
    CloseResult result{};
    std::unique_lock<std::mutex> lock(mu_);
    closed_ = true;
    result.executing_at_close = active_;
    const bool drained = cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                      [this] { return active_ == 0; });
    const auto end = std::chrono::steady_clock::now();
    result.wait_ms = static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(end - start)
            .count());
    result.timed_out = !drained;
    // closed_ stays true on timeout: caller must not swap/commit after a
    // failed drain, per Step 2 design.
    return result;
  }

  void Open() {
    {
      const std::lock_guard<std::mutex> lock(mu_);
      closed_ = false;
    }
    cv_.notify_all();
  }

  [[nodiscard]] bool IsClosed() const {
    const std::lock_guard<std::mutex> lock(mu_);
    return closed_;
  }

  [[nodiscard]] uint32_t Active() const {
    const std::lock_guard<std::mutex> lock(mu_);
    return active_;
  }

  // Returns true when the caller may present; caller MUST call Exit() when
  // entered. Returns false when gate is closed; caller must not swap/commit.
  [[nodiscard]] bool TryEnter() {
    const std::lock_guard<std::mutex> lock(mu_);
    if (closed_) {
      return false;
    }
    ++active_;
    return true;
  }

  void Exit() {
    std::unique_lock<std::mutex> lock(mu_);
    if (active_ > 0) {
      --active_;
    }
    const bool notify = active_ == 0;
    lock.unlock();
    if (notify) {
      cv_.notify_all();
    }
  }

 private:
  mutable std::mutex mu_;
  std::condition_variable cv_;
  bool closed_{false};
  uint32_t active_{0};
};

}  // namespace backend

#endif  // SHELL_BACKEND_PRESENT_GATE_H_
