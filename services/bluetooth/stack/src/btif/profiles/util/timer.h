/*
 * Copyright (C) 2026 Huawei Device Co., Ltd.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef TIMER_H
#define TIMER_H

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>

namespace utility {
constexpr int MS_PER_SECOND = 1000;
constexpr int NS_PER_MS = 1000000;

/* Force the TimerManager singleton to be constructed.
 *
 * TimerManager lives inside the timer implementation file and is reached through a
 * function-local static. Peers are created from the gavdp dispatcher thread, and the
 * very first utility::Timer construction there could observe the singleton before its
 * constructor finished (zeroed std::list / mutex), which crashed as a NULL dereference
 * inside TimerManager::AddTimer (SIGSEGV at 0x10, "A2dpProfilePeerInit ->
 * make_unique<utility::Timer>"). Call this once from the dispatcher start-up path so the
 * singleton always exists before any peer (source or sink) is created. */
void InitializeTimerManager();

class Timer {
public:
    /**
     * @brief Construct a new Timer object
     *
     * @param callback Timer's callback function.
     * @since 6
     */
    explicit Timer(const std::function<void()> &callback);

    /**
     * @brief Destroy the Timer object
     *
     * @since 6
     */
    ~Timer();

    /**
     * @brief Start Running Timer.
     *
     * @param ms Countdown time.
     * @param isPeriodic Timer isPeriodic.
     * @return Success set timer return true, else return false.
     * @since 6
     */
    bool Start(int ms, bool isPeriodic = false);

    /**
     * @brief Stop Running Timer.
     *
     * @return Success stop timer return true, else return false.
     * @since 6
     */
    bool Stop();

private:
    int fd_ {-1};
    std::mutex mutex_ {};
    std::condition_variable cv_ {};
    std::function<void()> callback_ {};
    std::atomic<bool> stopped_ {false};
    std::atomic<bool> callbackRunning_ {false};

    friend class TimerManager;
    Timer(const Timer &) = delete;
    Timer &operator=(const Timer &) = delete;
};
}  // namespace utility

#endif  // TIMER_H
