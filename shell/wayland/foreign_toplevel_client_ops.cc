/*
 * Copyright 2026 Toyota Connected North America
 * Licensed under the Apache License, Version 2.0. */
#include "wayland/foreign_toplevel_client.h"
#include <algorithm>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include "logging/logging.h"
namespace ivi {

void ForeignToplevelClient::SweepClosed() {
  if (closed_.empty()) return;
  for (wl_proxy* p : closed_) {
    auto it = handles_.find(p); if (it == handles_.end()) continue;
    if (it->second->GetProxy()) wl_proxy_destroy(it->second->GetProxy());
    handles_.erase(it);
  }
  closed_.clear();
}

ForeignToplevelClient::Handle* ForeignToplevelClient::our_handle() const {
  std::string wanted; { std::lock_guard<std::mutex> l(mu_); wanted = app_id_; }
  if (wanted.empty()) return nullptr;
  Handle* match = nullptr; int n = 0;
  for (auto& [p,h] : handles_) {
    if (!h->closed && h->app_id == wanted) { match = h.get(); ++n; }
  }
  return n == 1 ? match : nullptr;
}

ForeignToplevelClient::FindResult ForeignToplevelClient::FindOwn(
    std::string* error, std::vector<HandleInfo>* out) const {
  if (out) { out->clear(); for (auto& [p,h] : handles_) if (!h->closed) out->push_back(h->info()); }
  std::string wanted; bool synced=false;
  { std::lock_guard<std::mutex> l(mu_); wanted = app_id_; synced = synced_; }
  if (wanted.empty()) { if (error) *error = "app_id-empty"; return FindResult::kNotFound; }
  if (!synced) { if (error) *error = "not-synced"; return FindResult::kNotSynced; }
  int n=0; for (auto& [p,h]:handles_) if (!h->closed && h->app_id==wanted) ++n;
  if (n==1) return FindResult::kOk;
  if (n==0) { if (error) *error="toplevel-not-found"; return FindResult::kNotFound; }
  if (error) *error="ambiguous";
  ihs::log::error("[ForeignToplevel] ambiguous app_id='{}' matches={}", wanted, n);
  for (auto& [p,h]:handles_) if (!h->closed) ihs::log::error("[ForeignToplevel] handle app_id='{}' title='{}' min={} max={} act={} fs={}", h->app_id,h->title,h->minimized,h->maximized,h->activated,h->fullscreen);
  return FindResult::kAmbiguous;
}

std::vector<ForeignToplevelClient::HandleInfo> ForeignToplevelClient::SnapshotHandles() const {
  std::vector<HandleInfo> v; for (auto& [p,h]:handles_) if(!h->closed) v.push_back(h->info()); return v;
}

void ForeignToplevelClient::Minimize() {
  auto* h = our_handle();
  if (!h) { ihs::log::warn("[ForeignToplevel] minimize: no own handle"); return; }
  ihs::log::info("[ForeignToplevel] minimize request app_id='{}'", h->app_id);
  h->SetMinimized();
  if (display_) wl_display_flush(display_);
}
void ForeignToplevelClient::RequestMinimize() { Minimize(); }

void ForeignToplevelClient::Restore(wl_seat* seat) {
  auto* h = our_handle();
  if (!h) { ihs::log::warn("[ForeignToplevel] restore: no own handle"); return; }
  ihs::log::info("[ForeignToplevel] restore request app_id='{}' seat={}", h->app_id, seat!=nullptr);
  h->UnsetMinimized();
  if (seat) h->Activate(reinterpret_cast<wl_proxy*>(seat));
  else ihs::log::warn("[ForeignToplevel] restore: no seat, skipping activate");
  if (display_) wl_display_flush(display_);
}
void ForeignToplevelClient::RequestRestore(wl_seat* seat) { Restore(seat); }

ForeignToplevelClient::Handle* ForeignToplevelClient::InjectHandleForTest(std::string_view app_id) {
  auto h = std::make_unique<Handle>();
  h->owner = this; h->app_id = std::string(app_id); h->have_done = false;
  auto* raw = reinterpret_cast<wl_proxy*>(static_cast<uintptr_t>(0x1000 + handles_.size()));
  handles_[raw] = std::move(h);
  return handles_[raw].get();
}

void ForeignToplevelClient::Manager::OnToplevel(wl_proxy* t) { if (owner) owner->OnToplevel(t); }
void ForeignToplevelClient::Manager::OnFinished() { if (owner) owner->OnFinished(); }
} // namespace ivi
