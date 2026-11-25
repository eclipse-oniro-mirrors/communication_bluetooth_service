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
#define LOG_TAG "avrcp_ct_service"
#endif

#include "avrcp_ct_service.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <utility>

#include "avctp.h"
#include "btif/profiles/avrcp/avrcp.h"
#include "avrcp_channel.h"
#include "avrcp_tg_packet.h"
#include "log.h"
#include "log_util.h"
#include "packet.h"
#include "securec.h"

namespace bluetooth {
namespace avrcp {
namespace ct {
using OHOS::bluetooth::GetEncryptAddr;
using tg::PDU_ADD_TO_NOW_PLAYING;
using tg::PDU_GET_ELEMENT_ATTRIBUTES;
using tg::PDU_GET_PLAY_STATUS;
using tg::PDU_PLAY_ITEM;
using tg::PDU_REGISTER_NOTIFICATION;
using tg::PDU_SET_ABSOLUTE_VOLUME;
using tg::PDU_SET_ADDRESSED_PLAYER;
using tg::PDU_SET_PLAYER_APP_VALUE;
using tg::PDU_GET_CAPABILITIES;
using tg::PDU_SET_BROWSED_PLAYER;
using tg::PDU_GET_FOLDER_ITEMS;
using tg::PDU_CHANGE_PATH;
using tg::PDU_GET_ITEM_ATTRIBUTES;
using tg::PDU_GET_TOTAL_NUMBER_OF_ITEMS;

namespace {
constexpr uint8_t RSP_NOT_IMPLEMENTED = 0x8;
constexpr uint8_t RSP_ACCEPTED = 0x9;
constexpr uint8_t RSP_REJECTED = 0xA;
constexpr uint8_t RSP_STABLE = 0xC;
constexpr uint8_t RSP_CHANGED = 0xD;
constexpr uint8_t RSP_INTERIM = 0xF;

constexpr uint8_t AVC_CTYPE_CONTROL = 0x00;
constexpr uint8_t AVC_OPCODE_PASS_THROUGH = 0x7C;
constexpr uint8_t AVC_OPCODE_VENDOR = 0x00;
constexpr uint8_t AVC_SUBUNIT_ADDR = 0x48;
constexpr uint8_t PASS_STATE_RELEASE_MASK = 0x80;

constexpr uint8_t INVALID_LABEL = 0xFF;
constexpr uint8_t INVALID_CONN_ID = 0xFF;

constexpr size_t UINT16_LEN = 2;
constexpr size_t UINT32_LEN = 4;
constexpr int SHIFT_8 = 8;
constexpr int SHIFT_16 = 16;
constexpr int SHIFT_24 = 24;
constexpr uint8_t LABEL_POOL_SIZE = 16;
constexpr int64_t PENDING_TIMEOUT_MS = 5000;
constexpr size_t UID_LEN = BTRC_UID_SIZE;

constexpr size_t VENDOR_FRAME_FIXED_LEN = 10;
constexpr size_t VENDOR_PDU_ID_OFFSET = 6;
constexpr size_t VENDOR_PARAM_LEN_OFFSET = 8;
constexpr size_t BROWSE_FRAME_FIXED_LEN = 4;
constexpr size_t BROWSE_PARAM_LEN_OFFSET = 2;
constexpr size_t AVC_FRAME_MIN_LEN = 3;
constexpr size_t AVC_OPCODE_OFFSET = 2;
constexpr size_t PASS_THROUGH_OPERAND_OFFSET = 3;
constexpr size_t BROWSE_ITEM_LEN_OFFSET = 1;
constexpr size_t BROWSE_NUM_ITEMS_OFFSET = 3;
constexpr size_t METADATA_ATTR_HDR_LEN = 8;
constexpr size_t METADATA_ATTR_STR_LEN_OFFSET = 6;
constexpr size_t PLAY_STATUS_PARAM_LEN = 9;
constexpr size_t CAPABILITIES_PARAM_MIN_LEN = 2;
constexpr size_t CAPABILITIES_EVENT_ID_OFFSET = 2;
constexpr size_t PLAY_POS_PARAM_LEN = 4;
constexpr size_t ADDR_PLAYER_PARAM_LEN = 4;

constexpr uint8_t EVT_PLAY_STATUS_CHANGED = 0x01;
constexpr uint8_t EVT_TRACK_CHANGED = 0x02;
constexpr uint8_t EVT_PLAY_POS_CHANGED = 0x05;
constexpr uint8_t EVT_ADDR_PLAYER_CHANGED = 0x0B;
constexpr uint8_t EVT_VOL_CHANGED = 0x0D;

constexpr uint8_t CAP_EVENTS_SUPPORTED = 0x03;

constexpr uint8_t METADATA_ATTR_COUNT = 8;
constexpr uint32_t METADATA_FIRST_ATTR = 0x01;
constexpr uint32_t METADATA_LAST_ATTR = 0x08;

constexpr uint32_t POS_INTERVAL_SECONDS = 1;

constexpr uint8_t SCOPE_PLAYER_LIST = 0x00;
constexpr uint8_t SCOPE_VFS = 0x01;
constexpr uint8_t SCOPE_NOW_PLAYING = 0x03;

constexpr size_t BROWSE_FOLDER_ITEMS_HDR = 5;
constexpr size_t BROWSE_ITEM_HDR = 3;
constexpr uint8_t BROWSE_MAX_ITEMS = 8;
constexpr uint8_t BROWSE_NUM_ATTR_NONE = 0xFF;
constexpr uint8_t BROWSE_STATUS_OK = 0x04;

class ByteReader final {
public:
    ByteReader(const std::vector<uint8_t> &data, size_t begin, size_t end)
        : data_(data), pos_(begin), end_(std::min(end, data.size())) {}

    bool Read8(uint8_t &value)
    {
        if (pos_ + 1 > end_) {
            return false;
        }
        value = data_[pos_++];
        return true;
    }

    bool Read16(uint16_t &value)
    {
        if (pos_ + UINT16_LEN > end_) {
            return false;
        }
        uint16_t result = 0;
        for (size_t i = 0; i < UINT16_LEN; ++i) {
            result = static_cast<uint16_t>((result << SHIFT_8) | data_[pos_ + i]);
        }
        value = result;
        pos_ += UINT16_LEN;
        return true;
    }

    bool Read32(uint32_t &value)
    {
        if (pos_ + UINT32_LEN > end_) {
            return false;
        }
        uint32_t result = 0;
        for (size_t i = 0; i < UINT32_LEN; ++i) {
            result = (result << SHIFT_8) | data_[pos_ + i];
        }
        value = result;
        pos_ += UINT32_LEN;
        return true;
    }

    bool ReadBytes(uint8_t *out, size_t destMax, size_t len)
    {
        if (out == nullptr || len > destMax || pos_ + len > end_) {
            return false;
        }
        if (memcpy_s(out, destMax, data_.data() + pos_, len) != EOK) {
            return false;
        }
        pos_ += len;
        return true;
    }

    bool Skip(size_t len)
    {
        if (pos_ + len > end_) {
            return false;
        }
        pos_ += len;
        return true;
    }

private:
    const std::vector<uint8_t> &data_;
    size_t pos_ = 0;
    size_t end_ = 0;
};

bool ReadName(ByteReader &reader, uint8_t *dest, size_t destMax, uint16_t nameLen)
{
    const size_t copyLen = std::min<size_t>(nameLen, destMax - 1);
    if (!reader.ReadBytes(dest, destMax, copyLen)) {
        dest[0] = '\0';
        return false;
    }
    dest[copyLen] = '\0';
    return true;
}

bool ParsePlayerItem(ByteReader &reader, btrc_folder_items_t &out)
{
    uint16_t playerId = 0;
    uint8_t majorType = 0;
    uint32_t subType = 0;
    uint8_t playStatus = 0;
    uint16_t charset = 0;
    uint16_t nameLen = 0;
    bool ok = reader.Read16(playerId) && reader.Read8(majorType) && reader.Read32(subType) &&
              reader.Read8(playStatus) &&
              reader.ReadBytes(out.player.features, sizeof(out.player.features), sizeof(out.player.features)) &&
              reader.Read16(charset) && reader.Read16(nameLen);
    if (!ok) {
        return false;
    }
    ok = ReadName(reader, out.player.name, sizeof(out.player.name), nameLen);
    out.player.player_id = playerId;
    out.player.major_type = majorType;
    out.player.sub_type = subType;
    out.player.play_status = playStatus;
    out.player.charset_id = charset;
    return ok;
}

bool ParseFolderItem(ByteReader &reader, btrc_folder_items_t &out)
{
    uint8_t folderType = 0;
    uint8_t playable = 0;
    uint16_t charset = 0;
    uint16_t nameLen = 0;
    bool ok = reader.ReadBytes(out.folder.uid, sizeof(out.folder.uid), sizeof(out.folder.uid)) &&
              reader.Read8(folderType) && reader.Read8(playable) && reader.Read16(charset) && reader.Read16(nameLen);
    if (!ok) {
        return false;
    }
    ok = ReadName(reader, out.folder.name, sizeof(out.folder.name), nameLen);
    out.folder.type = folderType;
    out.folder.playable = playable;
    out.folder.charset_id = charset;
    return ok;
}

bool ParseMediaItem(ByteReader &reader, btrc_folder_items_t &out)
{
    uint8_t mediaType = 0;
    uint16_t charset = 0;
    uint16_t nameLen = 0;
    bool ok = reader.ReadBytes(out.media.uid, sizeof(out.media.uid), sizeof(out.media.uid)) &&
              reader.Read8(mediaType) && reader.Read16(charset) && reader.Read16(nameLen);
    if (!ok) {
        return false;
    }
    ok = ReadName(reader, out.media.name, sizeof(out.media.name), nameLen);
    out.media.type = mediaType;
    out.media.charset_id = charset;
    out.media.num_attrs = 0;
    out.media.p_attrs = nullptr;
    return ok;
}

bool ParseBrowseItem(ByteReader &reader, uint8_t itemType, btrc_folder_items_t &out)
{
    switch (itemType) {
        case BTRC_ITEM_PLAYER:
            return ParsePlayerItem(reader, out);
        case BTRC_ITEM_FOLDER:
            return ParseFolderItem(reader, out);
        case BTRC_ITEM_MEDIA:
            return ParseMediaItem(reader, out);
        default:
            return false;
    }
}
}

AvrcpCtService &AvrcpCtService::GetInstance()
{
    static AvrcpCtService instance;
    return instance;
}

bt_status_t AvrcpCtService::Init(btrc_ctrl_callbacks_t *callbacks)
{
    if (callbacks == nullptr) {
        HILOGE("callbacks is nullptr");
        return BT_STATUS_PARM_INVALID;
    }
    if (initialized_) {
        HILOGW("already initialized");
        return BT_STATUS_SUCCESS;
    }
    btrc_ctrl_callbacks_t cbs = *callbacks;
    AvrcpChannel::GetInstance().Start();
    Post([this, cbs]() { callbacks_ = cbs; });
    initialized_ = true;
    HILOGI("AVRCP CT service initialized");
    return BT_STATUS_SUCCESS;
}

void AvrcpCtService::Cleanup()
{
    if (!initialized_) {
        return;
    }
    Post([this]() {
        pending_.clear();
        notifications_.clear();
        songLengths_.clear();
        browseReady_.clear();
        pendingBrowse_.clear();
        for (uint8_t i = 0; i < LABEL_POOL_SIZE; ++i) {
            labelInUse_[i] = false;
        }
        if (memset_s(&callbacks_, sizeof(callbacks_), 0, sizeof(callbacks_)) != EOK) {
            HILOGE("clear callbacks failed");
        }
    });
    initialized_ = false;
    HILOGI("AVRCP CT service cleaned up");
}

void AvrcpCtService::Post(std::function<void()> task)
{
    AvrcpChannel::GetInstance().PostTask(std::move(task));
}

static std::string NormalizeAddrKey(const RawAddress &addr)
{
    return AvrcpReadableAddrKey(addr);
}

uint8_t AvrcpCtService::GetConnId(const RawAddress &addr)
{
    uint8_t connId = AvrcpChannel::GetInstance().GetConnIdByAddr(addr);
    if (connId == AvrcpChannel::invalidConnId) {
        HILOGE("GetConnId: no live AVCT connection, addr: %{public}s", GetEncryptAddr(addr.ToString()).c_str());
    }
    return connId;
}

uint8_t AvrcpCtService::AllocLabel()
{
    for (uint8_t label = 0; label < LABEL_POOL_SIZE; ++label) {
        if (!labelInUse_[label]) {
            labelInUse_[label] = true;
            return label;
        }
    }
    return INVALID_LABEL;
}

void AvrcpCtService::FreeLabel(uint8_t label)
{
    if (label < LABEL_POOL_SIZE) {
        labelInUse_[label] = false;
    }
}

void AvrcpCtService::SweepExpiredPending()
{
    const int64_t now = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    std::vector<RawAddress> expiredAddrs;
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (now - it->second.timestampMs > PENDING_TIMEOUT_MS) {
            HILOGW("pending label %{public}u expired, recycle", it->first);
            expiredAddrs.push_back(it->second.addr);
            FreeLabel(it->first);
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
    for (const RawAddress &addr : expiredAddrs) {
        DrainPendingBrowseQueue(addr);
    }
}

std::vector<uint8_t> AvrcpCtService::BuildPassThroughFrame(uint8_t keyCode, uint8_t keyState)
{
    return {AVC_CTYPE_CONTROL, AVC_SUBUNIT_ADDR, AVC_OPCODE_PASS_THROUGH,
        static_cast<uint8_t>((keyState & 0x01) ? (keyCode | PASS_STATE_RELEASE_MASK) : keyCode), 0x00};
}

std::vector<uint8_t> AvrcpCtService::BuildVendorFrame(uint8_t ctype, uint8_t pduId,
    const std::vector<uint8_t> &params)
{
    std::vector<uint8_t> frame;
    frame.reserve(VENDOR_FRAME_FIXED_LEN + params.size());
    frame.push_back(ctype);
    frame.push_back(AVC_SUBUNIT_ADDR);
    frame.push_back(AVC_OPCODE_VENDOR);
    frame.push_back(0x00);
    frame.push_back(0x19);
    frame.push_back(0x58);
    frame.push_back(pduId);
    frame.push_back(0x00);
    frame.push_back(static_cast<uint8_t>((params.size() >> SHIFT_8) & 0xFF));
    frame.push_back(static_cast<uint8_t>(params.size() & 0xFF));
    frame.insert(frame.end(), params.begin(), params.end());
    return frame;
}

std::vector<uint8_t> AvrcpCtService::BuildGetElementAttributesParams()
{
    std::vector<uint8_t> params;
    params.push_back(METADATA_ATTR_COUNT);
    for (uint32_t attr = METADATA_FIRST_ATTR; attr <= METADATA_LAST_ATTR; ++attr) {
        params.push_back(static_cast<uint8_t>((attr >> SHIFT_24) & 0xFF));
        params.push_back(static_cast<uint8_t>((attr >> SHIFT_16) & 0xFF));
        params.push_back(static_cast<uint8_t>((attr >> SHIFT_8) & 0xFF));
        params.push_back(static_cast<uint8_t>(attr & 0xFF));
    }
    return params;
}

std::vector<uint8_t> AvrcpCtService::BuildGetCapabilitiesParams(uint8_t capId)
{
    return {capId};
}

std::vector<uint8_t> AvrcpCtService::BuildRegisterNotificationParams(uint8_t eventId)
{
    std::vector<uint8_t> params;
    params.push_back(eventId);
    if (eventId == EVT_PLAY_POS_CHANGED) {
        params.push_back(static_cast<uint8_t>((POS_INTERVAL_SECONDS >> SHIFT_24) & 0xFF));
        params.push_back(static_cast<uint8_t>((POS_INTERVAL_SECONDS >> SHIFT_16) & 0xFF));
        params.push_back(static_cast<uint8_t>((POS_INTERVAL_SECONDS >> SHIFT_8) & 0xFF));
        params.push_back(static_cast<uint8_t>(POS_INTERVAL_SECONDS & 0xFF));
    }
    return params;
}

std::vector<uint8_t> AvrcpCtService::BuildPlayItemParams(uint8_t scope, const uint8_t *uid, uint16_t uidCounter)
{
    std::vector<uint8_t> params;
    params.push_back(scope);
    if (uid != nullptr) {
        params.insert(params.end(), uid, uid + UID_LEN);
    } else {
        params.insert(params.end(), UID_LEN, 0x00);
    }
    params.push_back(static_cast<uint8_t>((uidCounter >> SHIFT_8) & 0xFF));
    params.push_back(static_cast<uint8_t>(uidCounter & 0xFF));
    return params;
}

std::vector<uint8_t> AvrcpCtService::BuildSetPlayerAppSettingParams(uint8_t numAttrib, const uint8_t *attribIds,
    const uint8_t *attribVals)
{
    std::vector<uint8_t> params;
    params.push_back(numAttrib);
    if (attribIds != nullptr) {
        params.insert(params.end(), attribIds, attribIds + numAttrib);
    }
    if (attribVals != nullptr) {
        params.insert(params.end(), attribVals, attribVals + numAttrib);
    }
    return params;
}

bt_status_t AvrcpCtService::SendCommand(const RawAddress &addr, const std::vector<uint8_t> &frame, PendingKind kind,
    uint8_t keyCode, uint8_t keyState)
{
    SweepExpiredPending();
    uint8_t label = AllocLabel();
    if (label == INVALID_LABEL) {
        HILOGE("no free transaction label");
        return BT_STATUS_FAIL;
    }
    uint8_t connId = GetConnId(addr);
    if (connId == INVALID_CONN_ID) {
        FreeLabel(label);
        HILOGE("no AVCT connection to %{public}s", GetEncryptAddr(addr.ToString()).c_str());
        return BT_STATUS_NOT_READY;
    }

    PendingRequest pending;
    pending.addr = addr;
    pending.kind = kind;
    pending.keyCode = keyCode;
    pending.keyState = keyState;
    pending.timestampMs = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    pending_[label] = pending;

    Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(frame.size()));
    if (pkt == nullptr) {
        FreeLabel(label);
        pending_.erase(label);
        HILOGE("PacketMalloc failed");
        return BT_STATUS_NOMEM;
    }
    PacketPayloadWrite(pkt, frame.data(), 0, frame.size());
    uint16_t ret = AVCT_SendMsgReq(connId, label, AVCT_COMMAND, pkt);
    PacketFree(pkt);
    if (ret != AVCT_SUCCESS) {
        FreeLabel(label);
        pending_.erase(label);
        HILOGE("AVCT_SendMsgReq failed: %{public}d", ret);
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::SetAbsoluteVolume(const RawAddress &addr, uint8_t volume)
{
    HILOGI("addr: %{public}s, volume: %{public}d", GetEncryptAddr(addr.ToString()).c_str(), volume);
    if (!initialized_) {
        HILOGE("SetAbsoluteVolume but service not initialized, addr: %{public}s",
            (GetEncryptAddr(addr.ToString())).c_str());
        return BT_STATUS_NOT_READY;
    }
    Post([this, addr, volume]() {
        std::vector<uint8_t> frame = BuildVendorFrame(AVC_CTYPE_CONTROL, PDU_SET_ABSOLUTE_VOLUME,
            { static_cast<uint8_t>(volume & 0x7F) });
        SendCommand(addr, frame, PendingKind::ABS_VOLUME);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::SendPassThroughCmd(const RawAddress &addr, uint8_t keyCode, uint8_t keyState)
{
    HILOGI("addr: %{public}s, key: %{public}d, state: %{public}d", GetEncryptAddr(addr.ToString()).c_str(),
        keyCode, keyState);
    Post([this, addr, keyCode, keyState]() {
        SendCommand(addr, BuildPassThroughFrame(keyCode, keyState), PendingKind::PASS_THROUGH, keyCode, keyState);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::SendGroupNavigationCmd(const RawAddress &addr, uint8_t keyCode, uint8_t keyState)
{
    HILOGI("addr: %{public}s, key: %{public}d, state: %{public}d", GetEncryptAddr(addr.ToString()).c_str(),
        keyCode, keyState);
    Post([this, addr, keyCode, keyState]() {
        SendCommand(addr, BuildPassThroughFrame(keyCode, keyState), PendingKind::GROUP_NAVIGATION, keyCode, keyState);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::SetPlayerAppSettingCmd(const RawAddress &addr, uint8_t numAttrib, uint8_t *attribIds,
    uint8_t *attribVals)
{
    HILOGI("addr: %{public}s, numAttrib: %{public}d", GetEncryptAddr(addr.ToString()).c_str(), numAttrib);
    if (numAttrib > 0 && (attribIds == nullptr || attribVals == nullptr)) {
        HILOGE("invalid app setting params, numAttrib: %{public}d", numAttrib);
        return BT_STATUS_PARM_INVALID;
    }
    std::vector<uint8_t> ids;
    std::vector<uint8_t> vals;
    if (attribIds != nullptr) {
        ids.assign(attribIds, attribIds + numAttrib);
    }
    if (attribVals != nullptr) {
        vals.assign(attribVals, attribVals + numAttrib);
    }
    Post([this, addr, numAttrib, ids, vals]() {
        const uint8_t *idPtr = ids.empty() ? nullptr : ids.data();
        const uint8_t *valPtr = vals.empty() ? nullptr : vals.data();
        std::vector<uint8_t> params = BuildSetPlayerAppSettingParams(numAttrib, idPtr, valPtr);
        SendCommand(addr, BuildVendorFrame(AVC_CTYPE_CONTROL, PDU_SET_PLAYER_APP_VALUE, params),
            PendingKind::APP_SETTING);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::PlayItemCmd(const RawAddress &addr, uint8_t scope, uint8_t *uid, uint16_t uidCounter)
{
    HILOGI("addr: %{public}s, scope: %{public}d, uidCounter: %{public}u", GetEncryptAddr(addr.ToString()).c_str(),
        scope, uidCounter);
    uint8_t pduId = (scope == SCOPE_NOW_PLAYING) ? PDU_ADD_TO_NOW_PLAYING : PDU_PLAY_ITEM;
    std::vector<uint8_t> uidBytes;
    if (uid != nullptr) {
        uidBytes.assign(uid, uid + UID_LEN);
    }
    Post([this, addr, scope, uidBytes, uidCounter, pduId]() {
        const uint8_t *uidPtr = uidBytes.empty() ? nullptr : uidBytes.data();
        std::vector<uint8_t> params = BuildPlayItemParams(scope, uidPtr, uidCounter);
        SendCommand(addr, BuildVendorFrame(AVC_CTYPE_CONTROL, pduId, params), PendingKind::PLAY_ITEM);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::GetCurrentMetadataCmd(const RawAddress &addr)
{
    HILOGI("addr: %{public}s", GetEncryptAddr(addr.ToString()).c_str());
    Post([this, addr]() {
        std::vector<uint8_t> params = BuildGetElementAttributesParams();
        SendCommand(addr, BuildVendorFrame(AVC_CTYPE_CONTROL, PDU_GET_ELEMENT_ATTRIBUTES, params),
            PendingKind::METADATA);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::GetPlaybackStateCmd(const RawAddress &addr)
{
    HILOGI("addr: %{public}s", GetEncryptAddr(addr.ToString()).c_str());
    Post([this, addr]() {
        SendCommand(addr, BuildVendorFrame(AVC_CTYPE_CONTROL, PDU_GET_PLAY_STATUS, {}), PendingKind::PLAY_STATUS);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::SetAddressedPlayerCmd(const RawAddress &addr, uint16_t playerId)
{
    HILOGI("addr: %{public}s, playerId: %{public}u", GetEncryptAddr(addr.ToString()).c_str(), playerId);
    std::vector<uint8_t> params = {static_cast<uint8_t>((playerId >> SHIFT_8) & 0xFF),
        static_cast<uint8_t>(playerId & 0xFF)};
    Post([this, addr, params]() {
        SendCommand(addr, BuildVendorFrame(AVC_CTYPE_CONTROL, PDU_SET_ADDRESSED_PLAYER, params),
            PendingKind::ADDRESSED_PLAYER);
    });
    return BT_STATUS_SUCCESS;
}

std::vector<uint8_t> AvrcpCtService::BuildBrowseFrame(uint8_t pduId, const std::vector<uint8_t> &params)
{
    std::vector<uint8_t> frame;
    frame.reserve(BROWSE_FRAME_FIXED_LEN + params.size());
    frame.push_back(pduId);
    frame.push_back(0x00);
    frame.push_back(static_cast<uint8_t>((params.size() >> SHIFT_8) & 0xFF));
    frame.push_back(static_cast<uint8_t>(params.size() & 0xFF));
    frame.insert(frame.end(), params.begin(), params.end());
    return frame;
}

std::vector<uint8_t> AvrcpCtService::BuildBrowseFolderItemsParams(uint8_t scope, uint32_t start, uint32_t end)
{
    std::vector<uint8_t> params;
    params.push_back(scope);
    for (int shift = SHIFT_24; shift >= 0; shift -= SHIFT_8) {
        params.push_back(static_cast<uint8_t>((start >> shift) & 0xFF));
    }
    for (int shift = SHIFT_24; shift >= 0; shift -= SHIFT_8) {
        params.push_back(static_cast<uint8_t>((end >> shift) & 0xFF));
    }
    params.push_back(BROWSE_NUM_ATTR_NONE);
    return params;
}

void AvrcpCtService::SendBrowseFrame(uint8_t connId, uint8_t label, const std::vector<uint8_t> &frame)
{
    Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(frame.size()));
    if (pkt == nullptr) {
        HILOGE("PacketMalloc failed for browse frame");
        FreeLabel(label);
        pending_.erase(label);
        return;
    }
    PacketPayloadWrite(pkt, frame.data(), 0, frame.size());
    uint16_t ret = AVCT_BrSendMsgReq(connId, label, AVCT_COMMAND, pkt);
    PacketFree(pkt);
    if (ret != AVCT_SUCCESS) {
        HILOGE("AVCT_BrSendMsgReq failed: %{public}d", ret);
        FreeLabel(label);
        pending_.erase(label);
    }
}

void AvrcpCtService::SendBrowseCommand(const RawAddress &addr, const std::vector<uint8_t> &frame, uint8_t pduId,
    bool fromDrain)
{
    const std::string key = addr.ToString();
    uint8_t connId = GetConnId(addr);
    if (connId == INVALID_CONN_ID) {
        HILOGE("no AVCT connection to %{public}s", (GetEncryptAddr(key)).c_str());
        return;
    }
    auto ready = browseReady_.find(key);
    if (ready == browseReady_.end() || !ready->second) {
        pendingBrowse_[key].push({frame, pduId});
        if (ready == browseReady_.end()) {
            browseReady_[key] = false;
            if (AVCT_BrConnectReq(connId, AVCT_INIT) != AVCT_SUCCESS) {
                HILOGE("AVCT_BrConnectReq failed, addr: %{public}s", (GetEncryptAddr(key)).c_str());
                pendingBrowse_.erase(key);
                browseReady_.erase(key);
            } else {
                HILOGI("browse channel connecting, addr: %{public}s", (GetEncryptAddr(key)).c_str());
            }
        }
        return;
    }
    auto queuedIt = pendingBrowse_.find(key);
    if (!fromDrain && queuedIt != pendingBrowse_.end() && !queuedIt->second.empty()) {
        queuedIt->second.push({frame, pduId});
        DrainPendingBrowseQueue(addr);
        return;
    }
    SweepExpiredPending();
    uint8_t label = AllocLabel();
    if (label == INVALID_LABEL) {
        HILOGE("no free transaction label for browse command");
        if (!fromDrain) {
            pendingBrowse_[key].push({frame, pduId});
        }
        return;
    }
    PendingRequest pending;
    pending.addr = addr;
    pending.kind = PendingKind::BROWSE;
    pending.keyCode = pduId;
    pending.timestampMs = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    pending_[label] = pending;
    SendBrowseFrame(connId, label, frame);
}

void AvrcpCtService::DrainPendingBrowseQueue(const RawAddress &addr)
{
    const std::string key = addr.ToString();
    auto ready = browseReady_.find(key);
    if (ready == browseReady_.end() || !ready->second) {
        return;
    }
    SweepExpiredPending();
    auto pendingFrame = pendingBrowse_.find(key);
    if (pendingFrame == pendingBrowse_.end()) {
        return;
    }
    auto queued = std::move(pendingFrame->second);
    pendingBrowse_.erase(pendingFrame);
    const size_t freeLabels = (pending_.size() < static_cast<size_t>(LABEL_POOL_SIZE))
        ? (static_cast<size_t>(LABEL_POOL_SIZE) - pending_.size())
        : 0;
    const size_t sendable = queued.size() < freeLabels ? queued.size() : freeLabels;
    for (size_t i = 0; i < sendable; ++i) {
        auto entry = std::move(queued.front());
        queued.pop();
        SendBrowseCommand(addr, entry.first, entry.second, true);
    }
    if (!queued.empty()) {
        HILOGW("browse queue kept %{public}zu entries for %{public}s, waiting free labels",
            queued.size(), (GetEncryptAddr(key)).c_str());
        auto &restored = pendingBrowse_[key];
        while (!queued.empty()) {
            restored.push(std::move(queued.front()));
            queued.pop();
        }
    }
}

void AvrcpCtService::HandleBrowseChannelEvent(const RawAddress &stackAddr, bool connected)
{
    const RawAddress addr = AvrcpToReadableAddr(stackAddr);
    const std::string key = addr.ToString();
    HILOGI("browse channel %{public}s, addr: %{public}s", connected ? "connected" : "disconnected",
        (GetEncryptAddr(key)).c_str());
    if (!connected) {
        browseReady_.erase(key);
        pendingBrowse_.erase(key);
        for (auto it = pending_.begin(); it != pending_.end();) {
            if (it->second.kind == PendingKind::BROWSE) {
                FreeLabel(it->first);
                it = pending_.erase(it);
            } else {
                ++it;
            }
        }
        return;
    }
    browseReady_[key] = true;
    DrainPendingBrowseQueue(addr);
}

bt_status_t AvrcpCtService::SetBrowsedPlayerCmd(const RawAddress &addr, uint16_t playerId)
{
    HILOGI("addr: %{public}s, playerId: %{public}u", GetEncryptAddr(addr.ToString()).c_str(), playerId);
    std::vector<uint8_t> params = {static_cast<uint8_t>((playerId >> SHIFT_8) & 0xFF),
        static_cast<uint8_t>(playerId & 0xFF), 0x00, 0x00};
    Post([this, addr, params]() {
        SendBrowseCommand(addr, BuildBrowseFrame(PDU_SET_BROWSED_PLAYER, params), PDU_SET_BROWSED_PLAYER);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::GetPlayerListCmd(const RawAddress &addr, uint32_t start, uint32_t end)
{
    HILOGI("addr: %{public}s, start: %{public}u, end: %{public}u", GetEncryptAddr(addr.ToString()).c_str(), start, end);
    std::vector<uint8_t> params = BuildBrowseFolderItemsParams(SCOPE_PLAYER_LIST, start, end);
    Post([this, addr, params]() {
        SendBrowseCommand(addr, BuildBrowseFrame(PDU_GET_FOLDER_ITEMS, params), PDU_GET_FOLDER_ITEMS);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::GetFolderListCmd(const RawAddress &addr, uint32_t start, uint32_t end)
{
    HILOGI("addr: %{public}s, start: %{public}u, end: %{public}u", GetEncryptAddr(addr.ToString()).c_str(), start, end);
    std::vector<uint8_t> params = BuildBrowseFolderItemsParams(SCOPE_VFS, start, end);
    Post([this, addr, params]() {
        SendBrowseCommand(addr, BuildBrowseFrame(PDU_GET_FOLDER_ITEMS, params), PDU_GET_FOLDER_ITEMS);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::GetNowPlayingListCmd(const RawAddress &addr, uint32_t start, uint32_t end)
{
    HILOGI("addr: %{public}s, start: %{public}u, end: %{public}u", GetEncryptAddr(addr.ToString()).c_str(), start, end);
    std::vector<uint8_t> params = BuildBrowseFolderItemsParams(SCOPE_NOW_PLAYING, start, end);
    Post([this, addr, params]() {
        SendBrowseCommand(addr, BuildBrowseFrame(PDU_GET_FOLDER_ITEMS, params), PDU_GET_FOLDER_ITEMS);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::ChangeFolderPathCmd(const RawAddress &addr, uint8_t direction, uint8_t *uid)
{
    HILOGI("addr: %{public}s, direction: %{public}d", GetEncryptAddr(addr.ToString()).c_str(), direction);
    std::vector<uint8_t> params;
    params.push_back(0x00);
    params.push_back(0x00);
    params.push_back(direction);
    if (uid != nullptr) {
        params.insert(params.end(), uid, uid + UID_LEN);
    } else {
        params.insert(params.end(), UID_LEN, 0x00);
    }
    Post([this, addr, params]() {
        SendBrowseCommand(addr, BuildBrowseFrame(PDU_CHANGE_PATH, params), PDU_CHANGE_PATH);
    });
    return BT_STATUS_SUCCESS;
}

uint8_t AvrcpCtService::ParseFolderItems(const std::vector<uint8_t> &params, btrc_folder_items_t *items,
    uint8_t maxItems)
{
    if (items == nullptr || maxItems == 0 || params.size() < BROWSE_FOLDER_ITEMS_HDR) {
        return 0;
    }
    const uint16_t numItems = static_cast<uint16_t>(
        (params[BROWSE_NUM_ITEMS_OFFSET] << SHIFT_8) | params[BROWSE_NUM_ITEMS_OFFSET + 1]);
    size_t offset = BROWSE_FOLDER_ITEMS_HDR;
    uint8_t filled = 0;
    for (uint16_t i = 0; i < numItems && filled < maxItems; ++i) {
        if (offset + BROWSE_ITEM_HDR > params.size()) {
            break;
        }
        const uint8_t itemType = params[offset];
        const uint16_t itemLen = static_cast<uint16_t>(
            (params[offset + BROWSE_ITEM_LEN_OFFSET] << SHIFT_8) | params[offset + BROWSE_ITEM_LEN_OFFSET + 1]);
        const size_t itemBegin = offset + BROWSE_ITEM_HDR;
        const size_t itemEnd = itemBegin + itemLen;
        if (itemEnd > params.size()) {
            break;
        }
        offset = itemEnd;

        ByteReader reader(params, itemBegin, itemEnd);
        btrc_folder_items_t &out = items[filled];
        if (memset_s(&out, sizeof(out), 0, sizeof(out)) != EOK) {
            HILOGE("clear browse item failed");
            break;
        }
        if (!ParseBrowseItem(reader, itemType, out)) {
            continue;
        }
        out.item_type = itemType;
        ++filled;
    }
    return filled;
}

void AvrcpCtService::ProcessBrowseResponse(const RawAddress &addr, uint8_t label, const std::vector<uint8_t> &payload)
{
    auto it = pending_.find(label);
    if (it == pending_.end()) {
        HILOGW("browse response for unknown label: %{public}d", label);
        return;
    }
    PendingRequest pending = it->second;
    pending_.erase(it);
    FreeLabel(label);
    DrainPendingBrowseQueue(addr);

    if (payload.size() < BROWSE_FRAME_FIXED_LEN) {
        HILOGE("browse response too short: %{public}zu", payload.size());
        return;
    }
    uint8_t pduId = payload[0];
    uint16_t paramLen = static_cast<uint16_t>(
        (payload[BROWSE_PARAM_LEN_OFFSET] << SHIFT_8) | payload[BROWSE_PARAM_LEN_OFFSET + 1]);
    size_t count = std::min<size_t>(paramLen, payload.size() - BROWSE_FRAME_FIXED_LEN);
    std::vector<uint8_t> params(payload.begin() + BROWSE_FRAME_FIXED_LEN,
        payload.begin() + BROWSE_FRAME_FIXED_LEN + count);
    HandleBrowseResponse(addr, pending, pduId, params);
}

void AvrcpCtService::HandleSetBrowsedPlayerRsp(const RawAddress &addr, uint8_t status,
    const std::vector<uint8_t> &params)
{
    uint16_t uidCounter = 0;
    uint32_t numItems = 0;
    uint16_t charset = 0;
    uint8_t depth = 0;
    ByteReader reader(params, 1, params.size());
    bool parsed = reader.Read16(uidCounter) && reader.Read32(numItems) && reader.Read16(charset) &&
                  reader.Read8(depth);
    if (callbacks_.set_browsed_player_cb != nullptr) {
        uint8_t items = (parsed && numItems > 0xFF) ? 0xFF : static_cast<uint8_t>(parsed ? numItems : 0);
        callbacks_.set_browsed_player_cb(addr, items, parsed ? depth : 0);
    }
    HILOGI("set browsed player rsp, status: %{public}d, parsed: %{public}d", status, parsed ? 1 : 0);
}

void AvrcpCtService::HandleGetFolderItemsRsp(const RawAddress &addr, uint8_t status,
    const std::vector<uint8_t> &params)
{
    if (status != BROWSE_STATUS_OK) {
        if (callbacks_.get_folder_items_cb != nullptr) {
            callbacks_.get_folder_items_cb(addr, static_cast<btrc_status_t>(status), nullptr, 0);
        }
        return;
    }
    std::vector<btrc_folder_items_t> items(BROWSE_MAX_ITEMS);
    uint8_t count = ParseFolderItems(params, items.data(), BROWSE_MAX_ITEMS);
    if (callbacks_.get_folder_items_cb != nullptr) {
        callbacks_.get_folder_items_cb(addr, static_cast<btrc_status_t>(status), items.data(), count);
    }
    HILOGI("get folder items rsp, status: %{public}d, items: %{public}d", status, count);
}

void AvrcpCtService::HandleChangePathRsp(const RawAddress &addr, uint8_t status,
    const std::vector<uint8_t> &params)
{
    uint32_t numItems = 0;
    ByteReader reader(params, 1, params.size());
    bool parsed = reader.Read32(numItems);
    if (callbacks_.change_folder_path_cb != nullptr) {
        callbacks_.change_folder_path_cb(addr, parsed ? numItems : 0);
    }
    HILOGI("change path rsp, status: %{public}d, items: %{public}u", status, numItems);
}

void AvrcpCtService::HandleTotalItemsRsp(const RawAddress &addr, uint8_t status,
    const std::vector<uint8_t> &params)
{
    (void)addr;
    uint16_t uidCounter = 0;
    uint32_t numItems = 0;
    ByteReader reader(params, 1, params.size());
    bool parsed = reader.Read16(uidCounter) && reader.Read32(numItems);
    HILOGI("total items rsp, status: %{public}d, parsed: %{public}d, items: %{public}u", status,
        parsed ? 1 : 0, numItems);
}

void AvrcpCtService::HandleBrowseResponse(const RawAddress &addr, const PendingRequest &pending, uint8_t pduId,
    const std::vector<uint8_t> &params)
{
    (void)pending;
    if (params.empty()) {
        HILOGW("browse response without status, pdu: %{public}d", pduId);
        return;
    }
    const uint8_t status = params[0];
    switch (pduId) {
        case PDU_SET_BROWSED_PLAYER:
            HandleSetBrowsedPlayerRsp(addr, status, params);
            break;
        case PDU_GET_FOLDER_ITEMS:
            HandleGetFolderItemsRsp(addr, status, params);
            break;
        case PDU_CHANGE_PATH:
            HandleChangePathRsp(addr, status, params);
            break;
        case PDU_GET_TOTAL_NUMBER_OF_ITEMS:
            HandleTotalItemsRsp(addr, status, params);
            break;
        case PDU_GET_ITEM_ATTRIBUTES:
            HILOGI("item attributes rsp, status: %{public}d", status);
            break;
        default:
            HILOGW("unexpected browse pdu response: %{public}d", pduId);
            break;
    }
}

bt_status_t AvrcpCtService::SetVolumeRsp(const RawAddress &addr, uint8_t absVol, uint8_t label)
{
    HILOGI("addr: %{public}s, absVol: %{public}d, label: %{public}d", GetEncryptAddr(addr.ToString()).c_str(),
        absVol, label);
    Post([this, addr, absVol, label]() {
        uint8_t connId = GetConnId(addr);
        if (connId == INVALID_CONN_ID) {
            HILOGE("no AVCT connection");
            return;
        }
        std::vector<uint8_t> frame = BuildVendorFrame(RSP_ACCEPTED, PDU_SET_ABSOLUTE_VOLUME,
            {static_cast<uint8_t>(absVol & 0x7F)});
        Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(frame.size()));
        if (pkt == nullptr) {
            HILOGE("PacketMalloc failed");
            return;
        }
        PacketPayloadWrite(pkt, frame.data(), 0, frame.size());
        AVCT_SendMsgReq(connId, label, AVCT_RESPONSE, pkt);
        PacketFree(pkt);
    });
    return BT_STATUS_SUCCESS;
}

bt_status_t AvrcpCtService::RegisterAbsVolRsp(const RawAddress &addr, btrc_notification_type_t rspType, uint8_t absVol,
    uint8_t label)
{
    HILOGI("addr: %{public}s, rspType: %{public}d, absVol: %{public}d, label: %{public}d",
        GetEncryptAddr(addr.ToString()).c_str(), rspType, absVol, label);
    Post([this, addr, rspType, absVol, label]() {
        uint8_t connId = GetConnId(addr);
        if (connId == INVALID_CONN_ID) {
            HILOGE("no AVCT connection");
            return;
        }
        uint8_t code = (rspType == BTRC_NOTIFICATION_TYPE_CHANGED) ? RSP_CHANGED : RSP_INTERIM;
        std::vector<uint8_t> frame = BuildVendorFrame(code, PDU_REGISTER_NOTIFICATION,
            {EVT_VOL_CHANGED, static_cast<uint8_t>(absVol & 0x7F)});
        Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(frame.size()));
        if (pkt == nullptr) {
            HILOGE("PacketMalloc failed");
            return;
        }
        PacketPayloadWrite(pkt, frame.data(), 0, frame.size());
        AVCT_SendMsgReq(connId, label, AVCT_RESPONSE, pkt);
        PacketFree(pkt);
    });
    return BT_STATUS_SUCCESS;
}

void AvrcpCtService::RegisterNotification(const RawAddress &addr, uint8_t eventId)
{
    if (HasPendingNotification(addr, eventId)) {
        HILOGW("notification eventId: %{public}d already in flight, addr: %{public}s", eventId,
            GetEncryptAddr(addr.ToString()).c_str());
        return;
    }
    std::vector<uint8_t> params = BuildRegisterNotificationParams(eventId);
    SendCommand(addr, BuildVendorFrame(AVC_CTYPE_CONTROL, PDU_REGISTER_NOTIFICATION, params),
        PendingKind::NOTIFICATION, eventId);
    auto &events = notifications_[addr.ToString()];
    if (std::find(events.begin(), events.end(), eventId) == events.end()) {
        events.push_back(eventId);
    }
    HILOGI("registered notification eventId: %{public}d, addr: %{public}s", eventId,
        GetEncryptAddr(addr.ToString()).c_str());
}

bool AvrcpCtService::HasPendingNotification(const RawAddress &addr, uint8_t eventId)
{
    for (const auto &entry : pending_) {
        if (entry.second.kind == PendingKind::NOTIFICATION && entry.second.addr == addr &&
            entry.second.keyCode == eventId) {
            return true;
        }
    }
    return false;
}

void AvrcpCtService::HandleConnectionEvent(const RawAddress &addr, bool connected, uint8_t connId)
{
    const std::string addrKey = NormalizeAddrKey(addr);
    RawAddress cbAddr;
    for (int i = 0; i < RawAddress::kLength; i++) {
        cbAddr.address[i] = addr.address[RawAddress::kLength - 1 - i];
    }
    HILOGI("addr: %{public}s, connected: %{public}d, connId: %{public}d", GetEncryptAddr(addrKey).c_str(),
        connected, connId);
    if (callbacks_.connection_state_cb != nullptr) {
        callbacks_.connection_state_cb(connected, connected, cbAddr);
    }
    if (!connected) {
        for (auto it = pending_.begin(); it != pending_.end();) {
            if (it->second.addr.ToString() == addrKey) {
                FreeLabel(it->first);
                it = pending_.erase(it);
            } else {
                ++it;
            }
        }
        notifications_.erase(addrKey);
        songLengths_.erase(addrKey);
        browseReady_.erase(addrKey);
        pendingBrowse_.erase(addrKey);
        return;
    }
    if (callbacks_.getrcfeatures_cb != nullptr) {
        callbacks_.getrcfeatures_cb(cbAddr, 0x0001);
    }
    std::vector<uint8_t> params = BuildGetCapabilitiesParams(CAP_EVENTS_SUPPORTED);
    SendCommand(cbAddr, BuildVendorFrame(AVC_CTYPE_CONTROL, PDU_GET_CAPABILITIES, params),
        PendingKind::CAPABILITIES);
}

void AvrcpCtService::HandleResponseFrame(const RawAddress &addr, uint8_t label, uint8_t chType,
    const std::vector<uint8_t> &payload)
{
    RawAddress readable;
    for (int i = 0; i < RawAddress::kLength; i++) {
        readable.address[i] = addr.address[RawAddress::kLength - 1 - i];
    }
    if (chType == AVCT_DATA_BR) {
        ProcessBrowseResponse(readable, label, payload);
        return;
    }
    if (chType != AVCT_DATA_CTRL) {
        HILOGW("unsupported channel type: %{public}d, label: %{public}d", chType, label);
        FreeLabel(label);
        return;
    }
    ProcessResponse(readable, label, payload);
}

void AvrcpCtService::ProcessResponse(const RawAddress &addr, uint8_t label, const std::vector<uint8_t> &payload)
{
    auto it = pending_.find(label);
    if (it == pending_.end()) {
        HILOGW("response for unknown label: %{public}d", label);
        return;
    }
    PendingRequest pending = it->second;
    pending_.erase(it);
    FreeLabel(label);
    DrainPendingBrowseQueue(addr);

    if (payload.size() < AVC_FRAME_MIN_LEN) {
        HILOGE("response frame too short: %{public}zu", payload.size());
        return;
    }
    uint8_t responseCode = payload[0] & 0x0F;
    uint8_t opcode = payload[AVC_OPCODE_OFFSET];

    if (opcode == AVC_OPCODE_PASS_THROUGH) {
        const bool hasOperand = payload.size() > PASS_THROUGH_OPERAND_OFFSET;
        uint8_t opId = hasOperand ? (payload[PASS_THROUGH_OPERAND_OFFSET] & 0x7F) : pending.keyCode;
        uint8_t state = hasOperand ? ((payload[PASS_THROUGH_OPERAND_OFFSET] & PASS_STATE_RELEASE_MASK) ? 1 : 0)
                                   : pending.keyState;
        if (pending.kind == PendingKind::GROUP_NAVIGATION) {
            if (callbacks_.groupnavigation_rsp_cb != nullptr) {
                callbacks_.groupnavigation_rsp_cb(opId, state);
            }
        } else if (callbacks_.passthrough_rsp_cb != nullptr) {
            callbacks_.passthrough_rsp_cb(addr, opId, state);
        }
        return;
    }

    if (opcode != AVC_OPCODE_VENDOR) {
        HILOGW("unsupported response opcode: %{public}d", opcode);
        return;
    }

    if (payload.size() < VENDOR_FRAME_FIXED_LEN) {
        HILOGE("vendor response too short: %{public}zu", payload.size());
        return;
    }
    uint8_t pduId = payload[VENDOR_PDU_ID_OFFSET];
    uint16_t paramLen = static_cast<uint16_t>(
        (payload[VENDOR_PARAM_LEN_OFFSET] << SHIFT_8) | payload[VENDOR_PARAM_LEN_OFFSET + 1]);
    size_t paramCount = std::min<size_t>(paramLen, payload.size() - VENDOR_FRAME_FIXED_LEN);
    std::vector<uint8_t> params(payload.begin() + VENDOR_FRAME_FIXED_LEN,
        payload.begin() + VENDOR_FRAME_FIXED_LEN + paramCount);
    ProcessVendorResponse(addr, pending, responseCode, pduId, params);
}

void AvrcpCtService::HandlePlayStatusResponse(const RawAddress &addr, bool rejected, uint8_t responseCode,
    const std::vector<uint8_t> &params)
{
    if (rejected || responseCode != RSP_STABLE || params.size() < PLAY_STATUS_PARAM_LEN) {
        return;
    }
    uint32_t songLen = 0;
    uint32_t songPos = 0;
    for (size_t i = 0; i < UINT32_LEN; ++i) {
        songLen = (songLen << SHIFT_8) | params[i];
        songPos = (songPos << SHIFT_8) | params[UINT32_LEN + i];
    }
    uint8_t playStatus = params[PLAY_STATUS_PARAM_LEN - 1];
    songLengths_[addr.ToString()] = songLen;
    if (callbacks_.play_position_changed_cb != nullptr) {
        callbacks_.play_position_changed_cb(addr, songLen, songPos);
    }
    if (callbacks_.play_status_changed_cb != nullptr) {
        callbacks_.play_status_changed_cb(addr, static_cast<btrc_play_status_t>(playStatus));
    }
}

void AvrcpCtService::HandlePlayerCommandResponse(const RawAddress &addr, uint8_t pduId, bool rejected)
{
    if (pduId == PDU_SET_ADDRESSED_PLAYER) {
        if (callbacks_.set_addressed_player_cb != nullptr) {
            callbacks_.set_addressed_player_cb(addr, rejected ? 0x01 : 0x00);
        }
        return;
    }
    if (callbacks_.setplayerappsetting_rsp_cb != nullptr) {
        callbacks_.setplayerappsetting_rsp_cb(addr, rejected ? 0x00 : 0x01);
    }
}

void AvrcpCtService::HandleAbsVolumeResponse(uint8_t responseCode, bool rejected,
    const std::vector<uint8_t> &params)
{
    if (!rejected && responseCode == RSP_ACCEPTED && !params.empty()) {
        HILOGI("absolute volume accepted: %{public}d (0..127)", params[0] & 0x7F);
    } else {
        HILOGW("absolute volume response: code=%{public}d, params=%{public}zu", responseCode, params.size());
    }
}

void AvrcpCtService::ProcessVendorResponse(const RawAddress &addr, PendingRequest &pending, uint8_t responseCode,
    uint8_t pduId, const std::vector<uint8_t> &params)
{
    bool changed = (responseCode == RSP_CHANGED);
    bool rejected = (responseCode == RSP_REJECTED) || (responseCode == RSP_NOT_IMPLEMENTED);

    switch (pduId) {
        case PDU_GET_ELEMENT_ATTRIBUTES:
            if (!rejected && responseCode == RSP_STABLE) {
                DispatchMetadata(addr, params);
            }
            break;
        case PDU_GET_CAPABILITIES:
            if (!rejected && responseCode == RSP_STABLE && !params.empty() &&
                params[0] == CAP_EVENTS_SUPPORTED && params.size() >= CAPABILITIES_PARAM_MIN_LEN) {
                ProcessCapabilitiesResponse(addr, params);
            }
            break;
        case PDU_GET_PLAY_STATUS:
            HandlePlayStatusResponse(addr, rejected, responseCode, params);
            break;
        case PDU_REGISTER_NOTIFICATION:
            if (params.empty()) {
                HILOGW("notification response without event id");
                break;
            }
            DispatchNotification(addr, params[0], changed,
                std::vector<uint8_t>(params.begin() + 1, params.end()));
            break;
        case PDU_SET_ADDRESSED_PLAYER:
        case PDU_SET_PLAYER_APP_VALUE:
            HandlePlayerCommandResponse(addr, pduId, rejected);
            break;
        case PDU_PLAY_ITEM:
        case PDU_ADD_TO_NOW_PLAYING:
            HILOGI("play item response, code: %{public}d", responseCode);
            break;
        case PDU_SET_ABSOLUTE_VOLUME:
            HandleAbsVolumeResponse(responseCode, rejected, params);
            break;
        default:
            HILOGW("unexpected pdu response: %{public}d", pduId);
            break;
    }
}

void AvrcpCtService::ProcessCapabilitiesResponse(const RawAddress &addr, const std::vector<uint8_t> &params)
{
    const uint8_t available = static_cast<uint8_t>(params.size() - CAPABILITIES_EVENT_ID_OFFSET);
    uint8_t count = std::min<uint8_t>(params[1], available);
    HILOGI("TG supported events: %{public}d, addr: %{public}s", count, GetEncryptAddr(addr.ToString()).c_str());
    for (uint8_t i = 0; i < count; ++i) {
        uint8_t eventId = params[CAPABILITIES_EVENT_ID_OFFSET + i];
        switch (eventId) {
            case EVT_PLAY_STATUS_CHANGED:
            case EVT_TRACK_CHANGED:
            case EVT_PLAY_POS_CHANGED:
            case EVT_ADDR_PLAYER_CHANGED:
            case EVT_VOL_CHANGED:
                RegisterNotification(addr, eventId);
                break;
            default:
                HILOGI("TG event %{public}d not handled locally", eventId);
                break;
        }
    }
}

void AvrcpCtService::DispatchMetadata(const RawAddress &addr, const std::vector<uint8_t> &params)
{
    if (params.empty() || callbacks_.track_changed_cb == nullptr) {
        return;
    }
    uint8_t numAttr = std::min<uint8_t>(params[0], BTRC_MAX_ELEM_ATTR_SIZE);
    btrc_element_attr_val_t attrs[BTRC_MAX_ELEM_ATTR_SIZE] = {};

    size_t offset = 1;
    uint8_t filled = 0;
    for (uint8_t i = 0; i < numAttr && offset + METADATA_ATTR_HDR_LEN <= params.size(); ++i) {
        uint32_t attrId = 0;
        for (size_t byteIdx = 0; byteIdx < UINT32_LEN; ++byteIdx) {
            attrId = (attrId << SHIFT_8) | params[offset + byteIdx];
        }
        const size_t strLenOffset = offset + METADATA_ATTR_STR_LEN_OFFSET;
        uint16_t strLen = static_cast<uint16_t>((params[strLenOffset] << SHIFT_8) | params[strLenOffset + 1]);
        offset += METADATA_ATTR_HDR_LEN;
        if (offset + strLen > params.size()) {
            break;
        }
        size_t copyLen = std::min<size_t>(strLen, BTRC_MAX_ATTR_STR_LEN - 1);
        attrs[filled].attr_id = static_cast<uint8_t>(attrId);
        if (copyLen > 0 &&
            memcpy_s(attrs[filled].text, sizeof(attrs[filled].text), params.data() + offset, copyLen) != EOK) {
            HILOGE("copy metadata attribute failed");
            break;
        }
        attrs[filled].text[copyLen] = '\0';
        offset += strLen;
        ++filled;
    }

    HILOGI("[AvrcpCt] metadata: num(%{public}u) filled(%{public}u)", numAttr, filled);
    callbacks_.track_changed_cb(addr, filled, attrs);
}

void AvrcpCtService::DispatchPlayStatusNotification(const RawAddress &addr, bool changed,
    const std::vector<uint8_t> &params)
{
    if (!params.empty() && callbacks_.play_status_changed_cb != nullptr) {
        callbacks_.play_status_changed_cb(addr, static_cast<btrc_play_status_t>(params[0]));
    }
    if (!changed) {
        Post([this, addr]() { GetPlaybackStateCmd(addr); });
    }
}

void AvrcpCtService::DispatchTrackChangedNotification(const RawAddress &addr, bool changed,
    const std::vector<uint8_t> &params)
{
    bool invalidUid = false;
    if (params.size() >= UID_LEN) {
        const auto uidEnd = params.begin() + UID_LEN;
        invalidUid = std::find_if_not(params.begin(), uidEnd, [](uint8_t b) { return b == 0xFF; }) == uidEnd;
    }
    if (!invalidUid && (!changed || params.size() >= UID_LEN)) {
        Post([this, addr]() {
            GetPlaybackStateCmd(addr);
            GetCurrentMetadataCmd(addr);
        });
    }
}

void AvrcpCtService::DispatchPlayPosNotification(const RawAddress &addr, const std::vector<uint8_t> &params)
{
    if (params.size() < PLAY_POS_PARAM_LEN || callbacks_.play_position_changed_cb == nullptr) {
        return;
    }
    uint32_t songPos = 0;
    for (size_t i = 0; i < UINT32_LEN; ++i) {
        songPos = (songPos << SHIFT_8) | params[i];
    }
    uint32_t songLen = 0;
    auto it = songLengths_.find(addr.ToString());
    if (it != songLengths_.end()) {
        songLen = it->second;
    }
    callbacks_.play_position_changed_cb(addr, songLen, songPos);
}

void AvrcpCtService::DispatchAddrPlayerNotification(const RawAddress &addr, const std::vector<uint8_t> &params)
{
    if (params.size() < ADDR_PLAYER_PARAM_LEN || callbacks_.addressed_player_changed_cb == nullptr) {
        return;
    }
    uint16_t playerId = static_cast<uint16_t>((params[0] << SHIFT_8) | params[1]);
    callbacks_.addressed_player_changed_cb(addr, playerId);
}

void AvrcpCtService::DispatchVolumeNotification(const RawAddress &addr, const std::vector<uint8_t> &params)
{
    if (params.empty() || callbacks_.setabsvol_cmd_cb == nullptr) {
        return;
    }
    uint8_t volume = params[0] & 0x7F;
    callbacks_.setabsvol_cmd_cb(addr, volume, 0);
}

void AvrcpCtService::DispatchNotification(const RawAddress &addr, uint8_t eventId, bool changed,
    const std::vector<uint8_t> &params)
{
    if (changed) {
        RegisterNotification(addr, eventId);
    }

    switch (eventId) {
        case EVT_PLAY_STATUS_CHANGED:
            DispatchPlayStatusNotification(addr, changed, params);
            break;
        case EVT_TRACK_CHANGED:
            DispatchTrackChangedNotification(addr, changed, params);
            break;
        case EVT_PLAY_POS_CHANGED:
            DispatchPlayPosNotification(addr, params);
            break;
        case EVT_ADDR_PLAYER_CHANGED:
            DispatchAddrPlayerNotification(addr, params);
            break;
        case EVT_VOL_CHANGED:
            DispatchVolumeNotification(addr, params);
            break;
        default:
            HILOGI("unhandled notification eventId: %{public}d", eventId);
            break;
    }
}
}
}
}
