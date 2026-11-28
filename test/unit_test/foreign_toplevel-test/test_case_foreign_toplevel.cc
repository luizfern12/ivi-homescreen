#include <gtest/gtest.h>
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <chrono>
#include <thread>
#include "wayland/foreign_toplevel_client.h"

using ivi::ForeignToplevelClient;

TEST(ForeignToplevel, StateBeforeDoneDoesNotConfirm) {
  ForeignToplevelClient c;
  c.set_app_id("app");
  c.MarkSyncedForTest();
  auto* h = c.InjectHandleForTest("app");
  ASSERT_NE(h, nullptr);
  asio::io_context ioc;
  bool fired = false;
  ForeignToplevelClient::ConfirmResult got;
  c.ConfirmMinimized(true, &ioc, [&](ForeignToplevelClient::ConfirmResult r){ fired=true; got=r; });
  wl_array arr{}; uint32_t v = 1; // Minimized
  arr.size = sizeof(v); arr.data = &v; arr.alloc = sizeof(v);
  h->OnState(&arr); // state before done: should not confirm
  ioc.poll();
  EXPECT_FALSE(fired);
  h->OnDone();
  ioc.poll();
  EXPECT_TRUE(fired);
  EXPECT_TRUE(got.confirmed);
  EXPECT_TRUE(got.ok);
}

TEST(ForeignToplevel, DoneWithWantedFlagConfirms) {
  ForeignToplevelClient c; c.set_app_id("app"); c.MarkSyncedForTest();
  auto* h = c.InjectHandleForTest("app");
  asio::io_context ioc; bool fired=false; ForeignToplevelClient::ConfirmResult got;
  c.ConfirmMinimized(true, &ioc, [&](ForeignToplevelClient::ConfirmResult r){ fired=true; got=r; });
  wl_array arr{}; uint32_t v = 1; arr.size=sizeof(v); arr.data=&v; arr.alloc=sizeof(v);
  h->OnState(&arr); h->OnDone();
  ioc.poll();
  EXPECT_TRUE(fired);
  EXPECT_TRUE(got.confirmed);
  EXPECT_FALSE(got.timed_out);
}

TEST(ForeignToplevel, TimeoutFiresOnce) {
  ForeignToplevelClient c; c.set_app_id("app"); c.MarkSyncedForTest();
  c.InjectHandleForTest("app");
  asio::io_context ioc; int count=0;
  c.ConfirmMinimized(true, &ioc, [&](ForeignToplevelClient::ConfirmResult r){ (void)r; ++count; });
  // run timeout
  auto t0 = std::chrono::steady_clock::now();
  while (count==0 && std::chrono::steady_clock::now()-t0 < std::chrono::milliseconds(1500)) {
    ioc.run_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(count, 1);
  ioc.run_for(std::chrono::milliseconds(50));
  EXPECT_EQ(count, 1);
}

TEST(ForeignToplevel, LateEventAfterTimeoutIgnored) {
  ForeignToplevelClient c; c.set_app_id("app"); c.MarkSyncedForTest();
  auto* h = c.InjectHandleForTest("app");
  asio::io_context ioc; int count=0; ForeignToplevelClient::ConfirmResult last;
  c.ConfirmMinimized(true, &ioc, [&](ForeignToplevelClient::ConfirmResult r){ ++count; last=r; });
  auto t0 = std::chrono::steady_clock::now();
  while (count==0 && std::chrono::steady_clock::now()-t0 < std::chrono::milliseconds(1500)) {
    ioc.run_for(std::chrono::milliseconds(10));
  }
  ASSERT_EQ(count, 1);
  EXPECT_TRUE(last.timed_out);
  wl_array arr{}; uint32_t v=1; arr.size=sizeof(v); arr.data=&v; arr.alloc=sizeof(v);
  h->OnState(&arr); h->OnDone();
  ioc.poll(); ioc.run_for(std::chrono::milliseconds(20));
  EXPECT_EQ(count, 1);
}
