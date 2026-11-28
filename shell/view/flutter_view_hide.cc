/*
 * Copyright 2026 Toyota Connected North America
 * Licensed under the Apache License, Version 2.0. */
#include "flutter_view.h"
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include "backend/backend.h"
#include "logging/logging.h"
#include "wayland/display.h"
#include "wayland/foreign_toplevel_client.h"
#if BUILD_BACKEND_WAYLAND_EGL
#include "backend/wayland_egl/wayland_egl.h"
#endif
#include "diag/hide_probe.h"

namespace {
struct OnceFlag { std::atomic<bool> done{false}; bool claim() { bool e=false; return done.compare_exchange_strong(e,true); } };
}  // namespace

void FlutterView::HideAsync(std::function<void(HideResult)> cb) {
  auto once = std::make_shared<OnceFlag>();
  auto reply = [this, once, cb = std::move(cb)](HideResult r) mutable {
    if (!once->claim()) return;
    auto* tr = GetPlatformTaskRunner();
    if (tr && tr->GetStrandContext()) {
      asio::post(*tr->GetStrandContext(), [cb = std::move(cb), r = std::move(r)]() mutable { cb(std::move(r)); });
    }
  };
  if (m_backend == nullptr || !m_backend->CanParkVsync()) {
    ihs::log::warn("[FlutterView] view {}: hide refused; backend cannot park vsync", m_index);
    HideResult r; r.error_code = "not-parked"; r.error_message = "backend cannot park vsync";
    hide_state_.store(WindowHideState::kVisible); reply(std::move(r)); return;
  }
  if (hide_state_.load() == WindowHideState::kHidden || hide_state_.load() == WindowHideState::kHiding) {
    HideResult r; r.parked = IsAppHidden(); r.minimized = IsAppHidden(); reply(std::move(r)); return;
  }
  hide_state_.store(WindowHideState::kHiding);
  auto* disp = dynamic_cast<Display*>(m_display.get());
  if (!disp || !disp->GetIoContext()) {
    hide_state_.store(WindowHideState::kVisible);
    HideResult r; r.error_code = "no-reactor"; r.error_message = "no Wayland reactor"; reply(std::move(r)); return;
  }
  asio::post(*disp->GetIoContext(), [this, disp, reply]() mutable {
    auto& ft = disp->foreign_toplevel();
    if (!ft.bound()) {
      asio::post(*GetPlatformTaskRunner()->GetStrandContext(), [this, reply]() mutable {
        hide_state_.store(WindowHideState::kVisible);
        HideResult r; r.error_code="minimize-failed"; r.error_message="foreign-toplevel global not bound"; reply(std::move(r));
      }); return;
    }
    std::string err; std::vector<ivi::ForeignToplevelClient::HandleInfo> handles;
    auto fr = ft.FindOwn(&err, &handles);
    if (fr != ivi::ForeignToplevelClient::FindResult::kOk) {
      std::string code = (fr==ivi::ForeignToplevelClient::FindResult::kAmbiguous) ? "minimize-failed" : "toplevel-not-found";
      ihs::log::error("[Hide] view {}: FindOwn failed code={} err={} handles={}", m_index, code, err, handles.size());
      for (auto& h : handles) ihs::log::error("[Hide] handle app_id='{}' title='{}' min={}", h.app_id, h.title, h.minimized);
      asio::post(*GetPlatformTaskRunner()->GetStrandContext(), [this, reply, code, err]() mutable {
        hide_state_.store(WindowHideState::kVisible);
        HideResult r; r.error_code=code; r.error_message=err; reply(std::move(r));
      }); return;
    }
    ft.ConfirmMinimized(true, disp->GetIoContext(), [this, reply](ivi::ForeignToplevelClient::ConfirmResult cr) mutable {
      asio::post(*GetPlatformTaskRunner()->GetStrandContext(), [this, reply, cr = std::move(cr)]() mutable {
        if (cr.ok && cr.confirmed) {
          auto hr = HideWithResult();
          HideResult r; r.parked=hr.parked; r.gate_timed_out=hr.gate_timed_out;
          r.minimized=true; r.minimized_confirmed=true; r.request_to_event_ms=cr.request_to_event_ms;
          if (!r.parked) { r.error_code="not-parked"; r.error_message="backend could not park after minimize"; hide_state_.store(WindowHideState::kVisible); }
          else hide_state_.store(WindowHideState::kHidden);
          reply(std::move(r)); return;
        }
        ihs::log::warn("[Hide] view {}: minimize failed/timeout; rollback", m_index);
        if (m_backend) { m_backend->OpenPresentGate(); }
        SetReason(ivi::SuspendReasons::kAppHidden, false);
        if (m_backend) m_backend->SetVsyncParked(false);
        hide_state_.store(WindowHideState::kVisible);
        // unset_minimized to avoid late compositor event leaving window minimized while app runs
        if (auto* d = dynamic_cast<Display*>(m_display.get()); d && d->GetIoContext()) {
          asio::post(*d->GetIoContext(), [d]() { d->foreign_toplevel().Restore(nullptr); });
        }
        HideResult r; r.error_code="minimize-failed"; r.error_message=cr.error.empty()?"minimize-timeout":cr.error;
        r.request_to_event_ms=cr.request_to_event_ms; reply(std::move(r));
      });
    });
    ft.Minimize();
  });
}

void FlutterView::ShowAsync(std::function<void(bool restored, bool activated, bool unconfirmed, std::string err)> cb) {
  auto once = std::make_shared<OnceFlag>();
  auto reply = [this, once, cb = std::move(cb)](bool restored, bool activated, bool unconfirmed, std::string err) mutable {
    if (!once->claim()) return;
    auto* tr = GetPlatformTaskRunner();
    if (tr && tr->GetStrandContext()) {
      asio::post(*tr->GetStrandContext(), [cb = std::move(cb), restored, activated, unconfirmed, err = std::move(err)]() mutable {
        cb(restored, activated, unconfirmed, std::move(err));
      });
    }
  };
  if (!IsAppHidden() && hide_state_.load() != WindowHideState::kHidden && hide_state_.load() != WindowHideState::kShowing) {
    reply(true, false, false, ""); return;
  }
  hide_state_.store(WindowHideState::kShowing);
  auto* disp = dynamic_cast<Display*>(m_display.get());
  if (!disp || !disp->GetIoContext()) {
    Show(); hide_state_.store(WindowHideState::kVisible); reply(true, false, true, "no-reactor"); return;
  }
  asio::post(*disp->GetIoContext(), [this, disp, reply]() mutable {
    auto& ft = disp->foreign_toplevel();
    if (!ft.bound()) {
      asio::post(*GetPlatformTaskRunner()->GetStrandContext(), [this, reply]() mutable {
        Show(); hide_state_.store(WindowHideState::kVisible); reply(true, false, true, "not-bound");
      }); return;
    }
    std::string err; std::vector<ivi::ForeignToplevelClient::HandleInfo> handles;
    auto fr = ft.FindOwn(&err, &handles);
    wl_seat* seat = disp->GetKeyboardSeat();
    bool activated = false;
    if (fr == ivi::ForeignToplevelClient::FindResult::kOk) {
      ft.ConfirmMinimized(false, disp->GetIoContext(), [this, reply, seat](ivi::ForeignToplevelClient::ConfirmResult cr) mutable {
        asio::post(*GetPlatformTaskRunner()->GetStrandContext(), [this, reply, cr = std::move(cr), activated = (seat!=nullptr)]() mutable {
          Show();
          hide_state_.store(WindowHideState::kVisible);
          if (cr.ok && cr.confirmed) reply(true, activated, false, "");
          else reply(true, activated, true, cr.error.empty()?"restore-unconfirmed":cr.error);
        });
      });
      ft.Restore(seat);
      if (!seat) ihs::log::warn("[Show] view {}: no seat, skipped activate, activated=false", m_index);
    } else {
      ihs::log::warn("[Show] view {}: FindOwn failed on restore err={}, still Show()", m_index, err);
      asio::post(*GetPlatformTaskRunner()->GetStrandContext(), [this, reply, err]() mutable {
        Show(); hide_state_.store(WindowHideState::kVisible); reply(true, false, true, err);
      });
    }
  });
}
