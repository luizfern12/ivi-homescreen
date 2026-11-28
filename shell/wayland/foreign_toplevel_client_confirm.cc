/*
 * Copyright 2026 Toyota Connected North America
 * Licensed under the Apache License, Version 2.0. */
#include "wayland/foreign_toplevel_client.h"
#include <asio/steady_timer.hpp>
#include "logging/logging.h"
namespace ivi {

void ForeignToplevelClient::ConfirmMinimized(bool want, asio::io_context* ioc,
    std::function<void(ConfirmResult)> cb) {
  CancelPendingConfirm();
  pending_ = std::make_unique<PendingConfirm>();
  pending_->want = want; pending_->started_ms = NowMs(); pending_->cb = std::move(cb);
  auto* h = our_handle();
  if (h && h->have_done && h->minimized == want) {
    ConfirmResult r; r.confirmed=true; r.ok=true; r.request_to_event_ms=0; r.state_flags=h->state_flags();
    auto p = std::move(pending_); auto done = std::move(p->cb); p->done=true; done(r); return;
  }
  if (!ioc) {
    ConfirmResult r; r.ok=false; r.timed_out=true; r.error="no-io-context";
    auto p = std::move(pending_); auto done = std::move(p->cb); p->done=true; done(r); return;
  }
  pending_->timer = std::make_shared<asio::steady_timer>(*ioc);
  pending_->timer->expires_after(std::chrono::milliseconds(kMinimizeConfirmTimeoutMs));
  auto timer = pending_->timer;
  timer->async_wait([this, timer](const asio::error_code& ec) {
    if (ec) return; // cancelled
    if (!pending_ || pending_->done) return;
    ConfirmResult r; r.timed_out=true; r.ok=false;
    r.request_to_event_ms = NowMs() - pending_->started_ms;
    if (auto* hh = our_handle()) r.state_flags = hh->state_flags();
    r.error = pending_->want ? "minimize-timeout" : "restore-timeout";
    ihs::log::warn("[ForeignToplevel] confirm timeout want_minimized={} ms={}", pending_->want, r.request_to_event_ms);
    auto p = std::move(pending_); p->done=true; auto done = std::move(p->cb); done(r);
  });
}

void ForeignToplevelClient::MaybeFireConfirm(Handle* h) {
  if (!pending_ || pending_->done) return;
  if (!h || h->minimized != pending_->want) return;
  // Only fire for own handle
  auto* own = our_handle();
  if (own != h) return;
  ConfirmResult r; r.confirmed=true; r.ok=true; r.state_flags=h->state_flags();
  r.request_to_event_ms = NowMs() - pending_->started_ms;
  if (pending_->timer) { pending_->timer->cancel(); }
  auto p = std::move(pending_); p->done=true; auto done = std::move(p->cb);
  ihs::log::info("[ForeignToplevel] confirm want_minimized={} ms={}", r.state_flags.empty()?false:(r.confirmed&&p->want), r.request_to_event_ms);
  done(r);
}

void ForeignToplevelClient::CancelPendingConfirm() {
  if (!pending_) return;
  if (pending_->timer) { pending_->timer->cancel(); }
  pending_->done = true;
  pending_.reset();
}

void ForeignToplevelClient::Reset() {
  CancelPendingConfirm();
  for (auto& [p, h] : handles_) {
    (void)h;
    if (p && reinterpret_cast<uintptr_t>(p) >= 0x10000) wl_proxy_destroy(p);
  }
  handles_.clear(); closed_.clear();
  if (manager_.Get()) { manager_.Get()->Stop(); manager_.Reset(); }
  std::lock_guard<std::mutex> l(mu_); synced_ = false;
}
}  // namespace ivi
