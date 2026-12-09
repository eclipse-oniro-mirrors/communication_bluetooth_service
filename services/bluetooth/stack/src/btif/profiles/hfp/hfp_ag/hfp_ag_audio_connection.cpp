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

#include "hfp_ag_audio_connection.h"

#include <cstring>
#include "btstack.h"
#include "common/raw_address.h"
#include "hfp_addr_util.h"
#include "hfp_ag_profile_event_sender.h"
#include "log_util.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {
std::string HfpAgAudioConnection::activeAddr_ {nullAddress};
std::mutex HfpAgAudioConnection::activeAddrMutex_;
std::vector<HfpAgAudioConnection::AudioDevice> HfpAgAudioConnection::audioDevices_ {};
std::recursive_mutex HfpAgAudioConnection::audioDevicesMutex_;

BtmScoCallbacks HfpAgAudioConnection::cbs_ = {
    &HfpAgAudioConnection::OnConnectCompleted,
    &HfpAgAudioConnection::OnConnectionChanged,
    &HfpAgAudioConnection::OnDisconnectCompleted,
    &HfpAgAudioConnection::OnConnectRequest,
    &HfpAgAudioConnection::OnWriteVoiceSettingCompleted,
};

void HfpAgAudioConnection::SetRemoteAddr(const std::string &addr)
{
    remoteAddr_ = addr;
}

void HfpAgAudioConnection::SetActiveDevice(const std::string &address)
{
    std::lock_guard<std::mutex> lock(activeAddrMutex_);
    activeAddr_ = address;
}

bool HfpAgAudioConnection::IsAudioConnected(const std::string &address)
{
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    auto dev = GetDeviceByAddr(address);
    if (dev != audioDevices_.end()) {
        if (dev->lastConnectResult == ConnectResult::SUCCESS) {
            return true;
        }
    }

    return false;
}

std::string HfpAgAudioConnection::GetActiveDevice()
{
    std::lock_guard<std::mutex> lock(activeAddrMutex_);
    return activeAddr_;
}

BtAddr HfpAgAudioConnection::ConvertToBtAddr(std::string address)
{
    BtAddr btAddr;
    for (int i = 0; i < RawAddress::BT_ADDRESS_BYTE_LEN; ++i) {
        char byteStr[3] = {address[i * HFP_ADDR_BYTE_STRIDE], address[i * HFP_ADDR_BYTE_STRIDE + 1], '\0'};
        btAddr.addr[i] = static_cast<uint8_t>(strtol(byteStr, nullptr, HEX_RADIX));
    }
    btAddr.type = BT_PUBLIC_DEVICE_ADDRESS;
    return btAddr;
}

int HfpAgAudioConnection::Register()
{
    {
        std::lock_guard<std::mutex> lock(activeAddrMutex_);
        activeAddr_ = nullAddress;
    }
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    std::vector<HfpAgAudioConnection::AudioDevice>().swap(audioDevices_);
    int ret = BTM_RegisterScoCallbacks(&cbs_, nullptr);
    HFP_AG_RETURN_IF_FAIL(ret);
    return ret;
}

int HfpAgAudioConnection::Deregister()
{
    int ret = BTM_DeregisterScoCallbacks(&cbs_);
    {
        std::lock_guard<std::mutex> lock(activeAddrMutex_);
        activeAddr_ = nullAddress;
    }
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    std::vector<HfpAgAudioConnection::AudioDevice>().swap(audioDevices_);
    HFP_AG_RETURN_IF_FAIL(ret);
    return ret;
}

void HfpAgAudioConnection::SetSupportFeatures(bool escoSupport, bool escoS4Support, int inUseCodec)
{
    escoSupport_ = escoSupport;
    escoS4Support_ = escoS4Support;
    inUseCodec_ = inUseCodec;
    HILOGI("escoSupport_: %{public}d, escoS4Support_: %{public}d, inUseCodec_: %{public}d",
        escoSupport_,
        escoS4Support_,
        inUseCodec_);
}

std::vector<HfpAgAudioConnection::AudioDevice>::iterator HfpAgAudioConnection::GetDeviceByAddr(const std::string &addr)
{
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    // The device is stored with the address of the profile (lower case) while
    // the controller callbacks report it in upper case, so the key has to be
    // normalized. Otherwise the device is not found and the callback is
    // dropped, the framework never learns that the audio bearer failed.
    std::string key = NormalizeAddrKey(addr);
    std::vector<HfpAgAudioConnection::AudioDevice>::iterator it;
    for (it = audioDevices_.begin(); it != audioDevices_.end(); ++it) {
        if (NormalizeAddrKey(it->addr) == key) {
            break;
        }
    }
    return it;
}

std::vector<HfpAgAudioConnection::AudioDevice>::iterator HfpAgAudioConnection::GetDeviceByHandle(uint16_t handle)
{
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    std::vector<HfpAgAudioConnection::AudioDevice>::iterator it;
    for (it = audioDevices_.begin(); it != audioDevices_.end(); ++it) {
        if (it->handle == handle) {
            break;
        }
    }
    return it;
}

int HfpAgAudioConnection::ConnectByMsbc(AudioDevice &dev, BtAddr btAddr) const
{
    int ret = BTM_WriteVoiceSetting(BTM_VOICE_SETTING_TRANS);
    HFP_AG_RETURN_IF_FAIL(ret);

    dev.linkType = LINK_TYPE_ESCO;

    if (dev.lastParam != ScoParamSet::MSBC_ESCO_T2) {
        HILOGI("Try connect by MSBC T2.");
        BtmCreateEscoConnectionParam param = MSBC_T2_PARAM;
        param.addr = btAddr;
        ret = BTM_CreateEscoConnection(&param);
        HFP_AG_RETURN_IF_FAIL(ret);
        dev.lastParam = ScoParamSet::MSBC_ESCO_T2;
    } else if (!BTM_IsSecureConnection(&btAddr)) {
        HILOGI("Try connect by MSBC T1.");
        BtmCreateEscoConnectionParam param = MSBC_T1_PARAM;
        param.addr = btAddr;
        ret = BTM_CreateEscoConnection(&param);
        HFP_AG_RETURN_IF_FAIL(ret);
        dev.lastParam = ScoParamSet::MSBC_ESCO_T1;
    } else {
        HILOGE("No valid MSBC parameter set for current link state");
        return BT_BAD_PARAM;
    }

    HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(remoteAddr_, HFP_AG_AUDIO_CONNECTING_EVT);
    return ret;
}

int HfpAgAudioConnection::ConnectByCvsd(AudioDevice &dev, BtAddr btAddr, bool cvsdEscoFailed) const
{
    int ret = BTM_WriteVoiceSetting(BTM_VOICE_SETTING_CVSD);
    HFP_AG_RETURN_IF_FAIL(ret);

    if (escoSupport_ && !cvsdEscoFailed && escoS4Support_) {
        HILOGI("Try connect by CVSD ESCO S4.");
        dev.linkType = LINK_TYPE_ESCO;
        dev.lastParam = ScoParamSet::CVSD_ESCO_S4;
        BtmCreateEscoConnectionParam param = CVSD_ESCO_S4_PARAM;
        param.addr = btAddr;
        ret = BTM_CreateEscoConnection(&param);
        HFP_AG_RETURN_IF_FAIL(ret);
    } else if ((dev.lastParam == ScoParamSet::CVSD_ESCO_S4) && !BTM_IsSecureConnection(&btAddr)) {
        HILOGI("Try connect by CVSD ESCO S1.");
        dev.linkType = LINK_TYPE_ESCO;
        dev.lastParam = ScoParamSet::CVSD_ESCO_S1;
        BtmCreateEscoConnectionParam param = CVSD_ESCO_S1_PARAM;
        param.addr = btAddr;
        ret = BTM_CreateEscoConnection(&param);
        HFP_AG_RETURN_IF_FAIL(ret);
    } else if (!BTM_IsSecureConnection(&btAddr)) {
        dev.linkType = LINK_TYPE_SCO;
        HILOGI("Try connect by CVSD SCO.");
        dev.lastParam = ScoParamSet::CVSD_SCO;
        BtmCreateScoConnectionParam param = CVSD_SCO_PARAM;
        param.addr = btAddr;
        ret = BTM_CreateScoConnection(&param);
        HFP_AG_RETURN_IF_FAIL(ret);
    } else {
        HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(remoteAddr_, HFP_AG_AUDIO_CONNECT_FAILED_EVT);
        return ret;
    }

    HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(remoteAddr_, HFP_AG_AUDIO_CONNECTING_EVT);
    return ret;
}

void HfpAgAudioConnection::DetermineEscoFailureFlags(const AudioDevice &dev,
                                                     bool &msbcEscoFailed, bool &cvsdEscoFailed)
{
    if (dev.lastConnectResult != ConnectResult::FAIL) {
        return;
    }
    if (dev.lastParam == ScoParamSet::MSBC_ESCO_T2 || dev.lastParam == ScoParamSet::MSBC_ESCO_T1) {
        HILOGI("HfpAgAudioConnection::ConnectAudio msbcEscoFailed is true");
        msbcEscoFailed = true;
    } else if (dev.lastParam == ScoParamSet::CVSD_ESCO_S4 || dev.lastParam == ScoParamSet::CVSD_ESCO_S1) {
        HILOGI("HfpAgAudioConnection::ConnectAudio cvsdEscoFailed is true");
        cvsdEscoFailed = true;
    } else {
        HILOGI("Audio device: %{public}s, lastParam: %{public}hhu",
            GetEncryptAddr(dev.addr).c_str(), static_cast<uint8_t>(dev.lastParam));
    }
}

bool HfpAgAudioConnection::CheckExistingSco(const BtAddr &btAddr, AudioDevice &dev)
{
    uint16_t connectedHandle = 0;
    if (!BTM_GetConnectedScoHandle(&btAddr, &connectedHandle)) {
        return false;
    }
    HILOGI("Audio bearer of %{public}s is already up, handle:%{public}d, no new setup",
        GetEncryptAddr(dev.addr).c_str(), connectedHandle);
    dev.handle = connectedHandle;
    dev.lastConnectResult = ConnectResult::SUCCESS;
    HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev.addr, HFP_AG_AUDIO_CONNECTED_EVT);
    return true;
}

int HfpAgAudioConnection::ConnectAudio() const
{
    HILOGI("Connect SCO to %{public}s", GetEncryptAddr(remoteAddr_).c_str());
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);

    std::string activeAddr;
    {
        std::lock_guard<std::mutex> lock(activeAddrMutex_);
        activeAddr = activeAddr_;
    }
    if (remoteAddr_ != activeAddr) {
        HILOGW("remoteAddr: %{public}s and activeAddr_: %{public}s match failed!",
            GetEncryptAddr(remoteAddr_).c_str(), GetEncryptAddr(activeAddr).c_str());
        HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(remoteAddr_, HFP_AG_AUDIO_CONNECT_FAILED_EVT);
        return BT_BAD_PARAM;
    }

    auto dev = GetDeviceByAddr(remoteAddr_);
    if (dev == audioDevices_.end()) {
        HfpAgAudioConnection::AudioDevice audioDev;
        audioDev.role = AudioRole::INITIATOR;
        audioDev.addr = remoteAddr_;
        audioDevices_.push_back(audioDev);
        dev = GetDeviceByAddr(remoteAddr_);
        HILOGI("Create Audio device for %{public}s", GetEncryptAddr(remoteAddr_).c_str());
    } else {
        HILOGI("Audio device: %{public}s already in device list", GetEncryptAddr(remoteAddr_).c_str());
    }

    bool msbcEscoFailed = false;
    bool cvsdEscoFailed = false;
    DetermineEscoFailureFlags(*dev, msbcEscoFailed, cvsdEscoFailed);

    BtAddr btAddr = ConvertToBtAddr(remoteAddr_);
    if (CheckExistingSco(btAddr, *dev)) {
        return BT_SUCCESS;
    }

    if (inUseCodec_ == HFP_AG_CODEC_MSBC) {
        if ((!msbcEscoFailed || (dev->lastParam == ScoParamSet::MSBC_ESCO_T2)) && escoSupport_) {
            return ConnectByMsbc(*dev, btAddr);
        }
        HILOGW("Need re-negotiate codec.");
        HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev->addr, HFP_AG_SETUP_CODEC_CVSD);
        return BT_BAD_PARAM;
    } else if (inUseCodec_ == HFP_AG_CODEC_CVSD) {
        return ConnectByCvsd(*dev, btAddr, cvsdEscoFailed);
    }
    HILOGI("RemoteAddr: %{public}s, invalid codec: %{public}d",
        GetEncryptAddr(remoteAddr_).c_str(), inUseCodec_);
    return BT_BAD_PARAM;
}

int HfpAgAudioConnection::DisconnectAudio() const
{
    HILOGI("Disconnect SCO from %{public}s", GetEncryptAddr(remoteAddr_).c_str());
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);

    int ret;
    auto dev = GetDeviceByAddr(remoteAddr_);
    if (dev != audioDevices_.end()) {
        ret = BTM_DisconnectScoConnection(dev->handle, REMOTE_USER_TERMINATED_CONNECTION);
        HFP_AG_RETURN_IF_FAIL(ret);
        HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(remoteAddr_, HFP_AG_AUDIO_DISCONNECTING_EVT);
    } else {
        HILOGW("%{public}s: Invalid Address", GetEncryptAddr(remoteAddr_).c_str());
        ret = BT_DEVICE_ERROR;
    }
    return ret;
}

int HfpAgAudioConnection::AcceptByMsbc(BtAddr btAddr)
{
    int ret = BTM_WriteVoiceSetting(BTM_VOICE_SETTING_TRANS);
    HFP_AG_RETURN_IF_FAIL(ret);

    if (BTM_IsSecureConnection(&btAddr)) {
        HILOGI("Accept by MSBC T2.");
        BtmCreateEscoConnectionParam param = MSBC_T2_PARAM;
        param.addr = btAddr;
        ret = BTM_AcceptEscoConnectionRequest(&param);
        HFP_AG_RETURN_IF_FAIL(ret);
    } else {
        HILOGI("Accept by MSBC T1.");
        BtmCreateEscoConnectionParam param = MSBC_T1_PARAM;
        param.addr = btAddr;
        ret = BTM_AcceptEscoConnectionRequest(&param);
        HFP_AG_RETURN_IF_FAIL(ret);
    }

    return ret;
}

int HfpAgAudioConnection::AcceptByCvsd(const AudioDevice &dev, BtAddr btAddr) const
{
    int ret = BTM_WriteVoiceSetting(BTM_VOICE_SETTING_CVSD);
    HFP_AG_RETURN_IF_FAIL(ret);

    if (dev.linkType == LINK_TYPE_ESCO && escoSupport_) {
        if (escoS4Support_) {
            HILOGI("Accept by CVSD ESCO S4.");
            BtmCreateEscoConnectionParam param = CVSD_ESCO_S4_PARAM;
            param.addr = btAddr;
            ret = BTM_AcceptEscoConnectionRequest(&param);
            HFP_AG_RETURN_IF_FAIL(ret);
        } else {
            HILOGI("Accept by CVSD ESCO S1.");
            BtmCreateEscoConnectionParam param = CVSD_ESCO_S1_PARAM;
            param.addr = btAddr;
            ret = BTM_AcceptEscoConnectionRequest(&param);
            HFP_AG_RETURN_IF_FAIL(ret);
        }
    } else if (dev.linkType == LINK_TYPE_SCO) {
        HILOGI("Accept by CVSD SCO.");
        BtmCreateScoConnectionParam param = CVSD_SCO_PARAM;
        param.addr = btAddr;
        ret = BTM_AcceptScoConnectionRequest(&param);
        HFP_AG_RETURN_IF_FAIL(ret);
    } else {
        HILOGI("CVSD ESCO connection fail, "
            "linktype: %{public}hhu and escoSupport: %{public}d are not matched!",
            dev.linkType,
            escoSupport_);
        return BT_BAD_PARAM;
    }

    return ret;
}

int HfpAgAudioConnection::AcceptAudioConnection() const
{
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    int ret = BT_SUCCESS;
    BtAddr btAddr = ConvertToBtAddr(remoteAddr_);

    // Only accpet CVSD sco from remote device.
    auto dev = GetDeviceByAddr(remoteAddr_);
    if (dev != audioDevices_.end()) {
        if (inUseCodec_ == HFP_AG_CODEC_MSBC) {
            if (dev->linkType == LINK_TYPE_ESCO && escoSupport_) {
                return AcceptByMsbc(btAddr);
            } else {
                HILOGI("MSBC ESCO connection fail, "
                    "linktype: %{public}hhu and escoSupport: %{public}d are not matched!",
                    dev->linkType,
                    escoSupport_);
                return BT_BAD_PARAM;
            }
        } else if (inUseCodec_ == HFP_AG_CODEC_CVSD) {
            return AcceptByCvsd(*dev, btAddr);
        } else {
            HILOGI("Invalid Codec: %{public}d", inUseCodec_);
            return BT_BAD_PARAM;
        }
    } else {
        HILOGW("%{public}s: Invalid Address", GetEncryptAddr(remoteAddr_).c_str());
        return BT_BAD_PARAM;
    }

    return ret;
}

int HfpAgAudioConnection::RejectAudioConnection() const
{
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    HILOGI("Reject sco connect request from %{public}s", GetEncryptAddr(remoteAddr_).c_str());
    BtAddr btAddr = ConvertToBtAddr(remoteAddr_);
    BtmRejectScoConnectionRequestParam param = {btAddr, REJECT_DUE_TO_LIMITED_RESOURCES};

    int ret = BTM_RejectScoConnectionRequest(&param);
    HFP_AG_RETURN_IF_FAIL(ret);

    return ret;
}

void HfpAgAudioConnection::OnConnectRequest(const BtmScoConnectionRequestParam *param, void *context)
{
    HfpScoConnectionRequestParam parameters;
    parameters.linkType = param->linkType;
    if (memcpy_s(&parameters.addr, sizeof(BtAddr), param->addr, sizeof(BtAddr)) != EOK) {
        HILOGE("[HFP AG]%{public}s(): memcpy_s fail", __FUNCTION__);
        return;
    }
    if (HfpAgProfileEventSender::GetInstance().GetDispatcher() == nullptr) {
        HILOGI("GetDispatcher() return nullptr");
        return;
    }
    HfpAgProfileEventSender::GetInstance().GetDispatcher()->PostTask(
        std::bind(&HfpAgAudioConnection::ProcessOnConnectRequest, parameters));
}

void HfpAgAudioConnection::ProcessOnConnectRequest(HfpScoConnectionRequestParam parameters)
{
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    std::string address = HfpAddrToStr(parameters.addr);

    auto dev = GetDeviceByAddr(address);
    if (dev == audioDevices_.end()) {
        HfpAgAudioConnection::AudioDevice audioDev;
        audioDev.role = AudioRole::ACCEPTOR;
        audioDev.addr = address;
        audioDev.linkType = parameters.linkType;
        audioDevices_.push_back(audioDev);
        // push_back may reallocate the vector, the iterator has to be taken
        // again, the old one does not point to the new device anymore.
        dev = GetDeviceByAddr(address);
        HILOGI("Create Audio device for %{public}s", GetEncryptAddr(address).c_str());
    } else {
        dev->linkType = parameters.linkType;
        HILOGI("Audio device %{public}s already in device list",
            GetEncryptAddr(address).c_str());
    }
    HfpAgProfileEventSender::GetInstance().ScoConnectRequest(
        dev->addr, HFP_AG_AUDIO_CONNECT_REQUEST_EVT, parameters.linkType);
}

void HfpAgAudioConnection::OnConnectCompleted(const BtmScoConnectionCompleteParam *param, void *context)
{
    HfpScoConnectionCompleteParam parameters;
    parameters.status = param->status;
    parameters.connectionHandle = param->connectionHandle;
    if (memcpy_s(&parameters.addr, sizeof(BtAddr), param->addr, sizeof(BtAddr)) != EOK) {
        HILOGE("[HFP AG]%{public}s(): memcpy_s fail", __FUNCTION__);
        return;
    }
    if (HfpAgProfileEventSender::GetInstance().GetDispatcher() == nullptr) {
        HILOGI("GetDispatcher() return nullptr");
        return;
    }
    HfpAgProfileEventSender::GetInstance().GetDispatcher()->PostTask(
        std::bind(&HfpAgAudioConnection::ProcessOnConnectCompleted, parameters));
}

void HfpAgAudioConnection::ProcessOnConnectCompletedFail(
    std::vector<HfpAgAudioConnection::AudioDevice>::iterator dev, const std::string &address)
{
    dev->lastConnectResult = ConnectResult::FAIL;
    if (dev->role == AudioRole::INITIATOR) {
        switch (dev->lastParam) {
            case ScoParamSet::MSBC_ESCO_T2:
                HILOGI("MSBC ESCO T2 failed, Retry MSBC ESCO.");
                HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev->addr,
                    HFP_AG_RETRY_CONNECT_AUDIO_EVT);
                break;
            case ScoParamSet::MSBC_ESCO_T1:
                HILOGI("MSBC ESCO T1 failed, try CVSD ESCO.");
                HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev->addr, HFP_AG_SETUP_CODEC_CVSD);
                break;
            case ScoParamSet::CVSD_ESCO_S4:
                HILOGI("CVSD ESCO S4 failed, Retry CVSD ESCO");
                HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev->addr,
                    HFP_AG_RETRY_CONNECT_AUDIO_EVT);
                break;
            case ScoParamSet::CVSD_ESCO_S1:
                HILOGI("CVSD ESCO S1 failed, try CVSD SCO");
                HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev->addr,
                    HFP_AG_RETRY_CONNECT_AUDIO_EVT);
                break;
            case ScoParamSet::CVSD_SCO:
                HILOGI("CVSD SCO failed, report fail event to service");
                HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev->addr,
                    HFP_AG_AUDIO_CONNECT_FAILED_EVT);
                break;
            default:
                HILOGI("Invalidaddress: %{public}s, lastParam: %{public}hhu",
                    GetEncryptAddr(address).c_str(), static_cast<uint8_t>(dev->lastParam));
            }
    } else {
        // As acceptor, report connect failed event to service directly.
        HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev->addr, HFP_AG_AUDIO_CONNECT_FAILED_EVT);
        HILOGI("Accept SCO from address: %{public}s failed", GetEncryptAddr(address).c_str());
    }
}

void HfpAgAudioConnection::ProcessOnConnectCompleted(HfpScoConnectionCompleteParam parameters)
{
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    std::string address = HfpAddrToStr(parameters.addr);
    HILOGI("HfpAgAudioConnection::ProcessOnConnectCompleted address:%{public}s, handle:%{public}d, status:%{public}d",
        GetEncryptAddr(address).c_str(), parameters.connectionHandle, parameters.status);
    auto dev = GetDeviceByAddr(address);
    if (dev != audioDevices_.end()) {
        // The address of the device is kept as it was registered, the address
        // of the callback only differs in the case of the hex digits.
        dev->handle = parameters.connectionHandle;
        if (!parameters.status) {
            HILOGI("SCO connect successfully!");
            dev->lastConnectResult = ConnectResult::SUCCESS;
            HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev->addr, HFP_AG_AUDIO_CONNECTED_EVT);
        } else {
            // The setup can be refused with Command Disallowed because the
            // bearer is already up: the running link is adopted, otherwise
            // every further attempt is refused as well and the link can
            // neither be used nor be released.
            uint16_t connectedHandle = 0;
            BtAddr btAddr = ConvertToBtAddr(address);
            if (BTM_GetConnectedScoHandle(&btAddr, &connectedHandle)) {
                HILOGI("SCO setup of %{public}s failed with %{public}d, bearer already up, handle:%{public}d",
                    GetEncryptAddr(address).c_str(), parameters.status, connectedHandle);
                dev->handle = connectedHandle;
                dev->lastConnectResult = ConnectResult::SUCCESS;
                HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(dev->addr, HFP_AG_AUDIO_CONNECTED_EVT);
            } else {
                ProcessOnConnectCompletedFail(dev, address);
            }
        }
    } else {
        HILOGW("%{public}s: Invalid audio device", GetEncryptAddr(address).c_str());
        // The per device state can not handle the failure, but the framework
        // has to be told anyway: otherwise it keeps the state machine in
        // AudioConnecting until the connection timeout expires, and every call
        // control of that period is dropped.
        HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(address, HFP_AG_AUDIO_CONNECT_FAILED_EVT);
    }
}

void HfpAgAudioConnection::OnDisconnectCompleted(const BtmScoDisconnectionCompleteParam *param, void *context)
{
    HfpScoDisconnectionCompleteParam parameters;
    parameters.connectionHandle = param->connectionHandle;
    parameters.reason = param->reason;
    parameters.status = param->status;
    if (HfpAgProfileEventSender::GetInstance().GetDispatcher() == nullptr) {
        HILOGI("GetDispatcher() return nullptr");
        return;
    }
    HfpAgProfileEventSender::GetInstance().GetDispatcher()->PostTask(
        std::bind(&HfpAgAudioConnection::ProcessOnDisconnectCompleted, parameters));
}

void HfpAgAudioConnection::ProcessOnDisconnectCompleted(HfpScoDisconnectionCompleteParam parameters)
{
    std::lock_guard<std::recursive_mutex> lock(audioDevicesMutex_);
    auto it = GetDeviceByHandle(parameters.connectionHandle);
    if (it != audioDevices_.end()) {
        if (!parameters.status) {
            HILOGI("Disconnect SCO from address: %{public}s successfully.", GetEncryptAddr(it->addr).c_str());
            HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(it->addr, HFP_AG_AUDIO_DISCONNECTED_EVT);
            audioDevices_.erase(it);
        } else {
            HILOGI("Disconnect SCO from address: %{public}s failed.", GetEncryptAddr(it->addr).c_str());
            HfpAgProfileEventSender::GetInstance().UpdateScoConnectState(
                it->addr, HFP_AG_AUDIO_DISCONNECT_FAILED_EVT);
        }
    } else {
        HILOGI("Invalid audio device");
    }
}

void HfpAgAudioConnection::OnConnectionChanged(const BtmScoConnectionChangedParam *param, void *context)
{
    HILOGI(" connectionHandle: %{public}hu", param->connectionHandle);
}

void HfpAgAudioConnection::OnWriteVoiceSettingCompleted(uint8_t status, void *context)
{
    HILOGI(" status: %{public}hhu", status);
}
}  // namespace bluetooth
}  // namespace OHOS

