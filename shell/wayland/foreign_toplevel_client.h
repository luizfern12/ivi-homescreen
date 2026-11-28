/*
 * Copyright 2026 Toyota Connected North America
 * Licensed under the Apache License, Version 2.0. */
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include "logging/logging.h"
#include <string_view>
#include <vector>
#include <wayland-client.h>
#include <wl/wl_ptr.hpp>
#include "foreign_toplevel_management_client.hpp"
struct wl_registry; struct wl_seat;
namespace asio { class io_context; }
#include <asio/steady_timer.hpp>
namespace ivi {
namespace ftc = wlr_foreign_toplevel_management_unstable_v1::client;
class ForeignToplevelClient {
 public:
  enum class FindResult { kOk, kNotFound, kAmbiguous, kNotSynced };
  struct HandleInfo { std::string app_id, title; bool minimized=false,maximized=false,activated=false,fullscreen=false; };
  struct ConfirmResult { bool confirmed=false,timed_out=false,ok=false; uint64_t request_to_event_ms=0; std::vector<uint32_t> state_flags; std::string error; };
  static constexpr int kMinimizeConfirmTimeoutMs = 1000;

  ForeignToplevelClient() = default;
  ~ForeignToplevelClient();
  ForeignToplevelClient(const ForeignToplevelClient&) = delete;
  ForeignToplevelClient& operator=(const ForeignToplevelClient&) = delete;

  bool TryBindGlobal(wl_registry* registry, uint32_t name, std::string_view interface, uint32_t version);
  void set_app_id(std::string_view app_id);
  std::string app_id() const { std::lock_guard<std::mutex> l(mu_); return app_id_; }
  bool bound() const { return manager_.Get() != nullptr; }
  bool synced() const { std::lock_guard<std::mutex> l(mu_); return synced_; }
  void MarkSynced(); // reactor thread, after initial toplevel/done pass
  // Reactor thread only:
  FindResult FindOwn(std::string* error, std::vector<HandleInfo>* handles) const;
  void Minimize(); // set_minimized+flush, reactor
  void Restore(wl_seat* seat);          // unset_minimized+activate+flush, reactor
  void RequestMinimize(); // alias for readability
  void RequestRestore(wl_seat* seat);
  // Register one-shot confirm; fires on reactor when own handle minimized==want on done, or timeout.
  void ConfirmMinimized(bool want, asio::io_context* ioc,
                        std::function<void(ConfirmResult)> cb);
  void CancelPendingConfirm(); // reactor thread
  std::vector<HandleInfo> SnapshotHandles() const; // reactor thread
  void Reset(); // before wl_display_disconnect

 private:
  class Manager final : public ftc::CZwlrForeignToplevelManagerV1<Manager> {
   public:
    void OnToplevel(wl_proxy* toplevel) override;
    void OnFinished() override;
    ForeignToplevelClient* owner = nullptr;
  };
  struct PendingConfirm {
    bool want=false; uint64_t started_ms=0; bool done=false;
    std::function<void(ConfirmResult)> cb;
    std::shared_ptr<asio::steady_timer> timer;
  };
 public: // Handle public for test access via proxy methods; kept small.
  struct Handle final : public ftc::CZwlrForeignToplevelHandleV1<Handle> {
    ForeignToplevelClient* owner = nullptr;
    std::string app_id, title;
    bool minimized=false,maximized=false,activated=false,fullscreen=false;
    bool pending_min=false,pending_max=false,pending_act=false,pending_fs=false;
    bool have_state=false, have_done=false, closed=false;
    void OnTitle(const char* t) override { title = t ? t : ""; }
    void OnAppId(const char* id) override {
      app_id = id ? id : "";
      ihs::log::info("[ForeignToplevel] app_id='{}' handle={}", app_id, fmt::ptr(this));
    }
    void OnState(wl_array* state) override;
    void OnDone() override;
    void OnClosed() override;
    HandleInfo info() const { return {app_id,title,minimized,maximized,activated,fullscreen}; }
    std::vector<uint32_t> state_flags() const;
  };
  void MarkSyncedForTest() { MarkSynced(); }
  Handle* InjectHandleForTest(std::string_view app_id);
  Handle* FindOwnHandleForTest() const { return const_cast<ForeignToplevelClient*>(this)->our_handle(); }
 private:
  Handle* our_handle() const;
  bool is_ours(const std::string_view& app_id) const;
  void OnToplevel(wl_proxy* toplevel);
  void OnFinished();
  void SweepClosed();
  void MaybeFireConfirm(Handle* h);
  void CompleteConfirm(PendingConfirm* p, ConfirmResult r);
  static uint64_t NowMs();

  wl::WlPtr<Manager> manager_;
  std::map<wl_proxy*, std::unique_ptr<Handle>> handles_;
  std::vector<wl_proxy*> closed_;
  mutable std::mutex mu_;
  std::string app_id_;
  bool synced_ = false;
  std::unique_ptr<PendingConfirm> pending_;
  wl_display* display_ = nullptr; // for flush, not owned
};
}  // namespace ivi
