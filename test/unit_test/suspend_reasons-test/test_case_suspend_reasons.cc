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

// The reason mask behind FlutterView::Suspend()/Resume() and Hide()/Show().
//
// FlutterView cannot be built here -- it needs a display and an engine -- but
// the question worth testing is not the view object, it is the policy:
//
//   * a second reason must not unpark or re-notify;
//   * clearing one of two reasons must leave the view parked;
//   * the parked transition (what drives Backend::SetVsyncParked and the
//     platform-view notification) must fire exactly once per flip.
//
// FlutterView only posts the platform-view notification when Set() returns
// true, so the return value is the notification gate. These cases pin it.

#include <atomic>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "view/suspend_reasons.h"

namespace {

using ivi::SuspendReasons;

constexpr uint32_t kAppHidden = SuspendReasons::kAppHidden;
constexpr uint32_t kOutputDisconnected =
    SuspendReasons::kOutputDisconnected;

}  // namespace

// A window hide arriving while the output is already gone, then output
// reconnect: Suspend()/Resume() (the output reason) must not unpark, because
// the app still wants the window hidden.
TEST(SuspendReasons, OutputReconnectWhileAppHiddenStaysParked) {
  SuspendReasons reasons;

  // Output went away: park, and notify the plugins.
  EXPECT_TRUE(reasons.Set(kOutputDisconnected, true));
  ASSERT_TRUE(reasons.Any());

  // App hides: already parked, so no second park/notify.
  EXPECT_FALSE(reasons.Set(kAppHidden, true));
  EXPECT_TRUE(reasons.Any());

  // Output comes back: Resume(). The app-hidden reason keeps the view parked.
  EXPECT_FALSE(reasons.Set(kOutputDisconnected, false));
  EXPECT_TRUE(reasons.Any()) << "still hidden by the app; must stay parked";
  EXPECT_TRUE(reasons.Has(kAppHidden));
  EXPECT_FALSE(reasons.Has(kOutputDisconnected));

  // Only when the app shows again is the view unparked.
  EXPECT_TRUE(reasons.Set(kAppHidden, false));
  EXPECT_FALSE(reasons.Any());
}

// The reverse arrival order: app hides first, then the output goes away.
TEST(SuspendReasons, OutputDisconnectWhileAppHiddenStaysParked) {
  SuspendReasons reasons;

  EXPECT_TRUE(reasons.Set(kAppHidden, true));  // hide: park + notify
  EXPECT_TRUE(reasons.Any());

  EXPECT_FALSE(reasons.Set(kOutputDisconnected, true));  // already parked
  EXPECT_TRUE(reasons.Any());

  // The app shows, but the output is still gone: stay parked.
  EXPECT_FALSE(reasons.Set(kAppHidden, false));
  EXPECT_TRUE(reasons.Any()) << "output still disconnected; must stay parked";

  // Output returns: the last reason goes and the view unparks once.
  EXPECT_TRUE(reasons.Set(kOutputDisconnected, false));
  EXPECT_FALSE(reasons.Any());
}

// Hide/Show idempotency: repeating a request in the state it asked for must
// be a no-op -- no unpark, no second notification.
TEST(SuspendReasons, RepeatedSetOfTheSameReasonIsSilent) {
  SuspendReasons reasons;

  EXPECT_TRUE(reasons.Set(kAppHidden, true));
  EXPECT_FALSE(reasons.Set(kAppHidden, true)) << "hide while hidden";
  EXPECT_TRUE(reasons.Any());
  EXPECT_EQ(reasons.Value(), kAppHidden);

  EXPECT_TRUE(reasons.Set(kAppHidden, false));
  EXPECT_FALSE(reasons.Set(kAppHidden, false)) << "show while visible";
  EXPECT_FALSE(reasons.Any());

  // Clearing a reason that was never set is also silent.
  EXPECT_FALSE(reasons.Set(kOutputDisconnected, false));
  EXPECT_FALSE(reasons.Any());
  EXPECT_EQ(reasons.Value(), 0u);
}

// The notification gate: exactly one transition per parked<->unparked flip,
// and none for reason changes that leave the parked state alone.
TEST(SuspendReasons, NotificationGateFiresOnlyOnParkedTransitions) {
  SuspendReasons reasons;
  int notifications = 0;

  auto set = [&](const uint32_t reason, const bool on) {
    if (reasons.Set(reason, on)) {
      ++notifications;
    }
  };

  set(kAppHidden, true);            // parked transition
  set(kOutputDisconnected, true);   // still parked
  set(kAppHidden, false);           // still parked (output still gone)
  set(kOutputDisconnected, false);  // unparked transition
  set(kOutputDisconnected, false);  // no change
  set(kAppHidden, false);           // no change

  EXPECT_EQ(notifications, 2);
}

// Two threads racing the same reasons: the transition must still be observed
// exactly once, or the backend would be parked twice / notified twice.
TEST(SuspendReasons, ConcurrentSetObservesEachTransitionOnce) {
  SuspendReasons reasons;

  constexpr int kThreads = 8;
  std::atomic<int> park_transitions{0};
  std::atomic<int> unpark_transitions{0};

  auto worker = [&](const bool hide) {
    const uint32_t reason = hide ? kAppHidden : kOutputDisconnected;
    if (reasons.Set(reason, true)) {
      ++park_transitions;
    }
  };

  {
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
      // Alternating reasons, all setting: only the first one to arrive flips.
      threads.emplace_back(worker, i % 2 == 0);
    }
    for (auto& t : threads) {
      t.join();
    }
  }
  EXPECT_EQ(park_transitions.load(), 1);
  EXPECT_TRUE(reasons.Any());

  {
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
      threads.emplace_back([&, i] {
        const uint32_t reason = i % 2 == 0 ? kAppHidden : kOutputDisconnected;
        if (reasons.Set(reason, false)) {
          ++unpark_transitions;
        }
      });
    }
    for (auto& t : threads) {
      t.join();
    }
  }
  EXPECT_EQ(unpark_transitions.load(), 1);
  EXPECT_FALSE(reasons.Any());
}
