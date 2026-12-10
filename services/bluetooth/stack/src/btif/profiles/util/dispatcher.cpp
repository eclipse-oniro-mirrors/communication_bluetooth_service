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

#include "dispatcher.h"

#include <condition_variable>
#include <pthread.h>

#include "log.h"

namespace utility {
/* pthread_setname_np keeps at most 15 characters, longer names are rejected. */
constexpr size_t MAX_THREAD_NAME_LENGTH = 15;

namespace {
void EmptyTask()
{}

/* Per-call latch: the poster waits, the dispatcher task signals. */
class SyncWaiter {
public:
    void Done()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            done_ = true;
        }
        cv_.notify_one();
    }

    void Wait()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this]() { return done_; });
    }

private:
    std::mutex mutex_ {};
    std::condition_variable cv_ {};
    bool done_ = false;
};
}  // namespace

Dispatcher::Dispatcher(const std::string &name) : name_(name), taskQueue_(defaultTaskQueueCapacity)
{}

Dispatcher::~Dispatcher()
{
    /* Destroying a still-joinable std::thread calls std::terminate, which aborts the
     * whole process. Owners that only destroy the Dispatcher (without calling
     * Uninitialize first) used to take bluetooth_service down: field crash was
     *   BtStackHfAgInterface::Cleanup -> ~Dispatcher -> std::thread::~thread -> SIGABRT
     * repeated every 1-2 minutes, which also kept EnableService from ever completing.
     * Uninitialize() is idempotent (guarded by start_), so call it here. */
    Uninitialize();
}

void Dispatcher::Initialize()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!start_) {
        start_ = true;
        std::promise<void> startPromise;
        std::future<void> startFuture = startPromise.get_future();
        thread_ = std::make_unique<std::thread>(&Dispatcher::Run, this, std::move(startPromise));
        startFuture.wait();
    }
}

void Dispatcher::Uninitialize()
{
    std::unique_ptr<std::thread> thread;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!start_) {
            return;
        }
        start_ = false;
        /* Never block here: the loop may already be on its way out. */
        (void)taskQueue_.TryPush(EmptyTask);
        if (threadId_.load() == std::this_thread::get_id()) {
            /* Called from a task: joining itself would deadlock, let the loop exit. */
            if (thread_ != nullptr && thread_->joinable()) {
                thread_->detach();
            }
            thread_ = nullptr;
            return;
        }
        thread = std::move(thread_);
        thread_ = nullptr;
    }
    /* Join outside the lock so concurrent PostTask() callers are not blocked. */
    if (thread != nullptr && thread->joinable()) {
        thread->join();
    }
}

bool Dispatcher::PostTask(std::function<void()> task)
{
    /* Same lock as Uninitialize(): once this returns true the task is in the queue and
     * the loop is still running, so it is guaranteed to be executed. */
    std::lock_guard<std::mutex> lock(mutex_);
    if (!start_) {
        LOG_WARN("%{public}s Dispatcher::PostTask ignored: dispatcher is stopped", name_.c_str());
        return false;
    }
    if (!taskQueue_.TryPush(std::move(task))) {
        LOG_ERROR("%{public}s Dispatcher::PostTask failed: queue is full", name_.c_str());
        return false;
    }
    return true;
}

bool Dispatcher::PostTaskAndWait(const std::function<void()> &task)
{
    /* Posting and waiting from the dispatcher thread itself would deadlock. */
    if (threadId_.load() == std::this_thread::get_id()) {
        task();
        return true;
    }
    SyncWaiter waiter;
    if (!PostTask([&task, &waiter]() {
            task();
            waiter.Done();
        })) {
        return false;
    }
    waiter.Wait();
    return true;
}

const std::string &Dispatcher::Name() const
{
    return name_;
}

void Dispatcher::Run(std::promise<void> promise)
{
    std::string threadName = name_.substr(0, MAX_THREAD_NAME_LENGTH);
    pthread_setname_np(pthread_self(), threadName.c_str());
    threadId_ = std::this_thread::get_id();
    promise.set_value();

    /* Loop condition is a non-constant flag, so the loop always has a safe exit.
     * Uninitialize() clears start_ and wakes the loop; the loop then drains the queue
     * before it terminates (a task accepted by PostTask() must run). */
    bool running = true;
    while (running) {
        std::function<void()> task;
        taskQueue_.Pop(task);
        task();
        running = start_ || !taskQueue_.Empty();
    }
    /* A recycled id must not look like the dispatcher thread. */
    threadId_ = std::thread::id{};
}
}  // namespace utility
