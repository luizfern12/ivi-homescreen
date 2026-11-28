/*
 * Copyright 2026 Toyota Connected North America
 * Licensed under the Apache License, Version 2.0. */
#include "wayland/foreign_toplevel_client.h"
#include <algorithm>
#include <chrono>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <wl/proxy_impl.hpp>
#include "logging/logging.h"
namespace ivi {
namespace ftc = wlr_foreign_toplevel_management_unstable_v1::client;

ForeignToplevelClient::~ForeignToplevelClient() { Reset(); }

uint64_t ForeignToplevelClient::NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool ForeignToplevelClient::TryBindGlobal(wl_registry* registry, uint32_t name,
    std::string_view interface, uint32_t version) {
  if (interface != ftc::zwlr_foreign_toplevel_manager_v1_traits::interface_name) {
    ihs::log::info("[ForeignToplevel] ignore iface={} expected={}", interface, ftc::zwlr_foreign_toplevel_manager_v1_traits::interface_name);
    return false;
  }
  if (manager_.Get()) return true;
  display_ = wl_proxy_get_display(reinterpret_cast<wl_proxy*>(registry));
  const uint32_t bind_ver = std::min(version, ftc::zwlr_foreign_toplevel_manager_v1_traits::version);
  auto* raw = static_cast<wl_proxy*>(wl_registry_bind(registry, name,
      &ftc::zwlr_foreign_toplevel_manager_v1_traits::wl_iface(), bind_ver));
  if (!raw) { ihs::log::warn("[ForeignToplevel] manager bind failed"); return true; }
  manager_.Get()->owner = this; manager_.Get()->_SetProxy(raw);
  { std::lock_guard<std::mutex> l(mu_); synced_ = false; }
  ihs::log::info("[ForeignToplevel] bound manager v{} name={} app_id='{}' proxy={}", bind_ver, name, app_id_, fmt::ptr(raw));
  return true;
}

void ForeignToplevelClient::set_app_id(std::string_view app_id) {
  std::lock_guard<std::mutex> l(mu_); app_id_ = std::string(app_id);
}
bool ForeignToplevelClient::is_ours(const std::string_view& app_id) const {
  std::lock_guard<std::mutex> l(mu_); return !app_id_.empty() && app_id == app_id_;
}

void ForeignToplevelClient::Handle::OnState(wl_array* state) {
  pending_min = pending_max = pending_act = pending_fs = false;
  if (state && state->size >= sizeof(uint32_t)) {
    const auto* data = static_cast<const uint32_t*>(state->data);
    for (size_t i = 0, n = state->size / sizeof(uint32_t); i < n; ++i) {
      using S = ftc::ZwlrForeignToplevelHandleV1State;
      auto v = data[i];
      if (v == static_cast<uint32_t>(S::Minimized)) pending_min = true;
      if (v == static_cast<uint32_t>(S::Maximized)) pending_max = true;
      if (v == static_cast<uint32_t>(S::Activated)) pending_act = true;
      if (v == static_cast<uint32_t>(S::Fullscreen)) pending_fs = true;
    }
  }
  have_state = true;
}

std::vector<uint32_t> ForeignToplevelClient::Handle::state_flags() const {
  std::vector<uint32_t> f; using S = ftc::ZwlrForeignToplevelHandleV1State;
  if (minimized) f.push_back(static_cast<uint32_t>(S::Minimized));
  if (maximized) f.push_back(static_cast<uint32_t>(S::Maximized));
  if (activated) f.push_back(static_cast<uint32_t>(S::Activated));
  if (fullscreen) f.push_back(static_cast<uint32_t>(S::Fullscreen));
  return f;
}

void ForeignToplevelClient::Handle::OnDone() {
  if (have_state) { minimized=pending_min; maximized=pending_max; activated=pending_act; fullscreen=pending_fs; }
  have_done = true;
  ihs::log::info("[ForeignToplevel] done app_id='{}' title='{}' min={} max={} act={} fs={}",
                 app_id, title, minimized, maximized, activated, fullscreen);
  if (owner) owner->MaybeFireConfirm(this);
}

void ForeignToplevelClient::Handle::OnClosed() {
  closed = true; if (owner && GetProxy()) owner->closed_.push_back(GetProxy());
}

void ForeignToplevelClient::OnToplevel(wl_proxy* toplevel) {
  SweepClosed();
  if (!toplevel) return;
  auto h = std::make_unique<Handle>(); h->owner = this;
  auto& slot = handles_[toplevel]; slot = std::move(h); slot->_SetProxy(toplevel);
  ihs::log::info("[ForeignToplevel] handle created proxy={}", reinterpret_cast<void*>(toplevel));
}

void ForeignToplevelClient::OnFinished() { ihs::log::warn("[ForeignToplevel] manager finished"); Reset(); }

void ForeignToplevelClient::MarkSynced() {
  std::lock_guard<std::mutex> l(mu_); synced_ = true;
  ihs::log::info("[ForeignToplevel] synced handles={}", handles_.size());
}
}  // namespace ivi
