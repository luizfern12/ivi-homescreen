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

// DIAGNOSTICS ONLY (drop this commit before release). See hide_probe.h.

#include "diag/hide_probe.h"

#include <chrono>
#include <csignal>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unistd.h>

#include <asio/post.hpp>
#include <asio/signal_set.hpp>
#include <asio/steady_timer.hpp>

#include "backend/backend.h"
#if BUILD_BACKEND_WAYLAND_EGL
#include "backend/wayland_egl/wayland_egl.h"
#endif
#include "logging/logging.h"
#include "task_runner.h"
#include "view/flutter_view.h"

namespace ivi::diag {
namespace {

int EnvInt(const char* name, const int fallback) {
  const char* raw = std::getenv(name);
  if (raw == nullptr || *raw == '\0') {
    return fallback;
  }
  const int value = std::atoi(raw);
  return value > 0 ? value : fallback;
}

bool EnvIsOne(const char* name) {
  const char* raw = std::getenv(name);
  return raw != nullptr && std::string_view(raw) == "1";
}

bool HideMarkStderrEnabled() {
  static const bool enabled = EnvIsOne("SIGG_HIDE_MARK_STDERR");
  return enabled;
}

void HideMark(const char* msg) {
  if (!HideMarkStderrEnabled()) {
    return;
  }
  std::fprintf(stderr, "%s\n", msg);
  std::fflush(stderr);
}

void HideMarkf(const std::string& msg) {
  if (!HideMarkStderrEnabled()) {
    return;
  }
  std::fprintf(stderr, "%s\n", msg.c_str());
  std::fflush(stderr);
}

void LogHideOutcome(FlutterView* view, const bool ok) {
  Backend* backend = view->GetBackend();
  const bool parked = backend != nullptr && backend->IsVsyncParked();
  ihs::log::info("[HideProbe] hide outcome ok={} parked={}", ok, parked);
  if (ok) {
    HideMark("[HideMark] hide-complete");
  }
}

void LogShowOutcome(FlutterView* view) {
  Backend* backend = view->GetBackend();
  const bool parked = backend != nullptr && backend->IsVsyncParked();
  ihs::log::info("[HideProbe] show outcome parked={}", parked);
}

uint64_t NowMs() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

void ArmShowToFirstPresent() {
  const uint64_t ns = static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
  ProbeCounters().show_armed_ns.store(ns, std::memory_order_release);
  ProbeCounters().first_swap_mark_armed.store(1, std::memory_order_release);
}

void DoShow(const std::shared_ptr<TaskRunner>& runner_sp, FlutterView* view,
            const char* reason) {
  ihs::log::info("[HideProbe] show firing reason={} now_ms={}", reason,
                 NowMs());
  // Show() must run on the platform thread, like the channel.
  asio::post(*runner_sp->GetStrandContext(), [view, reason]() {
    ihs::log::info("[HideProbe] show on strand reason={} now_ms={}", reason,
                   NowMs());
    HideMark("[HideMark] show-call");
    ArmShowToFirstPresent();
    view->Show();
    LogShowOutcome(view);
  });
}

// Counter summary; prints deltas since the previous line so a hidden stretch
// shows swaps=0 presents=0 batons=0 while idle.
void DiagTick(const std::shared_ptr<asio::steady_timer>& timer,
              const int interval_ms) {
  const uint64_t swaps =
      ProbeCounters().swaps.exchange(0, std::memory_order_relaxed);
  const uint64_t presents =
      ProbeCounters().presents.exchange(0, std::memory_order_relaxed);
  const uint64_t batons =
      ProbeCounters().batons.exchange(0, std::memory_order_relaxed);
  const uint64_t gate_skipped =
      ProbeCounters().gate_skipped.exchange(0, std::memory_order_relaxed);
  const uint64_t gate_close =
      ProbeCounters().gate_close.exchange(0, std::memory_order_relaxed);
  const uint64_t gate_timeout =
      ProbeCounters().gate_timeout.exchange(0, std::memory_order_relaxed);
  const uint64_t gate_wait_ms =
      ProbeCounters().gate_wait_ms.exchange(0, std::memory_order_relaxed);
  const uint64_t gate_exec =
      ProbeCounters().gate_exec_at_close.exchange(0, std::memory_order_relaxed);
  ihs::log::info(
      "[HideProbe] diag now_ms={} swaps={} presents={} batons={} "
      "gate_skipped={} gate_close={} gate_timeout={} gate_wait_ms={} "
      "gate_exec_at_close={}",
      NowMs(), swaps, presents, batons, gate_skipped, gate_close, gate_timeout,
      gate_wait_ms, gate_exec);

  timer->expires_after(std::chrono::milliseconds(interval_ms));
  timer->async_wait([timer, interval_ms](const asio::error_code& ec) {
    if (!ec) {
      DiagTick(timer, interval_ms);
    }
  });
}

}  // namespace

void StartHideProbeIfEnabled(FlutterView* view, TaskRunner* runner) {
  if (!EnvIsOne("SIGG_HIDE_PROBE") || view == nullptr || runner == nullptr) {
    return;
  }
  if (runner->GetIoContext() == nullptr ||
      runner->GetStrandContext() == nullptr) {
    ihs::log::warn("[HideProbe] no platform runner; probe not armed");
    return;
  }

  const int at_ms = EnvInt("SIGG_HIDE_AT_MS", 2000);
  const int hold_ms = EnvInt("SIGG_HIDE_HOLD_MS", 3000);
  const bool show_on_signal = EnvIsOne("SIGG_HIDE_SHOW_ON_SIGNAL");
  const int stress_n = EnvInt("SIGG_HIDE_STRESS", 0);
  ihs::log::info(
      "[HideProbe] armed: hide at {} ms, show after {} ms hold, "
      "show_on_signal={} stress={}",
      at_ms, hold_ms, show_on_signal, stress_n);

  // shared_ptr<TaskRunner> is not owned here (the engine owns it); this is a
  // diag-only capture of a raw pointer, kept so the handler can hop to the
  // platform strand. The probe runs for the lifetime of the test process.
  auto runner_sp = std::shared_ptr<TaskRunner>(runner, [](TaskRunner*) {});

  auto* io = runner->GetIoContext();
  auto hide_timer = std::make_shared<asio::steady_timer>(*io);

  if (show_on_signal) {
    // Safe signal handling: asio::signal_set delivers the signal as a normal
    // io_context handler (no logging/allocation in a signal handler). The
    // show is posted to the platform strand from that handler.
    auto signals = std::make_shared<asio::signal_set>(*io, SIGUSR1);
    signals->async_wait([view, runner_sp, signals](const asio::error_code& ec,
                                                   int /*signo*/) {
      if (ec) {
        ihs::log::info("[HideProbe] signal wait ended ec={}", ec.message());
        return;
      }
      DoShow(runner_sp, view, "SIGUSR1");
      // One-shot: do not re-arm; the probe is for a single controlled run.
      (void)signals;
    });
    ihs::log::info("[HideProbe] waiting for SIGUSR1 to show (pid={})",
                   static_cast<int>(getpid()));
  }

  const bool gate_only = EnvIsOne("SIGG_GATE_ONLY_PROBE");
  if (gate_only) {
    ihs::log::info("[HideProbe] gate-only probe armed: close at {} ms, open after {} ms",
                   at_ms, hold_ms);
    hide_timer->expires_after(std::chrono::milliseconds(at_ms));
    hide_timer->async_wait([view, runner_sp, hide_timer, hold_ms](const asio::error_code& ec) {
      if (ec) return;
      asio::post(*runner_sp->GetStrandContext(), [view, runner_sp, hide_timer, hold_ms]() {
        auto* backend = view->GetBackend();
        if (!backend) return;
        const auto gate = backend->ClosePresentGate();
        ihs::log::info("[HideProbe] gate-only close timed_out={} wait_ms={} executing_at_close={}",
                       gate.timed_out, gate.wait_ms, gate.executing_at_close);
        HideMark("[HideMark] gate-closed");
        hide_timer->expires_after(std::chrono::milliseconds(hold_ms));
        hide_timer->async_wait([view, runner_sp, hide_timer](const asio::error_code& ec2) {
          (void)hide_timer;
          if (ec2) return;
          asio::post(*runner_sp->GetStrandContext(), [view]() {
            auto* backend = view->GetBackend();
            if (!backend) return;
#if BUILD_BACKEND_WAYLAND_EGL
            if (auto* egl = dynamic_cast<WaylandEglBackend*>(backend)) {
              egl->InvalidateDamageHistoryIfSkipped();
            }
#endif
            backend->OpenPresentGate();
            ihs::log::info("[HideProbe] gate-only open");
            HideMark("[HideMark] gate-open");
          });
        });
      });
    });
  } else if (stress_n > 0) {
    // DIAGNOSTICS ONLY: SIGG_HIDE_STRESS=N runs N hide/show cycles with random
    // 0..500ms gaps. Logs per cycle hide-ok/executing-at-close/close-wait-ms and
    // "cycle k done". Keeps probe behavior for other envs unchanged.
    auto stress_state = std::make_shared<std::pair<int, uint32_t>>(0, 0u);
    auto rng = std::make_shared<uint32_t>(12345u);
    std::function<void()> run_cycle;
    run_cycle = [view, runner_sp, hide_timer, stress_n, stress_state, rng, run_cycle]() mutable {
      const int k = ++stress_state->first;
      if (k > stress_n) {
        ihs::log::info("[HideProbe] stress complete cycles={}", stress_n);
        return;
      }
      asio::post(*runner_sp->GetStrandContext(), [view, runner_sp, hide_timer, stress_n, stress_state, rng, run_cycle, k]() mutable {
        auto* backend = view->GetBackend();
        const bool hide_ok = view->Hide();
        const uint64_t wait_ms = ProbeCounters().gate_wait_ms.load(std::memory_order_relaxed);
        const uint64_t exec = ProbeCounters().gate_exec_at_close.load(std::memory_order_relaxed);
        const uint64_t gate_timeout_count =
            ProbeCounters().gate_timeout.load(std::memory_order_relaxed);
        ihs::log::info(
            "[HideProbe] cycle {} hide-ok={} executing-at-close={} close-wait-ms={} timed-out={}",
            k, hide_ok, exec, wait_ms, gate_timeout_count > 0);
        HideMarkf("[HideMark] cycle " + std::to_string(k) + " hide-complete");
        // Small random hold 0..500ms before show, then 0..500ms before next cycle.
        *rng = (*rng * 1664525u + 1013904223u);
        const int hold = static_cast<int>(*rng % 501u);
        hide_timer->expires_after(std::chrono::milliseconds(hold));
        hide_timer->async_wait([view, runner_sp, hide_timer, stress_n, stress_state, rng, run_cycle, k](const asio::error_code& ec2) mutable {
          if (ec2) {
            ihs::log::info("[HideProbe] stress show timer ended ec={}", ec2.message());
            return;
          }
          asio::post(*runner_sp->GetStrandContext(), [view, runner_sp, hide_timer, stress_n, stress_state, rng, run_cycle, k]() mutable {
            ihs::log::info("[HideProbe] cycle {} show", k);
            HideMarkf("[HideMark] cycle " + std::to_string(k) + " show-call");
            ArmShowToFirstPresent();
            view->Show();
            ihs::log::info("[HideProbe] cycle {} done", k);
            *rng = (*rng * 1664525u + 1013904223u);
            const int gap = static_cast<int>(*rng % 501u);
            hide_timer->expires_after(std::chrono::milliseconds(gap));
            hide_timer->async_wait([run_cycle](const asio::error_code& ec3) mutable {
              if (!ec3) {
                run_cycle();
              }
            });
          });
        });
      });
    };

    hide_timer->expires_after(std::chrono::milliseconds(at_ms));
    hide_timer->async_wait([run_cycle](const asio::error_code& ec) mutable {
      if (!ec) {
        run_cycle();
      }
    });
  } else {
    hide_timer->expires_after(std::chrono::milliseconds(at_ms));
    hide_timer->async_wait([view, runner_sp, hide_timer, hold_ms,
                            show_on_signal](const asio::error_code& ec) {
      if (ec) {
        ihs::log::info("[HideProbe] hide timer ended ec={}", ec.message());
        return;
      }
      // Hide()/Show() must run on the platform thread, like the channel.
      asio::post(*runner_sp->GetStrandContext(),
                 [view, runner_sp, hide_timer, hold_ms, show_on_signal]() {
                   LogHideOutcome(view, view->Hide());
                   if (show_on_signal) {
                     ihs::log::info(
                         "[HideProbe] hidden; waiting for SIGUSR1 to show");
                     return;
                   }
                   hide_timer->expires_after(std::chrono::milliseconds(hold_ms));
                   // Keep hide_timer alive in the show callback: without this,
                   // the hide callback's closure (the only owner) is destroyed
                   // after scheduling the wait, destroying the timer and
                   // cancelling the pending show.
                   hide_timer->async_wait(
                       [view, runner_sp, hide_timer](const asio::error_code& ec2) {
                         (void)hide_timer;
                         if (ec2) {
                           ihs::log::info("[HideProbe] show timer ended ec={}",
                                          ec2.message());
                           return;
                         }
                         DoShow(runner_sp, view, "timer");
                       });
                 });
    });
  }

  if (EnvIsOne("IVI_HIDE_DIAG")) {
    const int diag_ms = EnvInt("IVI_HIDE_DIAG_INTERVAL_MS", 1000);
    ihs::log::info("[HideProbe] diag interval {} ms", diag_ms);
    auto diag_timer = std::make_shared<asio::steady_timer>(*io);
    DiagTick(diag_timer, diag_ms);
  }
}

}  // namespace ivi::diag
