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

#ifndef STACK_PROFILE_HID_HOST_PROFILE_H
#define STACK_PROFILE_HID_HOST_PROFILE_H

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "btstack.h"
#include "dispatcher.h"
#include "hid_host_ble.h"
#include "hid_host_device.h"
#include "l2cap_if.h"
#include "packet.h"

namespace OHOS {
namespace bluetooth {

using HidHostConnCb = std::function<void(const BtAddr &addr, HidHostConnState state)>;

/**
 * @brief BR HID Host profile singleton: owns the dispatcher and the device map.
 *
 * Every callback is posted to the dispatcher first, so HidHostDevice needs no lock.
 */
class HidHostProfile {
public:
    static HidHostProfile &GetInstance();

    int Init(HidHostConnCb cb);
    void Cleanup();

    int Connect(const BtAddr &addr);
    int Disconnect(const BtAddr &addr);
    /* BLE HOGP (HID over GATT). addr.type carries the LE address type (public/random). */
    int ConnectBle(const BtAddr &addr);
    int DisconnectBle(const BtAddr &addr);

    /* Returns false when the task was dropped (dispatcher gone or queue full). */
    bool PostTask(const std::function<void()> &task);
    void NotifyConnState(const BtAddr &addr, HidHostConnState state);

    HidHostDevice *FindByAddr(const BtAddr &addr);
    HidHostDevice *FindByAddrString(const std::string &addrStr);
    HidHostDevice *FindByLcid(uint16_t lcid, bool *isControl);
    HidHostDevice *GetOrCreateDevice(const BtAddr &addr);
    /* expected != nullptr limits the erase to that very object. */
    void RemoveDevice(const std::string &addrStr, const HidHostDevice *expected = nullptr);
    /* Queue the removal behind the current task: the device must not be freed from
     * inside its own callback. No-op once the profile is no longer ready. */
    void RemoveDeviceAsync(const std::string &addrStr, const HidHostDevice *expected);

    /* BLE sessions keyed by address bytes only; address type lives on the session. */
    HidHostBleDevice *GetOrCreateBleDevice(const BtAddr &addr);
    HidHostBleDevice *FindBleByAddrString(const std::string &addrStr);
    /* Thread-safe check for callbacks arriving from non-dispatcher threads. */
    bool HasBleSession(const std::string &addrStr);
    HidHostBleDevice *FindBleByConnId(int connId);
    bool IsLiveBleDevice(const HidHostBleDevice *device) const;
    void RemoveBleDeviceIfIdle(const std::string &addrStr);

    bool IsReady() const
    {
        return ready_;
    }

private:
    HidHostProfile() = default;
    ~HidHostProfile() = default;

    int RegisterSecurityAndL2cap();
    void DeregisterSecurityAndL2cap();
    /* Drop the cached state with the device so a reconnect is not a duplicate. */
    void RemoveConnState(const std::string &addrStr);

    /* L2CAP stack callbacks [1-9]. */
    static void RecvConnectionReq(uint16_t lcid, uint8_t id, const L2capConnectionInfo *info, uint16_t lpsm, void *ctx);
    static void RecvConnectionRsp(
        uint16_t lcid, const L2capConnectionInfo *info, uint16_t result, uint16_t status, void *ctx);
    static void RecvConfigReq(uint16_t lcid, uint8_t id, const L2capConfigInfo *cfg, void *ctx);
    static void RecvConfigRsp(uint16_t lcid, const L2capConfigInfo *cfg, uint16_t result, void *ctx);
    static void RecvDisconnectionReq(uint16_t lcid, uint8_t id, void *ctx);
    static void RecvDisconnectionRsp(uint16_t lcid, void *ctx);
    static void DisconnectAbnormal(uint16_t lcid, uint8_t reason, void *ctx);
    static void RecvData(uint16_t lcid, Packet *pkt, void *ctx);
    static void RemoteBusy(uint16_t lcid, uint8_t isBusy, void *ctx);

    static constexpr L2capService L2CAP_CALLBACK = {
        RecvConnectionReq,
        RecvConnectionRsp,
        RecvConfigReq,
        RecvConfigRsp,
        RecvDisconnectionReq,
        RecvDisconnectionRsp,
        DisconnectAbnormal,
        RecvData,
        RemoteBusy,
    };

    bool ready_ = false;
    /* Guarded by connStateLock_: copied under the lock, invoked outside it. */
    HidHostConnCb connCb_;
    /* Never re-created: callbacks read it from foreign threads. */
    utility::Dispatcher dispatcher_ { "hid_host-dispatcher" };
    std::map<std::string, std::unique_ptr<HidHostDevice>> devices_;
    std::map<std::string, std::unique_ptr<HidHostBleDevice>> bleDevices_;
    /* Guards bleSessionAddrs_ and lastConnState_; report each state once. */
    std::mutex connStateLock_;
    std::map<std::string, HidHostConnState> lastConnState_;
    std::set<std::string> bleSessionAddrs_;

    HidHostProfile(const HidHostProfile &) = delete;
    HidHostProfile &operator=(const HidHostProfile &) = delete;
};
}  // namespace bluetooth
}  // namespace OHOS

#endif  // STACK_PROFILE_HID_HOST_PROFILE_H
