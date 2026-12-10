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

#ifndef DISPATCHER_H
#define DISPATCHER_H

#include <atomic>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include "fixed_queue.h"

namespace utility {
class Dispatcher {
public:
    /**
     * @brief Construct a new Dispatcher object.
     *
     * @param name Dispatcher name.
     * @since 6
     */
    explicit Dispatcher(const std::string &name = "bt-dispatcher");

    /**
     * @brief Destroy the Dispatcher object
     *
     * @since 6
     */
    virtual ~Dispatcher();

    /**
     * @brief Initialize the Dispatcher object
     *
     * @note Must not be called from a task posted to this dispatcher.
     * @since 6
     */
    void Initialize();

    /**
     * @brief Uninitialize the Dispatcher object
     *
     * @note Must not be called from a task posted to this dispatcher: it waits for the
     *       loop thread to exit, and the caller would be waiting for itself.
     * @since 6
     */
    void Uninitialize();

    /**
     * @brief PostTask to dispatcher.
     *
     * @param task
     * @return false when the task was not queued: the dispatcher is stopped or the
     *         queue is full. Callers that must not lose the task have to react.
     * @since 6
     */
    bool PostTask(std::function<void()> task);

    /**
     * @brief Post a task and block until it has finished.
     *
     * @param task Task to run. It must not throw: the caller waits for its completion.
     * @return false when the dispatcher is stopped. A task posted from the dispatcher
     *         thread itself runs in place, so a re-entrant caller cannot deadlock.
     * @since 6
     */
    bool PostTaskAndWait(const std::function<void()> &task);

    /**
     * @brief Get Dispatcher name.
     *
     * @return Dispatcher's name.
     * @since 6
     */
    const std::string &Name() const;

private:
    /**
     * @brief Run Dispatcher function.
     *
     * @param promise Signaled once the loop thread is up and its id is recorded.
     * @since 6
     */
    void Run(std::promise<void> promise);

    /* Task queue capacity of one dispatcher. */
    static constexpr size_t defaultTaskQueueCapacity = 128;

    std::string name_ {""};
    std::mutex mutex_ {};
    std::atomic<std::thread::id> threadId_ {};
    std::unique_ptr<std::thread> thread_ {nullptr};
    std::atomic_bool start_ = ATOMIC_FLAG_INIT;
    utility::FixedQueue<std::function<void()>> taskQueue_ {};

    Dispatcher(const Dispatcher &) = delete;

    Dispatcher &operator=(const Dispatcher &) = delete;
};
}  // namespace utility

#endif  // DISPATCHER_H
