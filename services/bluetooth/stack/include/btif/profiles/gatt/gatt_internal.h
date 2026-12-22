/*
 * Copyright (c) 2026 Huawei Device Co., Ltd.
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

#ifndef BTIF_PROFILES_GATT_GATT_INTERNAL_H
#define BTIF_PROFILES_GATT_GATT_INTERNAL_H

#include <atomic>
#include <cstddef>
#include <vector>

/* Prerequisite types for the hardware gatt headers (RawAddress,
 * bt_status_t, btgatt_db_element_t are declared in these, not in the
 * gatt headers themselves). */
#include "hardware/bluetooth.h"
#include "hardware/bt_common_types.h"
#include "types/raw_address.h"

#include "hardware/bt_gatt_client.h"
#include "hardware/bt_gatt_server.h"
#include "types/bluetooth/uuid.h"

/* GATT client/server callbacks registered by the framework (BluetoothGattInterface).
 * Set by gatt_common.cpp BtifGattInit; consumed by the client/server glue to
 * invoke the framework callbacks (register_server_cb, service_added_cb,
 * connection_cb, ...). */
/* Immutable snapshot of the registered callback table. Consumers must take a
 * local const pointer once before invoking any callback. The snapshot storage
 * is owned by gatt_common.cpp and stays alive until stack shutdown. */
class GattClientCallbacksRef {
public:
    explicit operator bool() const { return active_.load(std::memory_order_acquire); }
    const btgatt_client_callbacks_t *operator->() const { return value_.load(std::memory_order_acquire); }
    operator const btgatt_client_callbacks_t *() const { return value_.load(std::memory_order_acquire); }
    bool operator==(std::nullptr_t) const { return !static_cast<bool>(*this); }
    bool operator!=(std::nullptr_t) const { return static_cast<bool>(*this); }
    void Set(const btgatt_client_callbacks_t *value, bool active)
    {
        value_.store(value, std::memory_order_release);
        active_.store(active, std::memory_order_release);
    }

private:
    std::atomic<const btgatt_client_callbacks_t *> value_ {nullptr};
    std::atomic<bool> active_ {false};
};

class GattServerCallbacksRef {
public:
    explicit operator bool() const { return active_.load(std::memory_order_acquire); }
    const btgatt_server_callbacks_t *operator->() const { return value_.load(std::memory_order_acquire); }
    operator const btgatt_server_callbacks_t *() const { return value_.load(std::memory_order_acquire); }
    bool operator==(std::nullptr_t) const { return !static_cast<bool>(*this); }
    bool operator!=(std::nullptr_t) const { return static_cast<bool>(*this); }
    void Set(const btgatt_server_callbacks_t *value, bool active)
    {
        value_.store(value, std::memory_order_release);
        active_.store(active, std::memory_order_release);
    }

private:
    std::atomic<const btgatt_server_callbacks_t *> value_ {nullptr};
    std::atomic<bool> active_ {false};
};

extern GattClientCallbacksRef g_clientCallbacks;
extern GattServerCallbacksRef g_serverCallbacks;

/* Per-call snapshot of the registered client/server callback table, copied
 * under the callbacks mutex (the same mutex serializes BtifGattInit's
 * republish memcpy), so a dispatcher holds a coherent table for the whole
 * framework call and never sees a half-copied or torn table. All members are
 * nullptr when callbacks are not registered; call sites keep their per-member
 * null checks. Implemented in gatt_common.cpp. */
btgatt_client_callbacks_t BtifGetGattClientCallbacksSnapshot();
btgatt_server_callbacks_t BtifGetGattServerCallbacksSnapshot();

/* Underlying framework callback tables, ignoring any override table. */
btgatt_client_callbacks_t BtifGetGattClientCallbacksRawSnapshot();
btgatt_server_callbacks_t BtifGetGattServerCallbacksRawSnapshot();

/* Temporarily override the GATT callback table; nullptr restores it. */
void BtifGattOverrideClientCallbacks(const btgatt_client_callbacks_t *callbacks);
void BtifGattOverrideServerCallbacks(const btgatt_server_callbacks_t *callbacks);

/* Proactive GATT server setup, called from BtifGattInit. Registers the
 * ATT server data/connection callbacks and builds the default GAP/DIS/GATT
 * services so a phone can discover them even without the framework calling
 * GattServerRegister/GattServerAddService. Implemented in gatt_server.cpp. */
void BtifGattServerEnable(void);

/* Proactive GATT client setup, called from BtifGattInit. Registers
 * the ATT client data / send-data / connection callbacks and the GAP / BTM
 * link-layer callbacks so a peer's response to a client-initiated ATT request
 * can be routed back to the framework callbacks registered in BtifGattInit.
 * Implemented in gatt_client.cpp. */
void BtifGattClientEnable(void);

#endif // BTIF_PROFILES_GATT_GATT_INTERNAL_H
