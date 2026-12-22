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

#ifndef LOG_TAG
#define LOG_TAG "bt_stack_hid_host"
#endif

#include "hid_host_profile.h"

#include <string>
#include <vector>

#include "gap_if.h"
#include "hid_host_ble.h"
#include "hid_host_device.h"
#include "hid_common.h"
#include "log.h"
#include "log_util.h"
#include "packet.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {

namespace {
/* Upper bound on live sessions: inbound requests must not grow the map without limit. */
constexpr size_t HID_HOST_MAX_DEVICES = 32;

static const char *BthhConnStateName(HidHostConnState state)
{
    switch (state) {
        case HidHostConnState::DISCONNECTED:
            return "BTHH_CONN_STATE_DISCONNECTED";
        case HidHostConnState::CONNECTING:
            return "BTHH_CONN_STATE_CONNECTING";
        case HidHostConnState::CONNECTED:
            return "BTHH_CONN_STATE_CONNECTED";
        case HidHostConnState::DISCONNECTING:
            return "BTHH_CONN_STATE_DISCONNECTING";
        default:
            return "BTHH_CONN_STATE_UNKNOWN";
    }
}
}  // namespace

HidHostProfile &HidHostProfile::GetInstance()
{
    static HidHostProfile instance;
    return instance;
}

int HidHostProfile::Init(HidHostConnCb cb)
{
    HILOGI("hid host profile init");
    {
        /* Reports may still arrive after the previous Cleanup, so reset the cache. */
        std::lock_guard<std::mutex> lock(connStateLock_);
        lastConnState_.clear();
        connCb_ = std::move(cb);
    }
    if (ready_) {
        return BT_SUCCESS;
    }

    dispatcher_.Initialize();

    int ret = RegisterSecurityAndL2cap();
    if (ret != BT_SUCCESS) {
        dispatcher_.Uninitialize();
        {
            std::lock_guard<std::mutex> lock(connStateLock_);
            connCb_ = nullptr;
        }
        return ret;
    }
    ret = HidHostBleRegisterPairCallback();
    if (ret != BT_SUCCESS) {
        HILOGE("HidHostBleRegisterPairCallback failed ret=%{public}d", ret);
        DeregisterSecurityAndL2cap();
        dispatcher_.Uninitialize();
        {
            std::lock_guard<std::mutex> lock(connStateLock_);
            connCb_ = nullptr;
        }
        return ret;
    }
    ready_ = true;
    return BT_SUCCESS;
}

void HidHostProfile::Cleanup()
{
    HILOGI("hid host profile cleanup");
    if (!ready_) {
        return;
    }
    ready_ = false;
    {
        /* Clear it first: the synchronous DISCONNECTED below would deadlock in btif. */
        std::lock_guard<std::mutex> lock(connStateLock_);
        connCb_ = nullptr;
    }

    /* Stop the dispatcher first: inflight tasks touch devices_, freeing them earlier races. */
    dispatcher_.Uninitialize();

    for (auto &pair : devices_) {
        if (pair.second != nullptr) {
            pair.second->Disconnect();
        }
    }
    devices_.clear();

    for (auto &pair : bleDevices_) {
        if (pair.second != nullptr) {
            (void)pair.second->Disconnect();
        }
    }
    bleDevices_.clear();
    {
        std::lock_guard<std::mutex> lock(connStateLock_);
        bleSessionAddrs_.clear();
    }
    HidHostBleReleaseGattInterpose();

    HidHostBleDeregisterPairCallback();
    DeregisterSecurityAndL2cap();
    {
        std::lock_guard<std::mutex> lock(connStateLock_);
        lastConnState_.clear();
    }
}

int HidHostProfile::RegisterSecurityAndL2cap()
{
    GapServiceSecurityInfo incomingInfo = {INCOMING, HID_HOST, SEC_PROTOCOL_L2CAP, {.l2capPsm = HID_CONTROL_PSM}};
    if (GAPIF_RegisterServiceSecurity(nullptr, &incomingInfo,
        GAP_SEC_IN_ENCRYPTION | GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_ENCRYPTION | GAP_SEC_OUT_AUTHENTICATION)) {
        HILOGE("GAPIF_RegisterServiceSecurity INCOMING failed.");
        return BT_BAD_STATUS;
    }

    GapServiceSecurityInfo outgoingInfo = {OUTGOING, HID_HOST, SEC_PROTOCOL_L2CAP, {.l2capPsm = HID_CONTROL_PSM}};
    if (GAPIF_RegisterServiceSecurity(nullptr, &outgoingInfo,
        GAP_SEC_IN_ENCRYPTION | GAP_SEC_IN_AUTHENTICATION | GAP_SEC_OUT_ENCRYPTION | GAP_SEC_OUT_AUTHENTICATION)) {
        /* Otherwise INCOMING stays registered and a later Init fails as a duplicate. */
        HILOGE("GAPIF_RegisterServiceSecurity OUTGOING failed, rollback INCOMING.");
        GAPIF_DeregisterServiceSecurity(nullptr, &incomingInfo);
        return BT_BAD_STATUS;
    }

    if (L2CIF_RegisterService(HID_CONTROL_PSM, const_cast<L2capService *>(&L2CAP_CALLBACK), nullptr, nullptr)) {
        HILOGE("L2CIF_RegisterService HID_CONTROL_PSM failed, rollback GAP security.");
        GAPIF_DeregisterServiceSecurity(nullptr, &incomingInfo);
        GAPIF_DeregisterServiceSecurity(nullptr, &outgoingInfo);
        return BT_BAD_STATUS;
    }
    if (L2CIF_RegisterService(HID_INTERRUPT_PSM, const_cast<L2capService *>(&L2CAP_CALLBACK), nullptr, nullptr)) {
        L2CIF_DeregisterService(HID_CONTROL_PSM, nullptr);
        HILOGE("L2CIF_RegisterService HID_INTERRUPT_PSM failed, rollback GAP security.");
        GAPIF_DeregisterServiceSecurity(nullptr, &incomingInfo);
        GAPIF_DeregisterServiceSecurity(nullptr, &outgoingInfo);
        return BT_BAD_STATUS;
    }
    return BT_SUCCESS;
}

void HidHostProfile::DeregisterSecurityAndL2cap()
{
    L2CIF_DeregisterService(HID_CONTROL_PSM, nullptr);
    L2CIF_DeregisterService(HID_INTERRUPT_PSM, nullptr);
    GapServiceSecurityInfo securityInfo = {INCOMING, HID_HOST, SEC_PROTOCOL_L2CAP, {.l2capPsm = HID_CONTROL_PSM}};
    GAPIF_DeregisterServiceSecurity(nullptr, &securityInfo);
    securityInfo = {OUTGOING, HID_HOST, SEC_PROTOCOL_L2CAP, {.l2capPsm = HID_CONTROL_PSM}};
    GAPIF_DeregisterServiceSecurity(nullptr, &securityInfo);
}

bool HidHostProfile::PostTask(const std::function<void()> &task)
{
    HILOGD("post task");
    /* The member outlives every caller, so no null check is needed. */
    if (!dispatcher_.PostTask(task)) {
        HILOGE("post task failed, task dropped");
        return false;
    }
    return true;
}

void HidHostProfile::RemoveConnState(const std::string &addrStr)
{
    std::lock_guard<std::mutex> lock(connStateLock_);
    lastConnState_.erase(addrStr);
}

void HidHostProfile::NotifyConnState(const BtAddr &addr, HidHostConnState state)
{
    /* Report only real transitions: both channels report separately. */
    std::string key = BtAddrToString(addr);
    HidHostConnCb cb;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(connStateLock_);
        auto it = lastConnState_.find(key);
        if (it == lastConnState_.end()) {
            lastConnState_[key] = state;
            changed = true;
        } else if (it->second != state) {
            it->second = state;
            changed = true;
        }
        /* Copy under the lock: Cleanup() may reset the std::function on another thread. */
        cb = connCb_;
    }
    if (!changed) {
        HILOGD("skip duplicate conn state=%{public}s(%{public}d)", BthhConnStateName(state),
            static_cast<int>(state));
        return;
    }
    HILOGI("notify conn state=%{public}s(%{public}d)", BthhConnStateName(state), static_cast<int>(state));
    if (cb) {
        cb(addr, state);
    }
}

HidHostDevice *HidHostProfile::FindByAddr(const BtAddr &addr)
{
    HILOGD("find br device by addr");
    return FindByAddrString(BtAddrToString(addr));
}

HidHostDevice *HidHostProfile::FindByAddrString(const std::string &addrStr)
{
    HILOGD("find br device by addr string");
    auto it = devices_.find(addrStr);
    if (it == devices_.end()) {
        return nullptr;
    }
    return it->second.get();
}

HidHostDevice *HidHostProfile::FindByLcid(uint16_t lcid, bool *isControl)
{
    HILOGD("find br device by lcid=%{public}hu", lcid);
    for (auto &pair : devices_) {
        if (pair.second != nullptr && pair.second->MatchesLcid(lcid, isControl)) {
            return pair.second.get();
        }
    }
    return nullptr;
}

HidHostDevice *HidHostProfile::GetOrCreateDevice(const BtAddr &addr)
{
    HILOGD("get or create br device");
    std::string key = BtAddrToString(addr);
    auto it = devices_.find(key);
    if (it != devices_.end()) {
        if (!it->second->IsRecycling()) {
            return it->second.get();
        }
        /* The queued removal has not run yet: the caller wants a session, so drop the
         * terminal one now. A later RemoveDevice() checks the pointer and keeps this. */
        HILOGI("replace a recycling device session");
        devices_.erase(it);
    }
    if (devices_.size() >= HID_HOST_MAX_DEVICES) {
        HILOGE("device table full, no session for a new peer (max=%{public}zu)", HID_HOST_MAX_DEVICES);
        return nullptr;
    }
    auto device = std::make_unique<HidHostDevice>(addr);
    HidHostDevice *raw = device.get();
    devices_[key] = std::move(device);
    HILOGI("create br device session, total=%{public}zu", devices_.size());
    return raw;
}

void HidHostProfile::RemoveDevice(const std::string &addrStr, const HidHostDevice *expected)
{
    auto it = devices_.find(addrStr);
    if (it == devices_.end()) {
        return;
    }
    /* A reconnect may have replaced the terminal session already: never release the new one. */
    if (expected != nullptr && it->second.get() != expected) {
        HILOGI("stale recycle dropped, session was replaced");
        return;
    }
    size_t before = devices_.size();
    devices_.erase(it);
    HILOGI("remove br device session, before=%{public}zu after=%{public}zu", before, devices_.size());
    RemoveConnState(addrStr);
}

/* The device table is capped, so an entry left behind after DISCONNECTED blocks new
 * peers. Removal is posted: erasing the object from its own callback would free the
 * HidHostDevice whose method is still on the stack. The expected pointer keeps the
 * queued removal from releasing a session that a re-entrant Connect created. */
void HidHostProfile::RemoveDeviceAsync(const std::string &addrStr, const HidHostDevice *expected)
{
    if (!ready_) {
        return;
    }
    if (!PostTask([addrStr, expected]() {
            GetInstance().RemoveDevice(addrStr, expected);
        })) {
        HILOGE("device recycle dropped: dispatcher stopped");
    }
}

HidHostBleDevice *HidHostProfile::GetOrCreateBleDevice(const BtAddr &addr)
{
    std::string key = BtAddrToString(addr);
    auto it = bleDevices_.find(key);
    if (it != bleDevices_.end()) {
        return it->second.get();
    }
    if (bleDevices_.size() >= HID_HOST_MAX_DEVICES) {
        HILOGE("ble device table full, no session for a new peer (max=%{public}zu)", HID_HOST_MAX_DEVICES);
        return nullptr;
    }
    auto device = std::make_unique<HidHostBleDevice>(addr);
    HidHostBleDevice *raw = device.get();
    bleDevices_[key] = std::move(device);
    {
        std::lock_guard<std::mutex> lock(connStateLock_);
        bleSessionAddrs_.insert(key);
    }
    HILOGI("create ble device session, total=%{public}zu", bleDevices_.size());
    return raw;
}

HidHostBleDevice *HidHostProfile::FindBleByAddrString(const std::string &addrStr)
{
    auto it = bleDevices_.find(addrStr);
    if (it == bleDevices_.end()) {
        return nullptr;
    }
    return it->second.get();
}

bool HidHostProfile::HasBleSession(const std::string &addrStr)
{
    std::lock_guard<std::mutex> lock(connStateLock_);
    return bleSessionAddrs_.find(addrStr) != bleSessionAddrs_.end();
}

HidHostBleDevice *HidHostProfile::FindBleByConnId(int connId)
{
    for (auto &pair : bleDevices_) {
        if (pair.second != nullptr && pair.second->GetConnId() == connId) {
            return pair.second.get();
        }
    }
    return nullptr;
}

bool HidHostProfile::IsLiveBleDevice(const HidHostBleDevice *device) const
{
    if (device == nullptr) {
        return false;
    }
    for (const auto &pair : bleDevices_) {
        if (pair.second.get() == device) {
            return true;
        }
    }
    return false;
}

void HidHostProfile::RemoveBleDeviceIfIdle(const std::string &addrStr)
{
    auto it = bleDevices_.find(addrStr);
    if (it == bleDevices_.end()) {
        return;
    }
    if (it->second != nullptr && !it->second->IsIdle()) {
        return;
    }
    HILOGI("remove idle ble device session, total=%{public}zu", bleDevices_.size());
    bleDevices_.erase(it);
    {
        std::lock_guard<std::mutex> lock(connStateLock_);
        bleSessionAddrs_.erase(addrStr);
    }
    RemoveConnState(addrStr);
}

int HidHostProfile::Connect(const BtAddr &addr)
{
    HILOGI("connect request, transport=br/edr");
    if (!ready_) {
        HILOGE("connect request rejected: profile not ready");
        return BT_BAD_STATUS;
    }
    bool posted = PostTask([this, addr]() {
        HidHostDevice *device = GetOrCreateDevice(addr);
        if (device == nullptr) {
            HILOGE("no session slot for the connect request");
            /* BT_SUCCESS was already returned: report the terminal state. */
            NotifyConnState(addr, HidHostConnState::DISCONNECTED);
            return;
        }
        (void)device->Connect();
    });
    if (!posted) {
        HILOGE("post connect task failed");
        return BT_BAD_STATUS;
    }
    return BT_SUCCESS;
}

int HidHostProfile::Disconnect(const BtAddr &addr)
{
    HILOGI("disconnect request, transport=br/edr");
    if (!ready_) {
        HILOGE("disconnect request rejected: profile not ready");
        return BT_BAD_STATUS;
    }
    bool posted = PostTask([this, addr]() {
        HidHostDevice *device = FindByAddr(addr);
        if (device != nullptr) {
            (void)device->Disconnect();
        }
    });
    if (!posted) {
        HILOGE("post disconnect task failed");
        return BT_BAD_STATUS;
    }
    return BT_SUCCESS;
}

int HidHostProfile::ConnectBle(const BtAddr &addr)
{
    HILOGI("connect request, transport=le");
    if (!ready_) {
        HILOGE("connect request rejected: profile not ready");
        return BT_BAD_STATUS;
    }
    bool posted = PostTask([this, addr]() {
        HidHostBleDevice *device = GetOrCreateBleDevice(addr);
        if (device == nullptr) {
            HILOGW("no ble session for connect request, total=%{public}zu", bleDevices_.size());
            /* BT_SUCCESS was already returned: report the terminal state. */
            NotifyConnState(addr, HidHostConnState::DISCONNECTED);
            return;
        }
        if (device->Connect() != HID_HOST_SUCCESS && device->IsIdle()) {
            /* Keep live state when the rejected attempt left a busy session. */
            HILOGW("ble connect rejected (unavailable), total=%{public}zu", bleDevices_.size());
            NotifyConnState(addr, HidHostConnState::DISCONNECTED);
        }
        /* A failed connect leaves an idle session behind; do not keep a slot. */
        RemoveBleDeviceIfIdle(BtAddrToString(addr));
    });
    if (!posted) {
        HILOGE("post ble connect task failed");
        return BT_BAD_STATUS;
    }
    return BT_SUCCESS;
}

int HidHostProfile::DisconnectBle(const BtAddr &addr)
{
    HILOGI("disconnect request, transport=le");
    if (!ready_) {
        HILOGE("disconnect request rejected: profile not ready");
        return BT_BAD_STATUS;
    }
    bool posted = PostTask([this, addr]() {
        HidHostBleDevice *device = FindBleByAddrString(BtAddrToString(addr));
        if (device != nullptr) {
            (void)device->Disconnect();
        }
    });
    if (!posted) {
        HILOGE("post ble disconnect task failed");
        return BT_BAD_STATUS;
    }
    return BT_SUCCESS;
}

void HidHostProfile::RecvConnectionReq(
    uint16_t lcid, uint8_t id, const L2capConnectionInfo *info, uint16_t lpsm, void *ctx)
{
    (void)ctx;
    if (info == nullptr) {
        HILOGE("info is null");
        return;
    }
    BtAddr addr = info->addr;
    bool posted = GetInstance().PostTask([lcid, id, addr, lpsm]() {
        HidHostProfile &profile = GetInstance();
        std::string key = BtAddrToString(addr);
        bool known = profile.FindByAddrString(key) != nullptr;
        if (!known && lpsm == HID_INTERRUPT_PSM) {
            /* A new session can never accept the interrupt channel without a control one. */
            HILOGE("reject interrupt channel of an unknown peer");
            L2CIF_ConnectRsp(lcid, id, L2CAP_NO_RESOURCES_AVAILABLE, L2CAP_SUCCESS, nullptr);
            return;
        }
        HidHostDevice *device = profile.GetOrCreateDevice(addr);
        if (device == nullptr) {
            HILOGE("session table full, reject lcid=%{public}hu", lcid);
            L2CIF_ConnectRsp(lcid, id, L2CAP_NO_RESOURCES_AVAILABLE, L2CAP_SUCCESS, nullptr);
            return;
        }
        device->OnConnectionReq(lcid, id, lpsm);
        if (!known && !device->IsSessionActive()) {
            /* Rejected right away: do not keep a session nobody uses. */
            profile.RemoveDevice(key);
        }
    });
    if (!posted) {
        /* No one will answer otherwise: reject. */
        HILOGE("post connection req failed, reject lcid=%{public}hu", lcid);
        L2CIF_ConnectRsp(lcid, id, L2CAP_NO_RESOURCES_AVAILABLE, L2CAP_SUCCESS, nullptr);
    }
}

void HidHostProfile::RecvConnectionRsp(
    uint16_t lcid, const L2capConnectionInfo *info, uint16_t result, uint16_t status, void *ctx)
{
    (void)status;
    (void)ctx;
    if (info == nullptr) {
        HILOGE("info is null");
        return;
    }
    BtAddr addr = info->addr;
    bool posted = GetInstance().PostTask([lcid, addr, result]() {
        HidHostDevice *device = GetInstance().FindByAddr(addr);
        if (device == nullptr) {
            HILOGE("device not found");
            return;
        }
        device->OnConnectionRsp(lcid, static_cast<int>(result));
    });
    if (!posted) {
        HILOGE("post connection rsp failed lcid=%{public}hu result=%{public}hu", lcid, result);
    }
}

void HidHostProfile::RecvConfigReq(uint16_t lcid, uint8_t id, const L2capConfigInfo *cfg, void *ctx)
{
    (void)ctx;
    if (cfg == nullptr) {
        return;
    }
    L2capConfigInfo cfgCopy {};
    if (memcpy_s(&cfgCopy, sizeof(L2capConfigInfo), cfg, sizeof(L2capConfigInfo)) != EOK) {
        HILOGE("memcpy_s failed");
        return;
    }
    bool posted = GetInstance().PostTask([lcid, id, cfgCopy]() {
        bool isControl = false;
        HidHostDevice *device = GetInstance().FindByLcid(lcid, &isControl);
        if (device == nullptr) {
            HILOGE("device not found lcid=%{public}hu", lcid);
            L2CIF_ConfigRsp(lcid, id, &cfgCopy, L2CAP_REJECTED, nullptr);
            return;
        }
        device->OnConfigReq(lcid, id, cfgCopy);
    });
    if (!posted) {
        /* No one will answer otherwise: reject. */
        HILOGE("post config req failed, reject lcid=%{public}hu", lcid);
        L2CIF_ConfigRsp(lcid, id, &cfgCopy, L2CAP_REJECTED, nullptr);
    }
}

void HidHostProfile::RecvConfigRsp(uint16_t lcid, const L2capConfigInfo *cfg, uint16_t result, void *ctx)
{
    (void)ctx;
    L2capConfigInfo cfgCopy {};
    if (cfg != nullptr) {
        if (memcpy_s(&cfgCopy, sizeof(L2capConfigInfo), cfg, sizeof(L2capConfigInfo)) != EOK) {
            HILOGE("memcpy_s failed");
        }
    }
    bool posted = GetInstance().PostTask([lcid, cfgCopy, result]() {
        bool isControl = false;
        HidHostDevice *device = GetInstance().FindByLcid(lcid, &isControl);
        if (device == nullptr) {
            HILOGE("device not found lcid=%{public}hu", lcid);
            return;
        }
        device->OnConfigRsp(lcid, cfgCopy, result);
    });
    if (!posted) {
        HILOGE("post config rsp failed lcid=%{public}hu result=%{public}hu", lcid, result);
    }
}

void HidHostProfile::RecvDisconnectionReq(uint16_t lcid, uint8_t id, void *ctx)
{
    (void)ctx;
    bool posted = GetInstance().PostTask([lcid, id]() {
        bool isControl = false;
        HidHostDevice *device = GetInstance().FindByLcid(lcid, &isControl);
        if (device == nullptr) {
            return;
        }
        device->OnDisconnectionReq(lcid, id);
    });
    if (!posted) {
        /* No one will answer otherwise: respond here. */
        HILOGE("post disconnection req failed lcid=%{public}hu", lcid);
        L2CIF_DisconnectionRsp(lcid, id, nullptr);
    }
}

void HidHostProfile::RecvDisconnectionRsp(uint16_t lcid, void *ctx)
{
    (void)ctx;
    bool posted = GetInstance().PostTask([lcid]() {
        bool isControl = false;
        HidHostDevice *device = GetInstance().FindByLcid(lcid, &isControl);
        if (device == nullptr) {
            return;
        }
        device->OnDisconnectionRsp(lcid);
    });
    if (!posted) {
        HILOGE("post disconnection rsp failed lcid=%{public}hu", lcid);
    }
}

void HidHostProfile::DisconnectAbnormal(uint16_t lcid, uint8_t reason, void *ctx)
{
    (void)ctx;
    bool posted = GetInstance().PostTask([lcid, reason]() {
        bool isControl = false;
        HidHostDevice *device = GetInstance().FindByLcid(lcid, &isControl);
        if (device == nullptr) {
            return;
        }
        device->OnDisconnectAbnormal(lcid, reason);
    });
    if (!posted) {
        HILOGE("post abnormal disconnect failed lcid=%{public}hu reason=%{public}u", lcid,
            static_cast<unsigned int>(reason));
    }
}

void HidHostProfile::RecvData(uint16_t lcid, Packet *pkt, void *ctx)
{
    (void)ctx;
    if (pkt == nullptr) {
        return;
    }
    uint32_t size = PacketSize(pkt);
    std::vector<uint8_t> data;
    if (size > 0) {
        data.resize(size);
        PacketRead(pkt, data.data(), 0, size);
    }
    bool posted = GetInstance().PostTask([lcid, data = std::move(data)]() {
        bool isControl = false;
        HidHostDevice *device = GetInstance().FindByLcid(lcid, &isControl);
        if (device == nullptr) {
            return;
        }
        device->OnRecvData(lcid, data);
    });
    if (!posted) {
        HILOGE("post recv data failed lcid=%{public}hu", lcid);
    }
}

void HidHostProfile::RemoteBusy(uint16_t lcid, uint8_t isBusy, void *ctx)
{
    (void)ctx;
    HILOGI("lcid=%{public}hu busy=%{public}u", lcid, isBusy);
}
}  // namespace bluetooth
}  // namespace OHOS

