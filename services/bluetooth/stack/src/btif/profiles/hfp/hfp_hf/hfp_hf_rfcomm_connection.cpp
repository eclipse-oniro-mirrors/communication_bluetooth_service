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

#include "hfp_hf_rfcomm_connection.h"

#include "btstack.h"
#include "hfp_addr_util.h"
#include "hfp_hf_gap_client.h"
#include "log.h"

namespace OHOS {
namespace bluetooth {
std::map<uint16_t, std::string> HfpHfRfcommConnection::devMap_;
std::mutex HfpHfRfcommConnection::devMapMutex_;

int HfpHfRfcommConnection::Init()
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    devMap_.clear();
    return BT_SUCCESS;
}

void HfpHfRfcommConnection::CleanUp()
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    devMap_.clear();
}

int HfpHfRfcommConnection::Create()
{
    int ret = gap_->RegisterServiceSecurity(remoteAddr_, remoteScn_);
    HFP_HF_RETURN_IF_FAIL(ret);
    serviceSecurityRegistered_ = true;

    RfcommConnectReqInfo info = {
        remoteAddr_, remoteScn_, HFP_HF_COMMAND_MTU,
        HFP_RFCOMM_CONNECTION_EVENTS, fn_, nullptr
    };
    ret = RFCOMM_ConnectChannel(&info, &connHandle_);
    if (ret != BT_SUCCESS) {
        (void)DeregisterServiceSecurity();
        return ret;
    }
    return BT_SUCCESS;
}

int HfpHfRfcommConnection::Connect()
{
    int ret = Create();
    HFP_HF_RETURN_IF_FAIL(ret);

    std::string addr = HfpAddrToStr(remoteAddr_);
    HfpHfRfcommConnection::AddConnectionDevice(connHandle_, addr);

    return BT_SUCCESS;
}

int HfpHfRfcommConnection::Disconnect() const
{
    int ret = RFCOMM_DisconnectChannel(connHandle_);

    int deregRet = DeregisterServiceSecurity();
    if (deregRet != BT_SUCCESS) {
        LOG_WARN("[HFP HF]%{public}s(): DeregisterServiceSecurity failed[%{public}d]", __FUNCTION__, deregRet);
    }

    return ret;
}

int HfpHfRfcommConnection::ReadData(Packet **pkt) const
{
    int ret = RFCOMM_Read(connHandle_, pkt);
    if ((ret != RFCOMM_SUCCESS) && (ret != RFCOMM_NO_DATA)) {
        LOG_ERROR("[HFP HF]%{public}s():ret[%{public}d]", __FUNCTION__, ret);
    }
    return ret;
}

int HfpHfRfcommConnection::WriteData(Packet &pkt) const
{
    int ret = RFCOMM_Write(connHandle_, &pkt);
    HFP_HF_RETURN_IF_FAIL(ret);
    return BT_SUCCESS;
}

void HfpHfRfcommConnection::SetConnectionHandle(uint16_t handle)
{
    connHandle_ = handle;
}

uint16_t HfpHfRfcommConnection::GetConnectionHandle() const
{
    return connHandle_;
}

void HfpHfRfcommConnection::SetRemoteAddr(const std::string &addr)
{
    if (!HfpStrToAddr(addr, remoteAddr_)) {
        LOG_WARN("[HFP HF]SetRemoteAddr: invalid address");
        for (size_t i = 0; i < BT_ADDRESS_SIZE; ++i) {
            remoteAddr_.addr[i] = 0;
        }
        remoteAddr_.type = BT_PUBLIC_DEVICE_ADDRESS;
    }
}

void HfpHfRfcommConnection::SetRemoteScn(uint8_t scn)
{
    remoteScn_ = scn;
}

uint8_t HfpHfRfcommConnection::GetRemoteScn() const
{
    return remoteScn_;
}

int HfpHfRfcommConnection::DeregisterServiceSecurity() const
{
    if (!serviceSecurityRegistered_) {
        return BT_SUCCESS;
    }

    int ret = gap_->DeregisterServiceSecurity(remoteAddr_);
    if (ret == GAP_ERR_INVAL_PARAM) {
        serviceSecurityRegistered_ = false;
        return BT_SUCCESS;
    }
    if (ret != BT_SUCCESS) {
        LOG_WARN("[HFP HF]%{public}s(): DeregisterServiceSecurity failed[%{public}d]", __FUNCTION__, ret);
        return ret;
    }
    serviceSecurityRegistered_ = false;
    return BT_SUCCESS;
}

std::string HfpHfRfcommConnection::GetRemoteAddressByHandle(uint16_t handle)
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    auto it = devMap_.find(handle);
    if (it != devMap_.end()) {
        return it->second;
    } else {
        return "";
    }
}

void HfpHfRfcommConnection::AddConnectionDevice(uint16_t handle, std::string addr)
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    // The RFCOMM handle is reused as soon as the previous channel is closed,
    // so the entry of the stale session has to be overwritten. With insert()
    // the new address would be dropped and the session would be attributed to
    // the device of the previous connection.
    devMap_.insert_or_assign(handle, std::move(addr));
}

void HfpHfRfcommConnection::RemoveConnectionDevice(uint16_t handle)
{
    std::lock_guard<std::mutex> lock(devMapMutex_);
    devMap_.erase(handle);
}
}  // namespace bluetooth
}  // namespace OHOS