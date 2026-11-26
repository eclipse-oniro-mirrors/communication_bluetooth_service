/*
 * Copyright (C) 2021 Huawei Device Co., Ltd.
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

#include "hdi_client.h"

#include <dlfcn.h>

#include "bluetooth_hdi.h"
#include "log.h"
#include "platform/include/allocator.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>

static_assert(sizeof(HdiPacket) == sizeof(BtPacket), "HDI packet layout must match hardware packet layout");
static_assert(offsetof(HdiPacket, data) == offsetof(BtPacket, data), "HDI packet data offset mismatch");
static_assert(offsetof(HdiPacket, size) == offsetof(BtPacket, size), "HDI packet size offset mismatch");
static_assert(sizeof(HdiCallbacks) == sizeof(BtHciCallbacks), "HDI callback table layout mismatch");

#ifdef __x86_64__
#define HDI_LIB "libbluetooth_hdi_adapter.so"
#else
#define HDI_LIB "libbluetooth_hdi_adapter.z.so"
#endif

namespace {

struct HdiLibrary {
    void *handle = nullptr;
    HdiInitFunc init = nullptr;
    HdiSendHciPacketFunc send = nullptr;
    HdiCloseFunc close = nullptr;
};

} // namespace

struct HdiClient {
    HdiLibrary library;
    HdiCallbacks callbacks = {};
    bool closed = false;
    bool initializing = false;
    bool abandoned = false;
};

namespace {

// Bounded waits: a stuck HDI adapter must not block Bluetooth shutdown forever.
constexpr std::chrono::milliseconds kHdiInitWaitTime(2000);
constexpr std::chrono::milliseconds kHdiDrainWaitTime(2000);

HdiClient *g_client = nullptr;
// Protects g_client, the active callback table, closed state, and in-flight
// callback/send counters. Never call HDI functions while holding it.
std::mutex g_clientMutex;
std::condition_variable g_callbackDone;
std::condition_variable g_initDone;
int g_callbacksInFlight = 0;
int g_sendsInFlight = 0;
thread_local bool g_inHdiCallback = false;
BtHciCallbacks g_hdiCallbacks = {};

struct CallbackScope {
    CallbackScope()
    {
        g_inHdiCallback = true;
    }

    ~CallbackScope()
    {
        g_inHdiCallback = false;
    }
};

bool LoadHdiLibrary(HdiLibrary &library)
{
    library.handle = dlopen(HDI_LIB, RTLD_LAZY | RTLD_NODELETE);
    if (library.handle == nullptr) {
        LOG_ERROR("Load libbluetooth_hdi_adapter.so failed, %{public}s", dlerror());
        return false;
    }

    library.init = reinterpret_cast<HdiInitFunc>(dlsym(library.handle, "HdiInit"));
    library.send = reinterpret_cast<HdiSendHciPacketFunc>(dlsym(library.handle, "HdiSendHciPacket"));
    library.close = reinterpret_cast<HdiCloseFunc>(dlsym(library.handle, "HdiClose"));
    if (library.init == nullptr || library.send == nullptr || library.close == nullptr) {
        LOG_ERROR("Load HDI symbols failed: init=%{public}d send=%{public}d close=%{public}d",
            library.init != nullptr, library.send != nullptr, library.close != nullptr);
        (void)dlclose(library.handle);
        library = {};
        return false;
    }
    return true;
}

void UnloadHdiLibrary(HdiLibrary &library)
{
    if (library.handle != nullptr) {
        (void)dlclose(library.handle);
    }
    library = {};
}

void OnInited(BtInitStatus status)
{
    HdiCallbacks callbacks = {};
    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        if (g_client == nullptr || g_client->closed || g_client->callbacks.onInited == nullptr) {
            return;
        }
        callbacks = g_client->callbacks;
        ++g_callbacksInFlight;
    }

    CallbackScope scope;
    callbacks.onInited(static_cast<HdiStatus>(status));

    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        --g_callbacksInFlight;
        if (g_callbacksInFlight == 0) {
            g_callbackDone.notify_all();
        }
    }
}

void OnPacket(BtPacketType type, const BtPacket *packet)
{
    if (packet == nullptr) {
        return;
    }

    HdiCallbacks callbacks = {};
    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        if (g_client == nullptr || g_client->closed || g_client->callbacks.onPacket == nullptr) {
            return;
        }
        callbacks = g_client->callbacks;
        ++g_callbacksInFlight;
    }

    HdiPacket hdiPacket = {
        packet->data,
        packet->size,
    };
    CallbackScope scope;
    callbacks.onPacket(static_cast<HdiPacketType>(type), &hdiPacket);

    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        --g_callbacksInFlight;
        if (g_callbacksInFlight == 0) {
            g_callbackDone.notify_all();
        }
    }
}

} // namespace

extern "C" HdiClient *HdiClientCreate(void)
{
    HdiClient *client = static_cast<HdiClient *>(MEM_CALLOC.alloc(sizeof(HdiClient)));
    if (client == nullptr) {
        return nullptr;
    }

    if (!LoadHdiLibrary(client->library)) {
        MEM_CALLOC.free(client);
        return nullptr;
    }
    return client;
}

extern "C" void HdiClientDestroy(HdiClient *client)
{
    if (client == nullptr) {
        return;
    }
    if (g_inHdiCallback) {
        LOG_ERROR("HdiClientDestroy rejected inside HDI callback");
        return;
    }

    HdiClientClose(client);

    bool abandoned = false;
    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        abandoned = client->abandoned;
    }
    if (abandoned) {
        // Deliberately leak: init or callbacks may still be running.
        LOG_ERROR("HdiClientDestroy: client abandoned, skip unload and free");
        return;
    }

    UnloadHdiLibrary(client->library);
    MEM_CALLOC.free(client);
}

extern "C" int HdiClientInit(HdiClient *client, const HdiCallbacks *callbacks)
{
    if (client == nullptr || client->library.init == nullptr) {
        return HDI_STATUS_INVALID_ARGUMENT;
    }

    HdiInitFunc init = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        if (client->initializing) {
            return HDI_STATUS_INITIALIZATION_ERROR;
        }
        if (g_client != nullptr && g_client != client && !g_client->closed) {
            LOG_ERROR("HdiClientInit rejected: another active client exists");
            return HDI_STATUS_INITIALIZATION_ERROR;
        }

        client->callbacks = (callbacks != nullptr) ? *callbacks : HdiCallbacks {};
        g_hdiCallbacks = {
            OnInited,
            OnPacket,
        };
        client->closed = false;
        client->initializing = true;
        g_client = client;
        init = client->library.init;
    }

    // Do not hold g_clientMutex while calling into HDI: init may synchronously
    // invoke OnInited(), which also takes this mutex.
    int result = init(&g_hdiCallbacks);

    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        client->initializing = false;
        if (result != SUCCESS) {
            client->closed = true;
            if (g_client == client) {
                g_client = nullptr;
            }
        }
        g_initDone.notify_all();
    }
    return static_cast<HdiStatus>(result);
}

extern "C" int HdiClientSendPacket(HdiClient *client, HdiPacketType type, const HdiPacket *packet)
{
    if (client == nullptr || packet == nullptr) {
        return HDI_STATUS_INVALID_ARGUMENT;
    }
    if (packet->data == nullptr && packet->size > 0) {
        return HDI_STATUS_INVALID_ARGUMENT;
    }

    HdiSendHciPacketFunc send = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        if (client->closed || client->initializing || client->library.send == nullptr) {
            return HDI_STATUS_INITIALIZATION_ERROR;
        }
        send = client->library.send;
        ++g_sendsInFlight;
    }

    BtPacket hdiPacket = {
        packet->data,
        packet->size,
    };
    int result = send(static_cast<BtPacketType>(type), &hdiPacket);

    {
        std::lock_guard<std::mutex> lock(g_clientMutex);
        --g_sendsInFlight;
        if (g_sendsInFlight == 0) {
            g_callbackDone.notify_all();
        }
    }
    return result;
}

extern "C" void HdiClientClose(HdiClient *client)
{
    if (client == nullptr) {
        return;
    }
    if (g_inHdiCallback) {
        LOG_ERROR("HdiClientClose rejected inside HDI callback");
        return;
    }

    HdiCloseFunc close = nullptr;
    {
        std::unique_lock<std::mutex> lock(g_clientMutex);
        // Serialize Close behind an in-progress Init. The init path clears the
        // flag and notifies after the HDI library has finished initializing.
        if (!g_initDone.wait_for(lock, kHdiInitWaitTime, [client]() { return !client->initializing; })) {
            client->abandoned = true;
            LOG_ERROR("HdiClientClose: wait for init timeout, client abandoned");
            return;
        }
        if (client->closed) {
            return;
        }
        // Prevent new callbacks from entering, then wait for callbacks already
        // in flight before closing the library.
        client->closed = true;
        if (g_client == client) {
            g_client = nullptr;
        }
        if (!g_callbackDone.wait_for(lock, kHdiDrainWaitTime, []() {
                return g_callbacksInFlight == 0 && g_sendsInFlight == 0;
            })) {
            // Callbacks still in flight: closing or freeing here would be use-after-free.
            client->abandoned = true;
            LOG_ERROR("HdiClientClose: wait for in-flight callbacks timeout, client abandoned");
            return;
        }
        close = client->library.close;
    }

    if (close != nullptr) {
        close();
    }
}
