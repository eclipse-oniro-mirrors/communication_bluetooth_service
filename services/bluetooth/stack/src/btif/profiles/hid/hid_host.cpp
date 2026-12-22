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

#include "btif/profiles/hid/hid.h"
#include "btif/profiles/profile_interfaces.h"

#include <cstring>
#include <mutex>

#include "btif/core/core_device_store.h"
#include "securec.h"
#include "btstack.h"
#include "hid_host_profile.h"
#include "hid_common.h"
#include "log.h"
#include "types/bt_transport.h"

/* btif HID Host: resolve BR/EDR or BLE transport from bond store. */

namespace {

using namespace OHOS::bluetooth;

std::mutex g_lock;
bthh_callbacks_t g_cbs = {};
bool g_inited = false;

/* BLE HOGP uses the bond store for transport and LE address type. */
bool ResolveLeTransport(const RawAddress &in, BtAddr *out)
{
    for (const auto &record : CoreDeviceStore::Snapshot()) {
        if (memcmp(record.address.data(), in.address, BT_ADDRESS_SIZE) != 0) {
            continue;
        }
        if (!record.hasIdentity && record.transport != BT_TRANSPORT_LE) {
            return false;
        }
        out->type = record.addressType;
        return true;
    }
    return false;
}

bthh_connection_state_t ToBthhState(HidHostConnState state)
{
    switch (state) {
        case HidHostConnState::CONNECTING:
            return BTHH_CONN_STATE_CONNECTING;
        case HidHostConnState::CONNECTED:
            return BTHH_CONN_STATE_CONNECTED;
        case HidHostConnState::DISCONNECTING:
            return BTHH_CONN_STATE_DISCONNECTING;
        case HidHostConnState::DISCONNECTED:
        default:
            return BTHH_CONN_STATE_DISCONNECTED;
    }
}

void OnProfileConnState(const BtAddr &addr, HidHostConnState state)
{
    bthh_connection_state_callback cb = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        cb = g_cbs.connection_state_cb;
    }
    if (cb == nullptr) {
        return;
    }
    RawAddress raw {};
    BtAddrToRaw(addr, &raw);
    HILOGI("btif connection_state=%{public}d", static_cast<int>(state));
    cb(&raw, ToBthhState(state));
}

bt_status_t BtifHidHostInit(bthh_callbacks_t* callbacks)
{
    if (callbacks == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    std::lock_guard<std::mutex> lock(g_lock);
    g_cbs = *callbacks;
    if (g_inited) {
        return BT_STATUS_SUCCESS;
    }
    int ret = HidHostProfile::GetInstance().Init(OnProfileConnState);
    if (ret != BT_SUCCESS) {
        g_cbs = {};
        HILOGE("Init failed ret=%{public}d", ret);
        return BT_STATUS_FAIL;
    }
    g_inited = true;
    HILOGI("btif init ok");
    return BT_STATUS_SUCCESS;
}

bt_status_t BtifHidHostConnect(RawAddress* bd_addr)
{
    if (bd_addr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    BtAddr addr {};
    RawToBtAddr(*bd_addr, &addr);
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_inited) {
            return BT_STATUS_NOT_READY;
        }
    }
    const bool isLe = ResolveLeTransport(*bd_addr, &addr);
    HILOGI("btif connect transport=%{public}s, addr.type=%{public}d", isLe ? "le" : "br/edr", addr.type);
    HidHostProfile &profile = HidHostProfile::GetInstance();
    int ret = isLe ? profile.ConnectBle(addr) : profile.Connect(addr);
    HILOGI("btif connect transport=%{public}s ret=%{public}d", isLe ? "le" : "br/edr", ret);
    return (ret == BT_SUCCESS) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t BtifHidHostDisconnect(RawAddress* bd_addr)
{
    if (bd_addr == nullptr) {
        return BT_STATUS_PARM_INVALID;
    }
    BtAddr addr {};
    RawToBtAddr(*bd_addr, &addr);
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_inited) {
            return BT_STATUS_NOT_READY;
        }
    }
    const bool isLe = ResolveLeTransport(*bd_addr, &addr);
    HidHostProfile &profile = HidHostProfile::GetInstance();
    int ret = isLe ? profile.DisconnectBle(addr) : profile.Disconnect(addr);
    HILOGI("btif disconnect transport=%{public}s ret=%{public}d", isLe ? "le" : "br/edr", ret);
    return (ret == BT_SUCCESS) ? BT_STATUS_SUCCESS : BT_STATUS_FAIL;
}

bt_status_t BtifHidHostVirtualUnplug(RawAddress* bd_addr)
{
    /* The profile has no VUP message, so treat it as a plain disconnect. */
    return BtifHidHostDisconnect(bd_addr);
}

/* The calls below are part of bthh_interface_t but the host profile has no HIDP request
 * path yet: nothing is sent on the control channel and no report_cb/protocol_mode_cb/
 * idle_time_cb is fired. Returning SUCCESS would tell the caller an operation happened
 * when nothing went over the air, so report UNSUPPORTED instead. */
bt_status_t BtifHidHostSetInfo(RawAddress* bd_addr, bthh_hid_info_t hid_info)
{
    (void)bd_addr;
    (void)hid_info;
    /* Every attribute comes from SDP; there is no per-device info store to update. */
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BtifHidHostGetProtocol(RawAddress* bd_addr, bthh_protocol_mode_t protocolMode)
{
    (void)bd_addr;
    (void)protocolMode;
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BtifHidHostSetProtocol(RawAddress* bd_addr, bthh_protocol_mode_t protocolMode)
{
    (void)bd_addr;
    (void)protocolMode;
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BtifHidHostGetIdleTime(RawAddress* bd_addr)
{
    (void)bd_addr;
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BtifHidHostSetIdleTime(RawAddress* bd_addr, uint8_t idleTime)
{
    (void)bd_addr;
    (void)idleTime;
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BtifHidHostGetReport(RawAddress* bd_addr, bthh_report_type_t reportType, uint8_t reportId,
    int bufferSize)
{
    (void)bd_addr;
    (void)reportType;
    (void)reportId;
    (void)bufferSize;
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BtifHidHostSetReport(RawAddress* bd_addr, bthh_report_type_t reportType, char* report)
{
    (void)bd_addr;
    (void)reportType;
    (void)report;
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BtifHidHostSendData(RawAddress* bd_addr, char* data)
{
    (void)bd_addr;
    (void)data;
    return BT_STATUS_UNSUPPORTED;
}

void BtifHidHostCleanup(void)
{
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_inited) {
            g_cbs = {};
            return;
        }
        /* Drop the callback table first: the profile reports DISCONNECTED while tearing down. */
        g_cbs = {};
        g_inited = false;
    }
    /* Never hold g_lock here: Cleanup() joins the profile dispatcher, and the callbacks
     * running on that thread take g_lock, so holding it would deadlock this thread
     * against the dispatcher and leave the join pending forever. */
    HidHostProfile::GetInstance().Cleanup();
    HILOGI("btif cleanup");
}

} // namespace

const void *ProfileInterfaces::GetHidHost()
{
    static const bthh_interface_t table = {
        sizeof(bthh_interface_t),
        BtifHidHostInit,
        BtifHidHostConnect,
        BtifHidHostDisconnect,
        BtifHidHostVirtualUnplug,
        BtifHidHostSetInfo,
        BtifHidHostGetProtocol,
        BtifHidHostSetProtocol,
        BtifHidHostGetIdleTime,
        BtifHidHostSetIdleTime,
        BtifHidHostGetReport,
        BtifHidHostSetReport,
        BtifHidHostSendData,
        BtifHidHostCleanup,
    };
    return &table;
}
