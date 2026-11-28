/*
 * Copyright 2026 Toyota Connected North America
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 */

#include <atomic>
#include <chrono>
#include <thread>

#include <gtest/gtest.h>

#include "backend/present_gate.h"
#include "view/suspend_reasons.h"

TEST(PresentGate, CloseWaitsForExecutingPresent) {
  backend::PresentGate gate;
  ASSERT_TRUE(gate.TryEnter());

  std::atomic<bool> close_done{false};
  backend::PresentGate::CloseResult result{};
  std::thread closer([&] {
    result = gate.Close(500);
    close_done.store(true, std::memory_order_release);
  });

  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FALSE(close_done.load(std::memory_order_acquire));
  EXPECT_EQ(gate.Active(), 1u);

  gate.Exit();
  closer.join();
  EXPECT_TRUE(close_done.load(std::memory_order_acquire));
  EXPECT_FALSE(result.timed_out);
  EXPECT_EQ(result.executing_at_close, 1u);
}

TEST(PresentGate, PresentWhileClosedReturnsWithoutSwapping) {
  backend::PresentGate gate;
  const auto r = gate.Close(10);
  EXPECT_FALSE(r.timed_out);
  EXPECT_TRUE(gate.IsClosed());

  bool swapped = false;
  backend::PresentGate::ScopedPresent present(gate);
  if (present.entered()) {
    swapped = true;
  }
  EXPECT_FALSE(present.entered());
  EXPECT_FALSE(swapped);
  EXPECT_EQ(gate.Active(), 0u);
}

TEST(PresentGate, OpenThenPresentProceeds) {
  backend::PresentGate gate;
  gate.Close(10);
  ASSERT_TRUE(gate.IsClosed());
  gate.Open();
  EXPECT_FALSE(gate.IsClosed());

  bool swapped = false;
  {
    backend::PresentGate::ScopedPresent present(gate);
    EXPECT_TRUE(present.entered());
    if (present.entered()) {
      swapped = true;
      EXPECT_EQ(gate.Active(), 1u);
    }
  }
  EXPECT_TRUE(swapped);
  EXPECT_EQ(gate.Active(), 0u);
}

TEST(PresentGate, CloseTimeoutKeepsGateClosed) {
  backend::PresentGate gate;
  ASSERT_TRUE(gate.TryEnter());
  const auto r = gate.Close(30);
  EXPECT_TRUE(r.timed_out);
  EXPECT_TRUE(gate.IsClosed());
  EXPECT_EQ(r.executing_at_close, 1u);

  backend::PresentGate::ScopedPresent present(gate);
  EXPECT_FALSE(present.entered());

  gate.Exit();
  // Gate remains closed after timeout until Open().
  EXPECT_TRUE(gate.IsClosed());
  gate.Open();
  EXPECT_FALSE(gate.IsClosed());
}

TEST(PresentGate, RepeatedCloseOpenIdempotent) {
  backend::PresentGate gate;
  for (int i = 0; i < 5; ++i) {
    const auto r = gate.Close(10);
    EXPECT_FALSE(r.timed_out);
    EXPECT_TRUE(gate.IsClosed());
    EXPECT_FALSE(gate.TryEnter());
    gate.Open();
    EXPECT_FALSE(gate.IsClosed());
    backend::PresentGate::ScopedPresent present(gate);
    EXPECT_TRUE(present.entered());
  }
}

// Item 3 coupling scenario: app-hidden then output-disconnected, Show() clears
// app-hidden while still parked by output-disconnected, Resume() clears output.
// Gate must be open after Show() and frames must be able to flow after Resume().
TEST(PresentGate, ShowClearsGateWhileOtherReasonKeepsViewParked) {
  backend::PresentGate gate;
  ivi::SuspendReasons reasons;

  // Hide(): set app-hidden, park, close gate.
  const bool hide_parked = reasons.Set(ivi::SuspendReasons::kAppHidden, true);
  EXPECT_TRUE(hide_parked);
  auto close = gate.Close(10);
  EXPECT_FALSE(close.timed_out);
  EXPECT_TRUE(gate.IsClosed());

  // Output disconnected while hidden: still parked.
  const bool output_parked =
      reasons.Set(ivi::SuspendReasons::kOutputDisconnected, true);
  EXPECT_FALSE(output_parked);  // no transition, already parked
  EXPECT_TRUE(reasons.Any());

  // Show(): clears app-hidden regardless of other reasons; gate must open even
  // though output-disconnected keeps the view parked.
  gate.Open();
  const bool show_unpark =
      reasons.Set(ivi::SuspendReasons::kAppHidden, false);
  EXPECT_FALSE(show_unpark);  // still parked by output-disconnected
  EXPECT_TRUE(reasons.Any());
  EXPECT_FALSE(gate.IsClosed());

  // While still parked by output, a present must not be committed by the real
  // backend because vsync is parked; the gate itself is open (policy proven).
  // Resume(): clear output-disconnected, unpark, frames can flow.
  const bool resumed =
      reasons.Set(ivi::SuspendReasons::kOutputDisconnected, false);
  EXPECT_TRUE(resumed);
  EXPECT_FALSE(reasons.Any());

  bool swapped = false;
  {
    backend::PresentGate::ScopedPresent present(gate);
    EXPECT_TRUE(present.entered());
    swapped = present.entered();
  }
  EXPECT_TRUE(swapped);
}

TEST(PresentGate, ScopedPresentHeldAcrossFullPresentPath) {
  // PresentLayers holds one ScopedPresent across fast/general swap paths.
  // Close() requested mid-present must wait, not allow a mid-frame skip.
  backend::PresentGate gate;
  std::atomic<bool> close_started{false};
  std::atomic<bool> close_done{false};
  std::atomic<bool> timed_out{true};

  std::thread closer;
  {
    backend::PresentGate::ScopedPresent present(gate);
    ASSERT_TRUE(present.entered());
    closer = std::thread([&] {
      close_started.store(true, std::memory_order_release);
      auto r = gate.Close(1000);
      timed_out.store(r.timed_out, std::memory_order_release);
      close_done.store(true, std::memory_order_release);
    });
    while (!close_started.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    EXPECT_FALSE(close_done.load(std::memory_order_acquire));
  }
  closer.join();
  EXPECT_TRUE(close_done.load(std::memory_order_acquire));
  EXPECT_FALSE(timed_out.load(std::memory_order_acquire));
  EXPECT_TRUE(gate.IsClosed());
}
