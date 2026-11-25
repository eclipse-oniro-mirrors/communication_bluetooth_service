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

#ifndef LOG_TAG
#define LOG_TAG "avrcp_tg_service"
#endif

#include "avrcp_tg_service.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <utility>

#include "btif/profiles/avrcp/avrcp.h"
#include "avrcp_ct_service.h"
#include "avrcp_tg_bip.h"
#include "avrcp_tg_packet.h"
#include "avrcp_tg_sdp.h"
#include "log.h"
#include "log_util.h"
#include "securec.h"

namespace bluetooth {
namespace avrcp {
namespace tg {
using OHOS::bluetooth::GetEncryptAddr;
namespace {
constexpr uint8_t INVALID_CONN_ID = 0xFF;

constexpr uint64_t TRACK_UID_FNV_OFFSET_BASIS = 0xcbf29ce484222325ULL;
constexpr uint64_t TRACK_UID_FNV_PRIME = 0x100000001b3ULL;
constexpr char TRACK_UID_SEED_SEPARATOR = '\x1f';

constexpr uint8_t ABSOLUTE_VOLUME_MAX = 0x7F;

constexpr int SHIFT_8 = 8;
constexpr size_t UID_LEN = 8;
constexpr size_t UINT32_LEN = 4;
constexpr size_t PLAY_ITEM_PARAM_LEN = 11;
constexpr size_t BROWSE_PLAYER_ID_LEN = 2;
constexpr size_t GET_FOLDER_ITEMS_PARAM_LEN = 9;
constexpr size_t GET_FOLDER_ITEMS_START_OFFSET = 1;
constexpr size_t GET_FOLDER_ITEMS_END_OFFSET = GET_FOLDER_ITEMS_START_OFFSET + UINT32_LEN;
constexpr size_t APP_SETTING_PAIR_LEN = 2;
constexpr size_t BROWSE_ADDR_TEXT_LEN = 17;
constexpr size_t BROWSE_ADDR_OCTET_TEXT_SIZE = 2;
constexpr size_t BROWSE_ADDR_OCTET_TEXT_LEN = 3;
constexpr size_t BROWSE_ADDR_TEXT_SIZE = 16;
constexpr uint8_t AVRCP_ATTR_DEFAULT_IMAGE = 0x08;
constexpr uint8_t PASS_THROUGH_STATE_RELEASED = 0x01;
constexpr char TG_PLAYER_NAME[] = "Bluetooth Audio";
constexpr uint32_t TG_PLAYER_COUNT = 1;
constexpr uint8_t REPEAT_MODE_MIN = 0x01;
constexpr uint8_t REPEAT_MODE_MAX = 0x04;
constexpr uint8_t SHUFFLE_MODE_MIN = 0x01;
constexpr uint8_t SHUFFLE_MODE_MAX = 0x03;
constexpr uint8_t EQ_MODE_MIN = 0x01;
constexpr uint8_t EQ_MODE_MAX = 0x02;

std::vector<uint8_t> StatusParams(Status status)
{
    return {static_cast<uint8_t>(status)};
}

bool AvrcpAddrMatch(const RawAddress &stored, const RawAddress &query)
{
    return stored == query || AvrcpToReadableAddr(stored) == query;
}

uint32_t ReadBE32(const std::vector<uint8_t> &in, size_t offset)
{
    uint32_t value = 0;
    for (size_t i = 0; i < UINT32_LEN; ++i) {
        value = (value << SHIFT_8) | in[offset + i];
    }
    return value;
}

}  // namespace

AvrcpTgService &AvrcpTgService::GetInstance()
{
    static AvrcpTgService instance;
    return instance;
}

void AvrcpTgService::Post(Task task)
{
    AvrcpChannel::GetInstance().PostTask(std::move(task));
}

void AvrcpTgService::Init(MediaInterface *mediaInterface, VolumeInterface *volumeInterface)
{
    HILOGI("mediaInterface: %{public}p, volumeInterface: %{public}p", mediaInterface, volumeInterface);
    AvrcpChannel::GetInstance().SetHandler(this);
    AvrcpChannel::GetInstance().Start();
    Post([this, mediaInterface, volumeInterface]() {
        media_ = mediaInterface;
        volume_ = volumeInterface;
        if (media_ != nullptr) {
            media_->RegisterUpdateCallback(this);
        }
        HandleEnable();
    });
}

void AvrcpTgService::RegisterBipServer(int psm)
{
    HILOGI("psm: %{public}d", psm);
    Post([this, psm]() {
        if (psm <= 0 || psm > 0xFFFF) {
            HILOGE("invalid bip psm: %{public}d", psm);
            return;
        }
        uint16_t announced = static_cast<uint16_t>(psm);
        if (bipPsm_ == announced) {
            return;
        }
        if (bipPsm_ != 0) {
            HILOGW("bip already registered on psm 0x%{public}04X, keep it (announced 0x%{public}04X)",
                bipPsm_, announced);
            return;
        }
        if (!enabled_) {
            return;
        }
        if (!BipStartupRegister(announced, media_)) {
            HILOGE("bip l2cap registration on psm 0x%{public}04X failed, sdp record not updated", announced);
            return;
        }
        if (RegisterTgSdpRecord(DEFAULT_TG_FEATURES, announced) != BT_SUCCESS) {
            HILOGE("re-register tg sdp record with bip psm 0x%{public}04X failed, roll back bip l2cap", announced);
            BipShutdownUnregister();
            return;
        }
        bipPsm_ = announced;
        HILOGI("bip psm advertised: 0x%{public}04X", announced);
    });
}

void AvrcpTgService::UnregisterBipServer()
{
    HILOGI("enter");
    Post([this]() {
        BipShutdownUnregister();
        bipPsm_ = 0;
        if (!enabled_) {
            return;
        }
        if (RegisterTgSdpRecord(DEFAULT_TG_FEATURES, 0) != BT_SUCCESS) {
            HILOGE("re-register tg sdp record without bip psm failed");
        }
    });
}

bool AvrcpTgService::ConnectDevice(const RawAddress &bdaddr)
{
    HILOGI("addr: %{public}s", GetEncryptAddr(bdaddr.ToString()).c_str());
    Post([this, bdaddr]() {
        if (!enabled_) {
            HILOGE("service not enabled");
            return;
        }
        Device *existing = FindDeviceByAddr(bdaddr);
        if (existing != nullptr) {
            if (existing->state != DEV_DISCONNECTING) {
                HILOGW("device already connecting/connected");
                return;
            }
            HILOGI("device is disconnecting, drop stale record and reconnect");
            if (volume_ != nullptr) {
                volume_->DeviceDisconnected(existing->addr);
            }
            avrcp::ct::AvrcpCtService::GetInstance().HandleConnectionEvent(existing->addr, false, existing->connId);
            devices_.erase(existing->connId);
        }
        auto dev = std::make_unique<Device>();
        dev->addr = bdaddr;
        dev->state = DEV_CONNECTING;
        uint8_t connId = AvrcpChannel::invalidConnId;
        if (!AvrcpChannel::GetInstance().ConnectRequest(bdaddr, connId)) {
            HILOGE("AVCT connect request failed");
            return;
        }
        dev->connId = connId;
        devices_[connId] = std::move(dev);
    });
    return true;
}

bool AvrcpTgService::DisconnectDevice(const RawAddress &bdaddr)
{
    HILOGI("addr: %{public}s", GetEncryptAddr(bdaddr.ToString()).c_str());
    Post([this, bdaddr]() {
        for (auto &entry : devices_) {
            if (AvrcpAddrMatch(entry.second->addr, bdaddr)) {
                entry.second->state = DEV_DISCONNECTING;
                AvrcpChannel::GetInstance().DisconnectRequest(entry.first);
                return;
            }
        }
        HILOGW("device not found");
    });
    return true;
}

void AvrcpTgService::SetBipClientStatus(const RawAddress &bdaddr, bool connected)
{
    Post([this, bdaddr, connected]() {
        Device *dev = FindDeviceByAddr(bdaddr);
        if (dev == nullptr) {
            HILOGW("bip client status for unknown device: %{public}s", GetEncryptAddr(bdaddr.ToString()).c_str());
            return;
        }
        dev->hasBipClient = connected;
        HILOGI("addr: %{public}s, connected: %{public}d", GetEncryptAddr(bdaddr.ToString()).c_str(), connected);
    });
}

bool AvrcpTgService::Cleanup()
{
    HILOGI("enter");
    Post([this]() { HandleDisable(); });
    return true;
}

void AvrcpTgService::SetVolumeFallback(VolumeFallback fallback)
{
    Post([this, fallback]() { volumeFallback_ = fallback; });
}

bool AvrcpTgService::HandleEnable()
{
    if (enabled_) {
        HILOGW("already enabled");
        return true;
    }
    if (RegisterServiceSecurity() != BT_SUCCESS) {
        HILOGE("register service security failed");
    }
    uint16_t bipPsm = BIP_L2CAP_PSM;
    if (!BipStartupRegister(bipPsm, media_)) {
        HILOGE("bip server registration failed, psm: 0x%{public}04X", bipPsm);
        bipPsm = 0;
    }
    if (RegisterTgSdpRecord(DEFAULT_TG_FEATURES, bipPsm) != BT_SUCCESS) {
        HILOGE("register tg sdp record failed, roll back and keep the service disabled");
        UnregisterTgSdpRecord();
        BipShutdownUnregister();
        UnregisterServiceSecurity();
        enabled_ = false;
        bipPsm_ = 0;
        return false;
    }
    AvrcpChannel::GetInstance().SetHandler(this);
    AvrcpChannel::GetInstance().Enable(TG_CONTROL_MTU, TG_BROWSE_MTU);
    enabled_ = true;
    bipPsm_ = bipPsm;
    HILOGI("AVRCP TG enabled, bip psm: 0x%{public}04X", bipPsm_);
    return true;
}

void AvrcpTgService::HandleDisable()
{
    if (!enabled_) {
        return;
    }
    enabled_ = false;
    if (volume_ != nullptr) {
        for (const auto &entry : devices_) {
            volume_->DeviceDisconnected(entry.second->addr);
        }
    }
    devices_.clear();
    AvrcpChannel::GetInstance().Disable();
    UnregisterTgSdpRecord();
    UnregisterServiceSecurity();
    if (media_ != nullptr) {
        media_->UnregisterUpdateCallback(this);
        media_ = nullptr;
    }
    volume_ = nullptr;
    BipShutdownUnregister();
    bipPsm_ = 0;
    HILOGI("AVRCP TG disabled");
}

void AvrcpTgService::RegisterVolumeCallback(const RawAddress &addr)
{
    if (volume_ == nullptr) {
        return;
    }
    volume_->DeviceConnected(addr, [this](const RawAddress &changedAddr, int8_t changedVolume) {
        HILOGI("[AvrcpTg] abs volume init/update: %{public}d, addr: %{public}s",
            changedVolume, GetEncryptAddr(changedAddr.ToString()).c_str());
        Post([this, changedAddr, changedVolume]() {
            NotifyVolumeChangedToAddr(changedAddr, changedVolume);
        });
    });
}

void AvrcpTgService::HandleConnectInd(uint8_t connId, const RawAddress &addr)
{
    HILOGI("connect ind, connId: %{public}d, addr: %{public}s", connId, GetEncryptAddr(addr.ToString()).c_str());
    if (devices_.find(connId) == devices_.end()) {
        auto dev = std::make_unique<Device>();
        dev->addr = addr;
        dev->connId = connId;
        dev->state = DEV_CONNECTED;
        devices_[connId] = std::move(dev);
        SyncDeviceMediaState(connId, addr);
    }
    avrcp::ct::AvrcpCtService::GetInstance().HandleConnectionEvent(addr, true, connId);
    RegisterVolumeCallback(addr);
}

void AvrcpTgService::HandleConnectCfm(uint8_t connId, uint16_t result, const RawAddress &addr)
{
    HILOGI("connect cfm, connId: %{public}d, result: %{public}d, addr: %{public}s", connId, result,
        GetEncryptAddr(addr.ToString()).c_str());
    Device *dev = FindDeviceByConnId(connId);
    if (dev == nullptr) {
        return;
    }
    if (result != AVCT_SUCCESS) {
        HILOGW("connect cfm failed, connId: %{public}d, result: %{public}d", connId, result);
        devices_.erase(connId);
        return;
    }
    dev->state = DEV_CONNECTED;
    SyncDeviceMediaState(connId, dev->addr);
    RegisterVolumeCallback(dev->addr);
    avrcp::ct::AvrcpCtService::GetInstance().HandleConnectionEvent(dev->addr, true, connId);
}

void AvrcpTgService::HandleDisconnectEvt(uint8_t connId, uint8_t event, const RawAddress &addr)
{
    HILOGI("disconnect evt: %{public}d, connId: %{public}d, addr: %{public}s", event, connId,
        GetEncryptAddr(addr.ToString()).c_str());
    Device *dev = FindDeviceByConnId(connId);
    if (dev == nullptr) {
        return;
    }
    if (volume_ != nullptr) {
        volume_->DeviceDisconnected(dev->addr);
    }
    avrcp::ct::AvrcpCtService::GetInstance().HandleConnectionEvent(dev->addr, false, connId);
    devices_.erase(connId);
}

void AvrcpTgService::HandleBrowseConnectEvt(uint8_t connId, uint8_t event, bool connected)
{
    HILOGI("browse %{public}s evt: %{public}d, connId: %{public}d", connected ? "connect" : "disconnect", event,
        connId);
    Device *dev = FindDeviceByConnId(connId);
    if (dev == nullptr) {
        return;
    }
    dev->browseConnected = connected;
    avrcp::ct::AvrcpCtService::GetInstance().HandleBrowseChannelEvent(dev->addr, connected);
}

void AvrcpTgService::OnAvctChannelEvent(uint8_t connId, uint8_t event, uint16_t result,
    const RawAddress &addr)
{
    switch (event) {
        case AVCT_CONNECT_IND_EVT:
            HandleConnectInd(connId, addr);
            break;
        case AVCT_CONNECT_CFM_EVT:
            HandleConnectCfm(connId, result, addr);
            break;
        case AVCT_DISCONNECT_IND_EVT:
        case AVCT_DISCONNECT_CFM_EVT:
            HandleDisconnectEvt(connId, event, addr);
            break;
        case AVCT_BR_CONNECT_CFM_EVT:
            HandleBrowseConnectEvt(connId, event, result == AVCT_SUCCESS);
            break;
        case AVCT_BR_CONNECT_IND_EVT:
            HandleBrowseConnectEvt(connId, event, true);
            break;
        case AVCT_BR_DISCONNECT_IND_EVT:
        case AVCT_BR_DISCONNECT_CFM_EVT:
            HandleBrowseConnectEvt(connId, event, false);
            break;
        default:
            HILOGI("unhandled channel event: %{public}d, connId: %{public}d", event, connId);
            break;
    }
}

void AvrcpTgService::OnAvctMessage(uint8_t connId, uint8_t label, uint8_t cr, uint8_t chType,
    const std::vector<uint8_t> &payload)
{
    Device *dev = FindDeviceByConnId(connId);
    if (dev == nullptr) {
        HILOGW("message for unknown connId: %{public}d", connId);
        return;
    }
    if (cr != AVCT_COMMAND) {
        avrcp::ct::AvrcpCtService::GetInstance().HandleResponseFrame(dev->addr, label, chType, payload);
        return;
    }
    if (chType == AVCT_DATA_BR) {
        HandleBrowseCommand(*dev, label, payload);
    } else {
        HandleControlCommand(*dev, label, payload);
    }
}

AvrcpTgService::Device *AvrcpTgService::FindDeviceByConnId(uint8_t connId)
{
    auto it = devices_.find(connId);
    return (it != devices_.end()) ? it->second.get() : nullptr;
}

AvrcpTgService::Device *AvrcpTgService::FindDeviceByAddr(const RawAddress &addr)
{
    for (auto &entry : devices_) {
        if (AvrcpAddrMatch(entry.second->addr, addr)) {
            return entry.second.get();
        }
    }
    return nullptr;
}

void AvrcpTgService::PostTask(std::function<void()> task)
{
    Post(std::move(task));
}

uint8_t AvrcpTgService::GetConnIdByAddr(const RawAddress &addr) const
{
    for (const auto &entry : devices_) {
        if (AvrcpAddrMatch(entry.second->addr, addr) && entry.second->state == DEV_CONNECTED) {
            return entry.first;
        }
    }
    return INVALID_CONN_ID;
}

void AvrcpTgService::NotifyVolumeChangedToAddr(const RawAddress &addr, int8_t volume)
{
    Device *dev = FindDeviceByAddr(addr);
    if (dev == nullptr) {
        return;
    }
    uint8_t level = static_cast<uint8_t>(volume);
    if (level > 0x7F) {
        level = 0x7F;
    }
    dev->cachedVolume = level;
    NotifyDevice(*dev, static_cast<uint8_t>(Event::VOLUME_CHANGED), MakeNotifyValue(*dev));
}

void AvrcpTgService::HandleControlCommand(Device &dev, uint8_t label, const std::vector<uint8_t> &payload)
{
    uint8_t opcode = 0;
    VendorCommand vendor;
    uint8_t passOpId = 0;
    uint8_t passOpState = 0;
    if (!Frame::ParseControlCommand(payload, opcode, vendor, passOpId, passOpState)) {
        HILOGE("malformed AV/C command, label: %{public}d", label);
        return;
    }
    switch (opcode) {
        case static_cast<uint8_t>(Opcode::PASS_THROUGH):
            HandlePassThrough(dev, label, passOpId, passOpState);
            break;
        case static_cast<uint8_t>(Opcode::UNIT_INFO):
            HandleUnitInfo(dev, label);
            break;
        case static_cast<uint8_t>(Opcode::SUBUNIT_INFO):
            HandleSubUnitInfo(dev, label);
            break;
        case static_cast<uint8_t>(Opcode::VENDOR):
            HandleVendorCommand(dev, label, vendor);
            break;
        default:
            HILOGW("unsupported opcode: 0x%{public}02x", opcode);
            SendControl(dev, label, Frame::MakePassThroughResponse(RSP_NOT_IMPLEMENTED, 0, 0));
            break;
    }
}

void AvrcpTgService::HandlePassThrough(Device &dev, uint8_t label, uint8_t opId, uint8_t opState)
{
    HILOGI("pass through, opId: 0x%{public}02x, opState: %{public}d, addr: %{public}s", opId, opState,
        GetEncryptAddr(dev.addr.ToString()).c_str());
    if (media_ == nullptr) {
        SendControl(dev, label, Frame::MakePassThroughResponse(RSP_REJECTED, opId, opState));
        return;
    }
    SendControl(dev, label, Frame::MakePassThroughResponse(RSP_ACCEPTED, opId, opState));
    media_->SendKeyEvent(opId, (opState == PASS_THROUGH_STATE_RELEASED) ? KeyState::RELEASED : KeyState::PUSHED);
}

void AvrcpTgService::HandleUnitInfo(Device &dev, uint8_t label)
{
    SendControl(dev, label, Frame::MakeUnitInfoResponse());
}

void AvrcpTgService::HandleSubUnitInfo(Device &dev, uint8_t label)
{
    SendControl(dev, label, Frame::MakeSubUnitInfoResponse());
}

void AvrcpTgService::HandleUnsupportedVendorPdu(Device &dev, uint8_t label, const VendorCommand &cmd)
{
    if (cmd.pduId == PDU_REQUEST_CONTINUING_RESPONSE || cmd.pduId == PDU_ABORT_CONTINUING_RESPONSE) {
        SendVendor(dev, label, RSP_ACCEPTED, cmd.pduId, {});
        return;
    }
    HILOGW("unsupported vendor pdu: 0x%{public}02x", cmd.pduId);
    SendVendor(dev, label, RSP_NOT_IMPLEMENTED, cmd.pduId, {});
}

void AvrcpTgService::HandleVendorCommand(Device &dev, uint8_t label, const VendorCommand &cmd)
{
    HILOGI("vendor pdu: 0x%{public}02x, paramLen: %{public}zu, addr: %{public}s", cmd.pduId, cmd.params.size(),
        GetEncryptAddr(dev.addr.ToString()).c_str());
    switch (cmd.pduId) {
        case PDU_GET_CAPABILITIES:
            HandleGetCapabilities(dev, label, cmd);
            break;
        case PDU_GET_ELEMENT_ATTRIBUTES:
            HandleGetElementAttributes(dev, label, cmd);
            break;
        case PDU_GET_PLAY_STATUS:
            HandleGetPlayStatus(dev, label);
            break;
        case PDU_REGISTER_NOTIFICATION:
            HandleRegisterNotification(dev, label, cmd);
            break;
        case PDU_SET_ABSOLUTE_VOLUME:
            HandleSetAbsoluteVolume(dev, label, cmd);
            break;
        case PDU_SET_ADDRESSED_PLAYER:
            HandleSetAddressedPlayer(dev, label, cmd);
            break;
        case PDU_PLAY_ITEM:
            HandlePlayItem(dev, label, cmd, false);
            break;
        case PDU_ADD_TO_NOW_PLAYING:
            HandlePlayItem(dev, label, cmd, true);
            break;
        case PDU_LIST_PLAYER_APP_ATTRIBUTES:
            HandleListPlayerAppAttributes(dev, label);
            break;
        case PDU_LIST_PLAYER_APP_VALUES:
            HandleListPlayerAppValues(dev, label, cmd);
            break;
        case PDU_GET_CURRENT_PLAYER_APP_VALUE:
            HandleGetCurrentPlayerAppValue(dev, label);
            break;
        case PDU_SET_PLAYER_APP_VALUE:
            HandleSetPlayerAppValue(dev, label, cmd);
            break;
        case PDU_REQUEST_CONTINUING_RESPONSE:
        case PDU_ABORT_CONTINUING_RESPONSE:
        default:
            HandleUnsupportedVendorPdu(dev, label, cmd);
            break;
    }
}

void AvrcpTgService::HandleGetCapabilities(Device &dev, uint8_t label, const VendorCommand &cmd)
{
    if (cmd.params.size() < 1) {
        SendVendor(dev, label, RSP_REJECTED, PDU_GET_CAPABILITIES, StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    std::vector<uint8_t> params;
    if (cmd.params[0] == static_cast<uint8_t>(Capability::COMPANY_ID)) {
        params = Frame::BuildGetCapabilitiesParams(true, {});
    } else if (cmd.params[0] == static_cast<uint8_t>(Capability::EVENTS_SUPPORTED)) {
        std::vector<uint8_t> events = {
            static_cast<uint8_t>(Event::PLAYBACK_STATUS_CHANGED),
            static_cast<uint8_t>(Event::TRACK_CHANGED),
            static_cast<uint8_t>(Event::PLAYBACK_POS_CHANGED),
            static_cast<uint8_t>(Event::PLAYER_APPLICATION_SETTING_CHANGED),
            static_cast<uint8_t>(Event::NOW_PLAYING_CONTENT_CHANGED),
            static_cast<uint8_t>(Event::AVAILABLE_PLAYERS_CHANGED),
            static_cast<uint8_t>(Event::ADDRESSED_PLAYER_CHANGED),
            static_cast<uint8_t>(Event::UIDS_CHANGED),
            static_cast<uint8_t>(Event::VOLUME_CHANGED),
        };
        params = Frame::BuildGetCapabilitiesParams(false, events);
    } else {
        SendVendor(dev, label, RSP_REJECTED, PDU_GET_CAPABILITIES, StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    SendVendor(dev, label, RSP_STABLE, PDU_GET_CAPABILITIES, params);
}

void AvrcpTgService::HandleGetElementAttributesResult(uint8_t connId, const RawAddress &addr, uint8_t label,
    const SongInfo &info, const std::vector<uint32_t> &requestedAttrs)
{
    Device *target = FindDeviceByConnId(connId);
    if (target == nullptr || !AvrcpAddrMatch(target->addr, addr)) {
        return;
    }
    std::set<AttributeEntry> attrs = NormalizeAttributes(info, *target);
    if (!requestedAttrs.empty()) {
        for (auto it = attrs.begin(); it != attrs.end();) {
            const uint32_t attrId = static_cast<uint32_t>(it->attribute());
            if (std::find(requestedAttrs.begin(), requestedAttrs.end(), attrId) == requestedAttrs.end()) {
                it = attrs.erase(it);
            } else {
                ++it;
            }
        }
    }
    const bool hasImage = (attrs.find(AttributeEntry(static_cast<Attribute>(AVRCP_ATTR_DEFAULT_IMAGE)))
        != attrs.end());
    HILOGI("[AvrcpTg] element attrs: count(%{public}zu) image(%{public}d) addr: %{public}s",
        attrs.size(), static_cast<int>(hasImage), GetEncryptAddr(target->addr.ToString()).c_str());
    SendVendor(*target, label, RSP_STABLE, PDU_GET_ELEMENT_ATTRIBUTES,
        Frame::BuildAttributesParams(attrs));
}

void AvrcpTgService::HandleGetElementAttributes(Device &dev, uint8_t label, const VendorCommand &cmd)
{
    if (media_ == nullptr) {
        SendVendor(dev, label, RSP_REJECTED, PDU_GET_ELEMENT_ATTRIBUTES, StatusParams(Status::INTERNAL_ERROR));
        return;
    }
    std::vector<uint32_t> requestedAttrs;
    if (!cmd.params.empty()) {
        const uint8_t attrCount = cmd.params[0];
        const size_t expectedLen = 1 + static_cast<size_t>(attrCount) * UINT32_LEN;
        if (cmd.params.size() < expectedLen) {
            SendVendor(dev, label, RSP_REJECTED, PDU_GET_ELEMENT_ATTRIBUTES,
                StatusParams(Status::INVALID_PARAMETER));
            return;
        }
        requestedAttrs.reserve(attrCount);
        for (size_t i = 0; i < attrCount; ++i) {
            const size_t offset = 1 + i * UINT32_LEN;
            uint32_t attrId = 0;
            for (size_t j = 0; j < UINT32_LEN; ++j) {
                attrId = (attrId << SHIFT_8) | cmd.params[offset + j];
            }
            requestedAttrs.push_back(attrId);
        }
    }
    uint8_t connId = dev.connId;
    const RawAddress addr = dev.addr;
    media_->GetSongInfo([this, connId, addr, label, requestedAttrs](SongInfo info) {
        Post([this, connId, addr, label, info, requestedAttrs]() {
            HandleGetElementAttributesResult(connId, addr, label, info, requestedAttrs);
        });
    });
}

void AvrcpTgService::HandleGetPlayStatus(Device &dev, uint8_t label)
{
    if (media_ == nullptr) {
        SendVendor(dev, label, RSP_REJECTED, PDU_GET_PLAY_STATUS, StatusParams(Status::INTERNAL_ERROR));
        return;
    }
    uint8_t connId = dev.connId;
    const RawAddress addr = dev.addr;
    media_->GetPlayStatus([this, connId, addr, label](PlayStatus status) {
        Post([this, connId, addr, label, status]() {
            Device *target = FindDeviceByConnId(connId);
            if (target == nullptr || !AvrcpAddrMatch(target->addr, addr)) {
                return;
            }
            target->duration = status.duration;
            target->position = status.position;
            target->playState = static_cast<uint8_t>(status.state);
            SendVendor(*target, label, RSP_STABLE, PDU_GET_PLAY_STATUS,
                Frame::BuildPlayStatusParams(status.duration, status.position,
                    static_cast<uint8_t>(status.state)));
        });
    });
}

void AvrcpTgService::HandleRegisterNotification(Device &dev, uint8_t label, const VendorCommand &cmd)
{
    if (cmd.params.size() < 1) {
        SendVendor(dev, label, RSP_REJECTED, PDU_REGISTER_NOTIFICATION,
            StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    uint8_t eventId = cmd.params[0];
    switch (eventId) {
        case static_cast<uint8_t>(Event::PLAYBACK_STATUS_CHANGED):
        case static_cast<uint8_t>(Event::TRACK_CHANGED):
        case static_cast<uint8_t>(Event::PLAYBACK_POS_CHANGED):
        case static_cast<uint8_t>(Event::PLAYER_APPLICATION_SETTING_CHANGED):
        case static_cast<uint8_t>(Event::NOW_PLAYING_CONTENT_CHANGED):
        case static_cast<uint8_t>(Event::AVAILABLE_PLAYERS_CHANGED):
        case static_cast<uint8_t>(Event::ADDRESSED_PLAYER_CHANGED):
        case static_cast<uint8_t>(Event::UIDS_CHANGED):
        case static_cast<uint8_t>(Event::VOLUME_CHANGED):
            break;
        default:
            SendVendor(dev, label, RSP_REJECTED, PDU_REGISTER_NOTIFICATION,
                StatusParams(Status::INVALID_PARAMETER));
            return;
    }
    HILOGI("register notification eventId: %{public}d, label: %{public}u, addr: %{public}s", eventId, label,
        GetEncryptAddr(dev.addr.ToString()).c_str());
    dev.notifications[eventId] = label;
    SendVendor(dev, label, RSP_INTERIM, PDU_REGISTER_NOTIFICATION,
        Frame::BuildNotifyParams(eventId, MakeNotifyValue(dev)));
}

void AvrcpTgService::HandleSetAbsoluteVolume(Device &dev, uint8_t label, const VendorCommand &cmd)
{
    if (cmd.params.size() < 1 || cmd.params[0] > ABSOLUTE_VOLUME_MAX) {
        HILOGW("[AvrcpTg] set absolute volume out of range: size(%{public}zu) value(%{public}d) addr: %{public}s",
            cmd.params.size(), cmd.params.empty() ? -1 : static_cast<int>(cmd.params[0]),
            GetEncryptAddr(dev.addr.ToString()).c_str());
        SendVendor(dev, label, RSP_REJECTED, PDU_SET_ABSOLUTE_VOLUME, StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    uint8_t volume = cmd.params[0];
    HILOGI("set absolute volume: %{public}d, addr: %{public}s", volume, GetEncryptAddr(dev.addr.ToString()).c_str());
    dev.cachedVolume = volume;
    SendVendor(dev, label, RSP_ACCEPTED, PDU_SET_ABSOLUTE_VOLUME,
        Frame::BuildSetAbsoluteVolumeParams(dev.cachedVolume));
    if (volume_ != nullptr) {
        volume_->setVolumeOfDevice(static_cast<int8_t>(dev.cachedVolume), dev.addr);
        return;
    }
    HILOGI("no volume interface, fallback to sink software gain hook");
    if (volumeFallback_) {
        volumeFallback_(dev.cachedVolume);
    }
}

void AvrcpTgService::HandleSetAddressedPlayer(Device &dev, uint8_t label, const VendorCommand &cmd)
{
    if (cmd.params.size() < BROWSE_PLAYER_ID_LEN) {
        SendVendor(dev, label, RSP_REJECTED, PDU_SET_ADDRESSED_PLAYER, StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    const uint16_t playerId = static_cast<uint16_t>((cmd.params[0] << SHIFT_8) | cmd.params[1]);
    if (playerId != TG_PLAYER_ID) {
        SendVendor(dev, label, RSP_REJECTED, PDU_SET_ADDRESSED_PLAYER, StatusParams(Status::INVALID_PLAYER_ID));
        return;
    }
    SendVendor(dev, label, RSP_ACCEPTED, PDU_SET_ADDRESSED_PLAYER, {});
}

void AvrcpTgService::HandlePlayItem(Device &dev, uint8_t label, const VendorCommand &cmd, bool toNowPlaying)
{
    if (cmd.params.size() < PLAY_ITEM_PARAM_LEN || media_ == nullptr) {
        SendVendor(dev, label, RSP_REJECTED, cmd.pduId, StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    uint8_t scope = cmd.params[0];
    uint64_t uid = 0;
    for (size_t i = 0; i < UID_LEN; ++i) {
        uid = (uid << SHIFT_8) | cmd.params[1 + i];
    }
    bool nowPlaying = toNowPlaying || (scope == static_cast<uint8_t>(Scope::NOW_PLAYING));
    std::string mediaId = ResolveBrowseMediaId(dev, uid);
    if (mediaId.empty()) {
        mediaId = FormatBrowseAddress(uid);
        HILOGW("unknown browse uid 0x%{public}016" PRIx64 ", use hex address", uid);
    }
    media_->PlayItem(TG_PLAYER_ID, nowPlaying, mediaId);
    SendVendor(dev, label, RSP_ACCEPTED, cmd.pduId, {});
}

void AvrcpTgService::HandleListPlayerAppAttributes(Device &dev, uint8_t label)
{
    SendVendor(dev, label, RSP_STABLE, PDU_LIST_PLAYER_APP_ATTRIBUTES,
        Frame::BuildPlayerSettingsList(settingAttrs_));
}

void AvrcpTgService::HandleListPlayerAppValues(Device &dev, uint8_t label, const VendorCommand &cmd)
{
    if (cmd.params.size() < 1) {
        SendVendor(dev, label, RSP_REJECTED, PDU_LIST_PLAYER_APP_VALUES,
            StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    std::vector<uint8_t> values;
    switch (cmd.params[0]) {
        case static_cast<uint8_t>(PlayerAttribute::EQUALIZER):
            values = {0x01, 0x02};
            break;
        case static_cast<uint8_t>(PlayerAttribute::REPEAT):
            values = {0x01, 0x02, 0x03, 0x04};
            break;
        case static_cast<uint8_t>(PlayerAttribute::SHUFFLE):
            values = {0x01, 0x02, 0x03};
            break;
        case static_cast<uint8_t>(PlayerAttribute::SCAN):
            values = {0x01, 0x02};
            break;
        default:
            SendVendor(dev, label, RSP_REJECTED, PDU_LIST_PLAYER_APP_VALUES,
                StatusParams(Status::INVALID_PARAMETER));
            return;
    }
    SendVendor(dev, label, RSP_STABLE, PDU_LIST_PLAYER_APP_VALUES, Frame::BuildPlayerSettingsList(values));
}

void AvrcpTgService::HandleGetCurrentPlayerAppValue(Device &dev, uint8_t label)
{
    if (media_ == nullptr) {
        SendVendor(dev, label, RSP_REJECTED, PDU_GET_CURRENT_PLAYER_APP_VALUE,
            StatusParams(Status::INTERNAL_ERROR));
        return;
    }
    uint8_t connId = dev.connId;
    const RawAddress addr = dev.addr;
    media_->AppSettingsSupport([this, connId, addr, label](uint8_t shuffleMode, uint8_t repeatMode) {
        Post([this, connId, addr, label, shuffleMode, repeatMode]() {
            Device *target = FindDeviceByConnId(connId);
            if (target == nullptr || !AvrcpAddrMatch(target->addr, addr)) {
                return;
            }
            uint8_t eqValue = target->settingValues.empty() ? 0x01 : target->settingValues[0];
            target->settingValues = {
                eqValue,
                repeatMode,
                shuffleMode
            };
            SendVendor(*target, label, RSP_STABLE, PDU_GET_CURRENT_PLAYER_APP_VALUE,
                Frame::BuildPlayerSettingsCurrent(settingAttrs_, target->settingValues));
        });
    });
}

bool AvrcpTgService::ParsePlayerAppSettings(Device &dev, uint8_t label, const VendorCommand &cmd, bool &hasRepeat,
    bool &hasShuffle, bool &hasEq, uint8_t &repeatMode, uint8_t &shuffleMode, uint8_t &eqMode)
{
    for (size_t i = 0; i + 1 < cmd.params.size(); i += APP_SETTING_PAIR_LEN) {
        const uint8_t attr = cmd.params[i];
        const uint8_t value = cmd.params[i + 1];
        if (attr == static_cast<uint8_t>(PlayerAttribute::REPEAT)) {
            if (value < REPEAT_MODE_MIN || value > REPEAT_MODE_MAX) {
                HILOGW("invalid repeat mode value: 0x%{public}02x", value);
                SendVendor(dev, label, RSP_REJECTED, PDU_SET_PLAYER_APP_VALUE,
                    StatusParams(Status::INVALID_PARAMETER));
                return false;
            }
            repeatMode = value;
            hasRepeat = true;
        } else if (attr == static_cast<uint8_t>(PlayerAttribute::SHUFFLE)) {
            if (value < SHUFFLE_MODE_MIN || value > SHUFFLE_MODE_MAX) {
                HILOGW("invalid shuffle mode value: 0x%{public}02x", value);
                SendVendor(dev, label, RSP_REJECTED, PDU_SET_PLAYER_APP_VALUE,
                    StatusParams(Status::INVALID_PARAMETER));
                return false;
            }
            shuffleMode = value;
            hasShuffle = true;
        } else if (attr == static_cast<uint8_t>(PlayerAttribute::EQUALIZER)) {
            if (value < EQ_MODE_MIN || value > EQ_MODE_MAX) {
                HILOGW("invalid equalizer mode value: 0x%{public}02x", value);
                SendVendor(dev, label, RSP_REJECTED, PDU_SET_PLAYER_APP_VALUE,
                    StatusParams(Status::INVALID_PARAMETER));
                return false;
            }
            eqMode = value;
            hasEq = true;
        } else {
            HILOGW("unsupported player app attribute: 0x%{public}02x", attr);
            SendVendor(dev, label, RSP_REJECTED, PDU_SET_PLAYER_APP_VALUE,
                StatusParams(Status::INVALID_PARAMETER));
            return false;
        }
    }
    return true;
}

void AvrcpTgService::HandleSetPlayerAppValueResult(uint8_t connId, const RawAddress &addr, uint8_t label,
    bool hasRepeat, bool hasShuffle, uint8_t repeatMode, uint8_t shuffleMode, uint8_t curShuffle,
    uint8_t curRepeat)
{
    Device *target = FindDeviceByConnId(connId);
    if (target == nullptr || !AvrcpAddrMatch(target->addr, addr)) {
        return;
    }
    if (media_ == nullptr) {
        SendVendor(*target, label, RSP_REJECTED, PDU_SET_PLAYER_APP_VALUE,
            StatusParams(Status::INTERNAL_ERROR));
        return;
    }
    const uint8_t finalRepeat = hasRepeat ? repeatMode : curRepeat;
    const uint8_t finalShuffle = hasShuffle ? shuffleMode : curShuffle;
    media_->SetAppSettingsMode(finalShuffle, finalRepeat);
    SendVendor(*target, label, RSP_ACCEPTED, PDU_SET_PLAYER_APP_VALUE, {});
}

void AvrcpTgService::HandleSetPlayerAppValue(Device &dev, uint8_t label, const VendorCommand &cmd)
{
    if (cmd.params.size() < APP_SETTING_PAIR_LEN || cmd.params.size() % APP_SETTING_PAIR_LEN != 0 ||
        media_ == nullptr) {
        SendVendor(dev, label, RSP_REJECTED, PDU_SET_PLAYER_APP_VALUE, StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    bool hasRepeat = false;
    bool hasShuffle = false;
    bool hasEq = false;
    uint8_t repeatMode = 0x01;
    uint8_t shuffleMode = 0x01;
    uint8_t eqMode = EQ_MODE_MIN;
    if (!ParsePlayerAppSettings(dev, label, cmd, hasRepeat, hasShuffle, hasEq, repeatMode, shuffleMode, eqMode)) {
        return;
    }
    if (hasEq) {
        SendPlayerSettingsChanged({PlayerAttribute::EQUALIZER}, {eqMode});
    }
    if (hasRepeat && hasShuffle) {
        media_->SetAppSettingsMode(shuffleMode, repeatMode);
        SendVendor(dev, label, RSP_ACCEPTED, PDU_SET_PLAYER_APP_VALUE, {});
        return;
    }
    if (!hasRepeat && !hasShuffle) {
        SendVendor(dev, label, RSP_ACCEPTED, PDU_SET_PLAYER_APP_VALUE, {});
        return;
    }
    uint8_t connId = dev.connId;
    const RawAddress addr = dev.addr;
    media_->AppSettingsSupport([this, connId, addr, label, hasRepeat, hasShuffle, repeatMode, shuffleMode](
        uint8_t curShuffle, uint8_t curRepeat) {
        Post([this, connId, addr, label, hasRepeat, hasShuffle, repeatMode, shuffleMode, curShuffle, curRepeat]() {
            HandleSetPlayerAppValueResult(connId, addr, label, hasRepeat, hasShuffle, repeatMode, shuffleMode,
                curShuffle, curRepeat);
        });
    });
}

void AvrcpTgService::HandleBrowseCommand(Device &dev, uint8_t label, const std::vector<uint8_t> &payload)
{
    BrowseCommand cmd;
    if (!Frame::ParseBrowseCommand(payload, cmd)) {
        if (!payload.empty()) {
            HILOGE("malformed browse command, pduId: 0x%{public}02x, label: %{public}d", payload[0], label);
            SendBrowsePdu(dev, label, PDU_GENERAL_REJECT, StatusParams(Status::INVALID_PARAMETER));
        } else {
            HILOGE("empty browse command, label: %{public}d", label);
        }
        return;
    }
    HILOGI("browse pdu: 0x%{public}02x, paramLen: %{public}zu, addr: %{public}s", cmd.pduId, cmd.params.size(),
        GetEncryptAddr(dev.addr.ToString()).c_str());
    switch (cmd.pduId) {
        case PDU_SET_BROWSED_PLAYER:
            HandleSetBrowsedPlayer(dev, label, cmd);
            break;
        case PDU_GET_FOLDER_ITEMS:
            HandleGetFolderItems(dev, label, cmd, false);
            break;
        case PDU_GET_TOTAL_NUMBER_OF_ITEMS:
            HandleGetFolderItems(dev, label, cmd, true);
            break;
        case PDU_CHANGE_PATH:
            HandleChangePath(dev, label);
            break;
        case PDU_GET_ITEM_ATTRIBUTES:
            HandleGetItemAttributes(dev, label);
            break;
        default:
            SendBrowsePdu(dev, label, PDU_GENERAL_REJECT, {static_cast<uint8_t>(Status::INVALID_COMMAND)});
            break;
    }
}

void AvrcpTgService::HandleSetBrowsedPlayer(Device &dev, uint8_t label, const BrowseCommand &cmd)
{
    if (cmd.params.size() < BROWSE_PLAYER_ID_LEN || media_ == nullptr) {
        SendBrowsePdu(dev, label, PDU_SET_BROWSED_PLAYER, StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    uint16_t playerId = static_cast<uint16_t>((cmd.params[0] << SHIFT_8) | cmd.params[1]);
    uint8_t connId = dev.connId;
    const RawAddress addr = dev.addr;
    media_->SetBrowsedPlayer(playerId, [this, connId, addr, label](bool success, std::string rootId,
        uint32_t numItems) {
        Post([this, connId, addr, label, success, rootId, numItems]() {
            Device *target = FindDeviceByConnId(connId);
            if (target == nullptr || !AvrcpAddrMatch(target->addr, addr)) {
                return;
            }
            if (!success) {
                SendBrowsePdu(*target, label, PDU_SET_BROWSED_PLAYER,
                    {static_cast<uint8_t>(Status::NO_AVAILABLE_PLAYERS)});
                return;
            }
            SendBrowsePdu(*target, label, PDU_SET_BROWSED_PLAYER,
                Frame::BuildSetBrowsedPlayerParams(target->uidCounter, numItems, rootId));
        });
    });
}

std::vector<uint8_t> AvrcpTgService::BuildFolderItemsBytes(Device &dev, const std::vector<ListItem> &items)
{
    std::vector<uint8_t> bytes;
    for (const auto &item : items) {
        if (item.type == ListItem::FOLDER) {
            uint64_t uid = AllocateBrowseUid(dev, item.folder.media_id);
            auto folder = Frame::BuildFolderItem(uid, 0x01, item.folder.is_playable, item.folder.name);
            bytes.insert(bytes.end(), folder.begin(), folder.end());
        } else {
            uint64_t uid = AllocateBrowseUid(dev, item.song.media_id);
            auto song = Frame::BuildMediaElementItem(uid, item.song.media_id, item.song.attributes);
            bytes.insert(bytes.end(), song.begin(), song.end());
        }
    }
    return bytes;
}

void AvrcpTgService::HandleGetFolderItemsResult(uint8_t connId, const RawAddress &addr, uint8_t label,
    const BrowseCommand &cmd, bool totalOnly, uint32_t startItem, uint64_t itemCount, bool invalidRange,
    const std::vector<ListItem> &items)
{
    Device *target = FindDeviceByConnId(connId);
    if (target == nullptr || !AvrcpAddrMatch(target->addr, addr)) {
        return;
    }
    if (totalOnly) {
        SendBrowsePdu(*target, label, cmd.pduId,
            Frame::BuildTotalNumberOfItemsParams(target->uidCounter, static_cast<uint32_t>(items.size())));
        return;
    }
    if (invalidRange || startItem >= items.size()) {
        SendBrowsePdu(*target, label, cmd.pduId, StatusParams(Status::RANGE_OUT_OF_BOUNDS));
        return;
    }
    std::vector<ListItem> page;
    if (itemCount > 0) {
        const size_t begin = static_cast<size_t>(startItem);
        const size_t remain = items.size() - begin;
        const size_t count = static_cast<size_t>(std::min<uint64_t>(itemCount, remain));
        page.assign(items.begin() + begin, items.begin() + begin + count);
    }
    SendBrowsePdu(*target, label, cmd.pduId,
        Frame::BuildGetFolderItemsParams(target->uidCounter, BuildFolderItemsBytes(*target, page)));
}

void AvrcpTgService::HandleGetFolderItems(Device &dev, uint8_t label, const BrowseCommand &cmd, bool totalOnly)
{
    if (cmd.params.size() < GET_FOLDER_ITEMS_PARAM_LEN || media_ == nullptr) {
        SendBrowsePdu(dev, label, cmd.pduId, StatusParams(Status::INVALID_PARAMETER));
        return;
    }
    uint8_t scope = cmd.params[0];
    const uint32_t startItem = ReadBE32(cmd.params, GET_FOLDER_ITEMS_START_OFFSET);
    const uint32_t endItem = ReadBE32(cmd.params, GET_FOLDER_ITEMS_END_OFFSET);
    uint64_t itemCount = 0;
    const bool invalidRange = (endItem < startItem);
    if (!invalidRange) {
        itemCount = static_cast<uint64_t>(endItem) - startItem + 1;
    }
    if (scope > static_cast<uint8_t>(Scope::NOW_PLAYING)) {
        SendBrowsePdu(dev, label, cmd.pduId, StatusParams(Status::INVALID_SCOPE));
        return;
    }
    if (scope == static_cast<uint8_t>(Scope::MEDIA_PLAYER_LIST)) {
        if (invalidRange || (!totalOnly && startItem > 0)) {
            SendBrowsePdu(dev, label, cmd.pduId, StatusParams(Status::RANGE_OUT_OF_BOUNDS));
            return;
        }
        if (totalOnly) {
            SendBrowsePdu(dev, label, cmd.pduId,
                Frame::BuildTotalNumberOfItemsParams(dev.uidCounter, TG_PLAYER_COUNT));
        } else {
            std::vector<uint8_t> items = Frame::BuildMediaPlayerItem(TG_PLAYER_ID, TG_PLAYER_NAME, true);
            SendBrowsePdu(dev, label, cmd.pduId,
                Frame::BuildGetFolderItemsParams(dev.uidCounter, items));
        }
        return;
    }
    std::string mediaId = (scope == static_cast<uint8_t>(Scope::NOW_PLAYING)) ? "NowPlaying" : "0";
    uint8_t connId = dev.connId;
    const RawAddress addr = dev.addr;
    media_->GetFolderItems(TG_PLAYER_ID, mediaId,
        [this, connId, addr, label, cmd, totalOnly, startItem, itemCount, invalidRange](std::vector<ListItem> items) {
            Post([this, connId, addr, label, cmd, totalOnly, startItem, itemCount, invalidRange, items]() {
                HandleGetFolderItemsResult(connId, addr, label, cmd, totalOnly, startItem, itemCount,
                    invalidRange, items);
            });
        });
}

void AvrcpTgService::HandleChangePath(Device &dev, uint8_t label)
{
    /* TG exposes a flat media library with no folder hierarchy, so ChangePath is
     * answered as NOT_A_DIRECTORY instead of pretending to change folders. */
    SendBrowsePdu(dev, label, PDU_CHANGE_PATH, {static_cast<uint8_t>(Status::NOT_A_DIRECTORY)});
}

void AvrcpTgService::HandleGetItemAttributes(Device &dev, uint8_t label)
{
    /* Per-item attribute queries are not backed by the media interface; reply an
     * empty attribute list (count 0) so the CT falls back to GetElementAttributes. */
    SendBrowsePdu(dev, label, PDU_GET_ITEM_ATTRIBUTES, {0x00});
}

uint64_t AvrcpTgService::AllocateBrowseUid(Device &dev, const std::string &mediaId)
{
    if (!mediaId.empty()) {
        auto it = dev.browseUids.find(mediaId);
        if (it != dev.browseUids.end()) {
            return it->second;
        }
    }
    uint64_t uid = ++dev.browseUidCounter;
    if (uid == 0) {
        uid = ++dev.browseUidCounter;
    }
    dev.browseMediaIds[uid] = mediaId;
    if (!mediaId.empty()) {
        dev.browseUids[mediaId] = uid;
    }
    while (dev.browseMediaIds.size() > BROWSE_UID_MAP_MAX) {
        auto oldest = dev.browseMediaIds.begin();
        if (!oldest->second.empty()) {
            dev.browseUids.erase(oldest->second);
        }
        dev.browseMediaIds.erase(oldest);
    }
    return uid;
}

std::string AvrcpTgService::ResolveBrowseMediaId(const Device &dev, uint64_t uid) const
{
    auto it = dev.browseMediaIds.find(uid);
    return (it != dev.browseMediaIds.end()) ? it->second : std::string();
}

std::string AvrcpTgService::FormatBrowseAddress(uint64_t uid)
{
    char addr[BROWSE_ADDR_TEXT_LEN] = {0};
    for (size_t i = 0; i < UID_LEN; ++i) {
        const size_t shift = (UID_LEN - 1 - i) * SHIFT_8;
        unsigned byte = static_cast<unsigned>((uid >> shift) & 0xFFU);
        char *dest = addr + (i * BROWSE_ADDR_OCTET_TEXT_SIZE);
        if (snprintf_s(dest, BROWSE_ADDR_OCTET_TEXT_LEN, BROWSE_ADDR_OCTET_TEXT_LEN - 1, "%02X", byte) < 0) {
            HILOGE("format browse address failed");
            return std::string();
        }
    }
    return std::string(addr, BROWSE_ADDR_TEXT_SIZE);
}

void AvrcpTgService::SendControl(Device &dev, uint8_t label, Packet *pkt)
{
    if (pkt == nullptr) {
        return;
    }
    AVCT_SendMsgReq(dev.connId, label, AVCT_RESPONSE, pkt);
    PacketFree(pkt);
}

void AvrcpTgService::SendBrowse(Device &dev, uint8_t label, Packet *pkt)
{
    if (pkt == nullptr) {
        return;
    }
    AVCT_BrSendMsgReq(dev.connId, label, AVCT_RESPONSE, pkt);
    PacketFree(pkt);
}

void AvrcpTgService::SendVendor(Device &dev, uint8_t label, uint8_t code, uint8_t pduId,
    const std::vector<uint8_t> &params)
{
    SendControl(dev, label, Frame::MakeVendorResponse(code, pduId, params));
}

void AvrcpTgService::SendBrowsePdu(Device &dev, uint8_t label, uint8_t pduId, const std::vector<uint8_t> &params)
{
    SendBrowse(dev, label, Frame::MakeBrowseResponse(pduId, params));
}

void AvrcpTgService::HandleQueueUpdate()
{
    for (auto &entry : devices_) {
        Device &dev = *entry.second;
        dev.uidCounter = (dev.uidCounter >= UID_COUNTER_MAX) ? UID_COUNTER_MIN : (dev.uidCounter + 1);
    }
    NotifyAllDevices(Event::NOW_PLAYING_CONTENT_CHANGED);
    NotifyAllDevices(Event::UIDS_CHANGED);
}

void AvrcpTgService::HandleTrackChangedUpdate(bool playState)
{
    if (media_ == nullptr) {
        NotifyTrackChanged();
        if (playState) {
            RefreshPlayStatus();
        }
        return;
    }
    media_->GetSongInfo([this, playState](SongInfo info) {
        Post([this, info, playState]() {
            UpdateTrackUidFromSongInfo(info);
            NotifyTrackChanged();
            if (playState) {
                RefreshPlayStatus();
            }
        });
    });
}

void AvrcpTgService::SendMediaUpdate(bool trackChanged, bool playState, bool queue)
{
    Post([this, trackChanged, playState, queue]() {
        HILOGI("SendMediaUpdate: trackChanged=%{public}d playState=%{public}d queue=%{public}d devices=%{public}zu",
            trackChanged, playState, queue, devices_.size());
        if (queue) {
            HandleQueueUpdate();
        }
        if (trackChanged) {
            HandleTrackChangedUpdate(playState);
            return;
        }
        if (playState) {
            RefreshPlayStatus();
        }
    });
}

void AvrcpTgService::NotifyAllDevices(Event event)
{
    for (auto &entry : devices_) {
        Device &dev = *entry.second;
        if (dev.state != DEV_CONNECTED) {
            continue;
        }
        if (dev.notifications.count(static_cast<uint8_t>(event)) == 0) {
            continue;
        }
        NotifyDevice(dev, static_cast<uint8_t>(event), MakeNotifyValue(dev));
    }
}

void AvrcpTgService::NotifyTrackChanged()
{
    for (auto &entry : devices_) {
        Device &dev = *entry.second;
        if (dev.state != DEV_CONNECTED) {
            HILOGI("NotifyTrackChanged skip: connId %{public}d state %{public}d (not connected)", dev.connId,
                dev.state);
            continue;
        }
        if (dev.notifications.count(static_cast<uint8_t>(Event::TRACK_CHANGED)) > 0) {
            NotifyDevice(dev, static_cast<uint8_t>(Event::TRACK_CHANGED), MakeNotifyValue(dev));
        } else if (dev.notifications.count(static_cast<uint8_t>(Event::PLAYBACK_STATUS_CHANGED)) > 0) {
            NotifyDevice(dev, static_cast<uint8_t>(Event::PLAYBACK_STATUS_CHANGED), MakeNotifyValue(dev));
        }
    }
}

uint64_t AvrcpTgService::MakeTrackUid(const std::string &mediaId)
{
    if (mediaId.empty()) {
        return 0;
    }
    uint64_t hash = TRACK_UID_FNV_OFFSET_BASIS;
    for (unsigned char ch : mediaId) {
        hash ^= static_cast<uint64_t>(ch);
        hash *= TRACK_UID_FNV_PRIME;
    }
    return hash;
}

void AvrcpTgService::ApplyTrackInfoToDevice(Device &dev, const SongInfo &info)
{
    uint64_t uid = MakeTrackUid(info.media_id);
    if (uid == 0) {
        std::string seed;
        for (const auto &attr : info.attributes) {
            if (attr.attribute() == Attribute::TITLE || attr.attribute() == Attribute::ARTIST_NAME ||
                attr.attribute() == Attribute::ALBUM_NAME) {
                seed += attr.value();
                seed.push_back(TRACK_UID_SEED_SEPARATOR);
            }
        }
        uid = MakeTrackUid(seed);
    }
    dev.trackUid = uid;
    bool hasImage = false;
    for (const auto &attr : info.attributes) {
        if (attr.attribute() == static_cast<Attribute>(AVRCP_ATTR_DEFAULT_IMAGE) && !attr.value().empty()) {
            dev.imageHandle = attr.value();
            hasImage = true;
        }
    }
    if (!hasImage) {
        dev.imageHandle = DEFAULT_IMAGE_HANDLE;
    }
    HILOGI("media sync: connId=%{public}u uid=0x%{public}016" PRIx64 ", imageHandle=%{public}s", dev.connId,
        dev.trackUid, dev.imageHandle.c_str());
}

void AvrcpTgService::UpdateTrackUidFromSongInfo(const SongInfo &info)
{
    for (auto &entry : devices_) {
        ApplyTrackInfoToDevice(*entry.second, info);
    }
}

void AvrcpTgService::SyncDeviceMediaState(uint8_t connId, const RawAddress &addr)
{
    if (media_ == nullptr) {
        return;
    }
    media_->GetPlayStatus([this, connId, addr](PlayStatus status) {
        Post([this, connId, addr, status]() {
            Device *target = FindDeviceByConnId(connId);
            if (target == nullptr || !AvrcpAddrMatch(target->addr, addr)) {
                return;
            }
            target->duration = status.duration;
            target->position = status.position;
            target->playState = static_cast<uint8_t>(status.state);
        });
    });
    media_->GetSongInfo([this, connId, addr](SongInfo info) {
        Post([this, connId, addr, info]() {
            Device *target = FindDeviceByConnId(connId);
            if (target == nullptr || !AvrcpAddrMatch(target->addr, addr)) {
                return;
            }
            ApplyTrackInfoToDevice(*target, info);
        });
    });
    media_->AppSettingsSupport([this, connId, addr](uint8_t shuffleMode, uint8_t repeatMode) {
        Post([this, connId, addr, shuffleMode, repeatMode]() {
            Device *target = FindDeviceByConnId(connId);
            if (target == nullptr || !AvrcpAddrMatch(target->addr, addr)) {
                return;
            }
            uint8_t eqValue = target->settingValues.empty() ? 0x01 : target->settingValues[0];
            target->settingValues = {
                eqValue,
                repeatMode,
                shuffleMode
            };
        });
    });
}

void AvrcpTgService::RefreshPlayStatus()
{
    if (media_ == nullptr) {
        NotifyAllDevices(Event::PLAYBACK_STATUS_CHANGED);
        return;
    }
    media_->GetPlayStatus([this](PlayStatus status) {
        Post([this, status]() {
            for (auto &entry : devices_) {
                Device &dev = *entry.second;
                dev.duration = status.duration;
                dev.position = status.position;
                dev.playState = static_cast<uint8_t>(status.state);
            }
            NotifyAllDevices(Event::PLAYBACK_STATUS_CHANGED);
        });
    });
}

std::set<AttributeEntry> AvrcpTgService::NormalizeAttributes(const SongInfo &info, const Device &dev) const
{
    const Attribute imageAttr = static_cast<Attribute>(AVRCP_ATTR_DEFAULT_IMAGE);
    std::set<AttributeEntry> attrs = info.attributes;
    auto it = attrs.find(AttributeEntry(imageAttr));
    if (it == attrs.end()) {
        attrs.insert(AttributeEntry(imageAttr, dev.imageHandle));
        return attrs;
    }
    if (it->value().empty()) {
        attrs.erase(it);
        attrs.insert(AttributeEntry(imageAttr, dev.imageHandle));
    }
    return attrs;
}

void AvrcpTgService::SendFolderUpdate(bool availablePlayers, bool addressedPlayers, bool uidsChanged)
{
    Post([this, availablePlayers, addressedPlayers, uidsChanged]() {
        for (auto &entry : devices_) {
            Device &dev = *entry.second;
            if (dev.state != DEV_CONNECTED) {
                continue;
            }
            NotifyValue value = MakeNotifyValue(dev);
            if (availablePlayers &&
                dev.notifications.count(static_cast<uint8_t>(Event::AVAILABLE_PLAYERS_CHANGED)) > 0) {
                NotifyDevice(dev, static_cast<uint8_t>(Event::AVAILABLE_PLAYERS_CHANGED), value);
            }
            if (addressedPlayers &&
                dev.notifications.count(static_cast<uint8_t>(Event::ADDRESSED_PLAYER_CHANGED)) > 0) {
                NotifyDevice(dev, static_cast<uint8_t>(Event::ADDRESSED_PLAYER_CHANGED), value);
            }
            if (uidsChanged && dev.notifications.count(static_cast<uint8_t>(Event::UIDS_CHANGED)) > 0) {
                NotifyDevice(dev, static_cast<uint8_t>(Event::UIDS_CHANGED), value);
            }
        }
    });
}

bool AvrcpTgService::ApplyPlayerSettings(Device &dev,
    const std::vector<PlayerAttribute> &attributes, const std::vector<uint8_t> &values)
{
    for (size_t i = 0; i < attributes.size(); ++i) {
        const uint8_t attrId = static_cast<uint8_t>(attributes[i]);
        auto slot = std::find(settingAttrs_.begin(), settingAttrs_.end(), attrId);
        if (slot == settingAttrs_.end()) {
            continue;
        }
        const size_t idx = static_cast<size_t>(slot - settingAttrs_.begin());
        if (idx < dev.settingValues.size()) {
            dev.settingValues[idx] = values[i];
        }
    }
    if (dev.notifications.count(static_cast<uint8_t>(Event::PLAYER_APPLICATION_SETTING_CHANGED)) == 0) {
        return false;
    }
    NotifyDevice(dev, static_cast<uint8_t>(Event::PLAYER_APPLICATION_SETTING_CHANGED), MakeNotifyValue(dev));
    return true;
}

void AvrcpTgService::SendPlayerSettingsChanged(std::vector<PlayerAttribute> attributes, std::vector<uint8_t> values)
{
    if (attributes.size() != values.size()) {
        HILOGW("SendPlayerSettingsChanged: size mismatch attrs=%{public}zu values=%{public}zu, drop",
            attributes.size(), values.size());
        return;
    }

    Post([this, attributes, values]() {
        std::vector<uint8_t> attrIds;
        attrIds.reserve(attributes.size());
        for (const auto &attr : attributes) {
            attrIds.push_back(static_cast<uint8_t>(attr));
        }

        size_t notified = 0;
        for (auto &entry : devices_) {
            Device &dev = *entry.second;
            if (dev.state != DEV_CONNECTED) {
                continue;
            }
            if (ApplyPlayerSettings(dev, attributes, values)) {
                notified++;
            }
        }
        HILOGI("SendPlayerSettingsChanged: attrs=%{public}zu notified=%{public}zu devices=%{public}zu",
            attrIds.size(), notified, devices_.size());
    });
}

void AvrcpTgService::SendActiveDeviceChanged(const RawAddress &address)
{
    /* Single-player TG: refresh cached media state when the active device changes. */
    Post([this, address]() {
        Device *dev = FindDeviceByAddr(address);
        if (dev != nullptr && dev->state == DEV_CONNECTED) {
            SyncDeviceMediaState(dev->connId, dev->addr);
        }
    });
}

NotifyValue AvrcpTgService::MakeNotifyValue(const Device &dev) const
{
    NotifyValue value;
    value.playState = dev.playState;
    value.uid = dev.trackUid;
    value.position = dev.position;
    value.volume = dev.cachedVolume;
    value.playerId = TG_PLAYER_ID;
    value.uidCounter = dev.uidCounter;
    value.settings = settingAttrs_;
    value.settingValues = dev.settingValues;
    return value;
}

void AvrcpTgService::NotifyDevice(Device &dev, uint8_t eventId, const NotifyValue &value)
{
    auto it = dev.notifications.find(eventId);
    if (it == dev.notifications.end()) {
        return;
    }
    uint8_t label = it->second;
    SendVendor(dev, label, RSP_CHANGED, PDU_REGISTER_NOTIFICATION, Frame::BuildNotifyParams(eventId, value));
    dev.notifications.erase(it);
}

}  // namespace tg
}  // namespace avrcp
}  // namespace bluetooth
