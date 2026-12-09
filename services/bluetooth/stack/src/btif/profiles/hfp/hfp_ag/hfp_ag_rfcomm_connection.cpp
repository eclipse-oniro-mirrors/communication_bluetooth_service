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

#include "hfp_ag_rfcomm_connection.h"

#include "btstack.h"
#include "hfp_ag_gap_client.h"
#include "hfp_addr_util.h"
#include "log.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {
std::map<uint16_t, std::string> HfpAgRfcommConnection::devMap_;
std::mutex HfpAgRfcommConnection::devMapMutex_;

int HfpAgRfcommConnection::Init()
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    devMap_.clear();
    return BT_SUCCESS;
}

void HfpAgRfcommConnection::CleanUp()
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    devMap_.clear();
}

int HfpAgRfcommConnection::Create()
{
    HILOGI("[HFP AG]%{public}s():Create remoteScn_ = %{public}d", __FUNCTION__, remoteScn_);
    int ret = gap_->RegisterServiceSecurity(remoteAddr_, remoteScn_);
    HFP_AG_RETURN_IF_FAIL(ret);
    /* BT_ALREADY means a registration for the same address, scn and service is
     * still in the GAP list. It stays in effect, so this side owns it and has
     * to release it on teardown as well. */
    serviceSecurityRegistered_ = true;

    RfcommConnectReqInfo info = {
        remoteAddr_, remoteScn_, HFP_AG_COMMAND_MTU,
        HFP_RFCOMM_CONNECTION_EVENTS, fn_, nullptr
    };
    ret = RFCOMM_ConnectChannel(&info, &connHandle_);
    if ((ret != BT_SUCCESS) && (ret != BT_ALREADY)) {
        /* The channel could not be opened: release the registration right
         * away, otherwise it stays in the GAP list with this address and is
         * matched before the next registration, keeping its old mode. */
        DeregisterServiceSecurity();
        return ret;
    }

    return BT_SUCCESS;
}

int HfpAgRfcommConnection::Connect()
{
    int ret = Create();
    HFP_AG_RETURN_IF_FAIL(ret);

    std::string addr = HfpAddrToStr(remoteAddr_);
    HfpAgRfcommConnection::AddConnectionDevice(connHandle_, addr);

    return BT_SUCCESS;
}

int HfpAgRfcommConnection::Disconnect() const
{
    int ret = RFCOMM_DisconnectChannel(connHandle_);
    /* The registration has to be released even when closing the channel
     * failed, otherwise it stays in the GAP list and is matched before the
     * next registration. */
    int secRet = DeregisterServiceSecurity();
    if ((ret != BT_SUCCESS) && (ret != BT_ALREADY)) {
        HILOGE("[HFP AG]%{public}s():ret[%{public}d]", __FUNCTION__, ret);
        return ret;
    }
    if ((secRet != BT_SUCCESS) && (secRet != BT_ALREADY)) {
        HILOGE("[HFP AG]%{public}s():ret[%{public}d]", __FUNCTION__, secRet);
        return secRet;
    }
    return BT_SUCCESS;
}

int HfpAgRfcommConnection::DeregisterServiceSecurity() const
{
    if (!serviceSecurityRegistered_) {
        /* Nothing was registered by this side (acceptor role, or already
         * released on another teardown path): nothing to do. */
        return BT_SUCCESS;
    }

    int ret = gap_->DeregisterServiceSecurity(remoteAddr_);
    if (ret == GAP_ERR_INVAL_PARAM) {
        /* The record is already gone, which is the wanted state. It can happen
         * when another session of the same address released it first. */
        serviceSecurityRegistered_ = false;
        return BT_SUCCESS;
    }
    if (ret != BT_SUCCESS) {
        HILOGE("[HFP AG]%{public}s():DeregisterServiceSecurity failed, ret[%{public}d]", __FUNCTION__, ret);
        return ret;
    }
    serviceSecurityRegistered_ = false;
    return BT_SUCCESS;
}

int HfpAgRfcommConnection::ReadData(Packet **pkt) const
{
    int ret = RFCOMM_Read(connHandle_, pkt);
    if ((ret != RFCOMM_SUCCESS) && (ret != RFCOMM_NO_DATA)) {
        HILOGE("[HFP AG]%{public}s():ret[%{public}d]", __FUNCTION__, ret);
    }
    return ret;
}

int HfpAgRfcommConnection::WriteData(Packet &pkt) const
{
    int ret = RFCOMM_Write(connHandle_, &pkt);
    HFP_AG_RETURN_IF_FAIL(ret);
    return BT_SUCCESS;
}

void HfpAgRfcommConnection::SetConnectionHandle(uint16_t handle)
{
    connHandle_ = handle;
}

uint16_t HfpAgRfcommConnection::GetConnectionHandle() const
{
    return connHandle_;
}

void HfpAgRfcommConnection::SetRemoteAddr(const std::string &addr)
{
    if (!HfpStrToAddr(addr, remoteAddr_)) {
        HILOGE("[HFP AG]%{public}s():Invalid address", __FUNCTION__);
    }
}

void HfpAgRfcommConnection::SetRemoteScn(uint8_t scn)
{
    remoteScn_ = scn;
}

uint8_t HfpAgRfcommConnection::GetRemoteScn() const
{
    return remoteScn_;
}

std::string HfpAgRfcommConnection::GetRemoteAddressByHandle(uint16_t handle)
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    auto it = devMap_.find(handle);
    if (it != devMap_.end()) {
        return it->second;
    } else {
        return "";
    }
}

void HfpAgRfcommConnection::AddConnectionDevice(uint16_t handle, std::string addr)
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    // The RFCOMM handle is reused as soon as the previous channel is closed,
    // so the entry of the stale session has to be overwritten. With insert()
    // the new address would be dropped and the session would be attributed to
    // the device of the previous connection.
    devMap_.insert_or_assign(handle, std::move(addr));
}

void HfpAgRfcommConnection::RemoveConnectionDevice(uint16_t handle)
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    devMap_.erase(handle);
}
}  // namespace bluetooth
}  // namespace OHOS