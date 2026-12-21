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
#define LOG_TAG "avrcp_tg_packet"
#endif

#include "avrcp_tg_packet.h"

#include <algorithm>

#include "log.h"

namespace bluetooth {
namespace avrcp {
namespace tg {
namespace {
constexpr size_t AVC_FIXED_SIZE = 3;

constexpr size_t AVC_OPCODE_OFFSET = 2;
constexpr int SHIFT_8 = 8;
constexpr int SHIFT_16 = 16;
constexpr int SHIFT_24 = 24;
constexpr int SUBUNIT_TYPE_SHIFT = 3;
constexpr int PASS_THROUGH_STATE_SHIFT = 7;
constexpr size_t UINT64_LEN = 8;
constexpr size_t VENDOR_PDU_ID_OFFSET = 3;
constexpr size_t VENDOR_PACKET_TYPE_OFFSET = 4;
constexpr size_t VENDOR_PARAM_LEN_OFFSET = 5;
constexpr size_t PASS_THROUGH_OPERAND_LEN = 1;
constexpr size_t PASS_THROUGH_RESPONSE_OPERAND_LEN = 2;
constexpr size_t INFO_RESPONSE_OPERAND_LEN = 5;
constexpr size_t PLAYER_FEATURE_LEN = 16;
constexpr size_t PLAYER_FEATURE_BROWSE_INDEX = 13;

constexpr size_t BROWSE_ITEM_HEADER_SIZE = 3;
constexpr size_t BROWSE_ITEM_LEN_OFFSET = 1;

constexpr size_t BROWSE_PARAM_LEN_OFFSET = 2;

uint16_t Pop16(const std::vector<uint8_t> &in, size_t offset)
{
    if (offset + 1 >= in.size()) {
        return 0;
    }
    return static_cast<uint16_t>((in[offset] << SHIFT_8) | in[offset + 1]);
}

void PatchItemLength(std::vector<uint8_t> &item)
{
    if (item.size() < BROWSE_ITEM_HEADER_SIZE) {
        return;
    }
    const size_t bodyLen = item.size() - BROWSE_ITEM_HEADER_SIZE;
    item[BROWSE_ITEM_LEN_OFFSET] = static_cast<uint8_t>((bodyLen >> SHIFT_8) & 0xFF);
    item[BROWSE_ITEM_LEN_OFFSET + 1] = static_cast<uint8_t>(bodyLen & 0xFF);
}
}  // namespace

void Frame::Push8(std::vector<uint8_t> &out, uint8_t v)
{
    out.push_back(v);
}

void Frame::Push16(std::vector<uint8_t> &out, uint16_t v)
{
    out.push_back(static_cast<uint8_t>(v >> SHIFT_8));
    out.push_back(static_cast<uint8_t>(v));
}

void Frame::Push24(std::vector<uint8_t> &out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>(v >> SHIFT_16));
    out.push_back(static_cast<uint8_t>(v >> SHIFT_8));
    out.push_back(static_cast<uint8_t>(v));
}

void Frame::Push32(std::vector<uint8_t> &out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>(v >> SHIFT_24));
    out.push_back(static_cast<uint8_t>(v >> SHIFT_16));
    out.push_back(static_cast<uint8_t>(v >> SHIFT_8));
    out.push_back(static_cast<uint8_t>(v));
}

void Frame::Push64(std::vector<uint8_t> &out, uint64_t v)
{
    for (int i = static_cast<int>(UINT64_LEN) - 1; i >= 0; --i) {
        out.push_back(static_cast<uint8_t>(v >> (i * SHIFT_8)));
    }
}

void Frame::PushBytes(std::vector<uint8_t> &out, const uint8_t *data, size_t len)
{
    if (data != nullptr && len > 0) {
        out.insert(out.end(), data, data + len);
    }
}

void Frame::PushString16(std::vector<uint8_t> &out, const std::string &str)
{
    Push16(out, static_cast<uint16_t>(str.size()));
    PushBytes(out, reinterpret_cast<const uint8_t *>(str.data()), str.size());
}

bool Frame::ParseControlCommand(const std::vector<uint8_t> &payload, uint8_t &opcode, VendorCommand &vendor,
    uint8_t &passOpId, uint8_t &passOpState)
{
    if (payload.size() < AVC_FIXED_SIZE) {
        HILOGE("AV/C command too short: %{public}zu", payload.size());
        return false;
    }
    opcode = payload[AVC_OPCODE_OFFSET];
    switch (opcode) {
        case static_cast<uint8_t>(Opcode::VENDOR): {
            if (payload.size() < AVC_FIXED_SIZE + VENDOR_FIXED_OPERAND_SIZE) {
                HILOGE("vendor command too short: %{public}zu", payload.size());
                return false;
            }
            size_t operands = AVC_FIXED_SIZE;
            vendor.pduId = payload[operands + VENDOR_PDU_ID_OFFSET];
            vendor.packetType = payload[operands + VENDOR_PACKET_TYPE_OFFSET];
            uint16_t paramLen = Pop16(payload, operands + VENDOR_PARAM_LEN_OFFSET);
            size_t avail = payload.size() - (operands + VENDOR_FIXED_OPERAND_SIZE);
            size_t take = std::min<size_t>(paramLen, avail);
            vendor.params.assign(payload.begin() + operands + VENDOR_FIXED_OPERAND_SIZE,
                payload.begin() + operands + VENDOR_FIXED_OPERAND_SIZE + take);
            return true;
        }
        case static_cast<uint8_t>(Opcode::PASS_THROUGH): {
            if (payload.size() < AVC_FIXED_SIZE + PASS_THROUGH_OPERAND_LEN) {
                HILOGE("pass through command too short: %{public}zu", payload.size());
                return false;
            }
            uint8_t combined = payload[AVC_FIXED_SIZE];
            passOpState = static_cast<uint8_t>(combined >> PASS_THROUGH_STATE_SHIFT);
            passOpId = static_cast<uint8_t>(combined & 0x7F);
            return true;
        }
        default:
            return true;
    }
}

bool Frame::ParseBrowseCommand(const std::vector<uint8_t> &payload, BrowseCommand &browse)
{
    if (payload.size() < BROWSE_FIXED_OPERAND_SIZE) {
        HILOGE("browse command too short: %{public}zu", payload.size());
        return false;
    }
    browse.pduId = payload[0];
    browse.packetType = payload[1];
    uint16_t paramLen = Pop16(payload, BROWSE_PARAM_LEN_OFFSET);
    size_t take = std::min<size_t>(paramLen, payload.size() - BROWSE_FIXED_OPERAND_SIZE);
    browse.params.assign(payload.begin() + BROWSE_FIXED_OPERAND_SIZE,
        payload.begin() + BROWSE_FIXED_OPERAND_SIZE + take);
    return true;
}

Packet *Frame::MakePassThroughResponse(uint8_t responseCode, uint8_t opId, uint8_t opState)
{
    std::vector<uint8_t> payload;
    payload.reserve(AVC_FIXED_SIZE + PASS_THROUGH_RESPONSE_OPERAND_LEN);
    Push8(payload, responseCode);
    Push8(payload, static_cast<uint8_t>((AVC_SUBUNIT_TYPE << SUBUNIT_TYPE_SHIFT) | AVC_SUBUNIT_ID));
    Push8(payload, static_cast<uint8_t>(Opcode::PASS_THROUGH));
    Push8(payload, static_cast<uint8_t>((opState << PASS_THROUGH_STATE_SHIFT) | (opId & 0x7F)));
    Push8(payload, 0x00);

    Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(payload.size()));
    PacketPayloadWrite(pkt, payload.data(), 0, static_cast<uint32_t>(payload.size()));
    return pkt;
}

Packet *Frame::MakeUnitInfoResponse()
{
    std::vector<uint8_t> payload;
    payload.reserve(AVC_FIXED_SIZE + INFO_RESPONSE_OPERAND_LEN);
    Push8(payload, RSP_STABLE);
    Push8(payload, static_cast<uint8_t>((AVC_SUBUNIT_TYPE << SUBUNIT_TYPE_SHIFT) | AVC_SUBUNIT_ID));
    Push8(payload, static_cast<uint8_t>(Opcode::UNIT_INFO));
    Push8(payload, 0x07);
    Push8(payload, static_cast<uint8_t>((AVC_UNIT_TYPE << SUBUNIT_TYPE_SHIFT) | AVC_UNIT_ID));
    Push24(payload, BT_SIG_COMPANY_ID);

    Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(payload.size()));
    PacketPayloadWrite(pkt, payload.data(), 0, static_cast<uint32_t>(payload.size()));
    return pkt;
}

Packet *Frame::MakeSubUnitInfoResponse()
{
    std::vector<uint8_t> payload;
    payload.reserve(AVC_FIXED_SIZE + INFO_RESPONSE_OPERAND_LEN);
    Push8(payload, RSP_STABLE);
    Push8(payload, static_cast<uint8_t>((AVC_SUBUNIT_TYPE << SUBUNIT_TYPE_SHIFT) | AVC_SUBUNIT_ID));
    Push8(payload, static_cast<uint8_t>(Opcode::SUBUNIT_INFO));
    Push8(payload, 0x07);
    Push8(payload, static_cast<uint8_t>((AVC_SUBUNIT_TYPE << SUBUNIT_TYPE_SHIFT) | AVC_SUBUNIT_ID));
    Push8(payload, 0xFF);
    Push8(payload, 0xFF);
    Push8(payload, 0xFF);

    Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(payload.size()));
    PacketPayloadWrite(pkt, payload.data(), 0, static_cast<uint32_t>(payload.size()));
    return pkt;
}

Packet *Frame::MakeVendorResponse(uint8_t responseCode, uint8_t pduId, const std::vector<uint8_t> &params)
{
    std::vector<uint8_t> payload;
    payload.reserve(AVC_FIXED_SIZE + VENDOR_FIXED_OPERAND_SIZE + params.size());
    Push8(payload, responseCode);
    Push8(payload, static_cast<uint8_t>((AVC_SUBUNIT_TYPE << SUBUNIT_TYPE_SHIFT) | AVC_SUBUNIT_ID));
    Push8(payload, static_cast<uint8_t>(Opcode::VENDOR));
    Push24(payload, BT_SIG_COMPANY_ID);
    Push8(payload, pduId);
    Push8(payload, static_cast<uint8_t>(PacketType::SINGLE));
    Push16(payload, static_cast<uint16_t>(params.size()));
    PushBytes(payload, params.data(), params.size());

    Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(payload.size()));
    PacketPayloadWrite(pkt, payload.data(), 0, static_cast<uint32_t>(payload.size()));
    return pkt;
}

Packet *Frame::MakeVendorAccepted(uint8_t pduId)
{
    return MakeVendorResponse(RSP_ACCEPTED, pduId, {});
}

Packet *Frame::MakeVendorRejected(uint8_t pduId, uint8_t status)
{
    std::vector<uint8_t> params;
    Push8(params, status);
    return MakeVendorResponse(RSP_REJECTED, pduId, params);
}

Packet *Frame::MakeBrowseResponse(uint8_t pduId, const std::vector<uint8_t> &params)
{
    std::vector<uint8_t> payload;
    payload.reserve(BROWSE_FIXED_OPERAND_SIZE + params.size());
    Push8(payload, pduId);
    Push8(payload, static_cast<uint8_t>(PacketType::SINGLE));
    Push16(payload, static_cast<uint16_t>(params.size()));
    PushBytes(payload, params.data(), params.size());

    Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(payload.size()));
    PacketPayloadWrite(pkt, payload.data(), 0, static_cast<uint32_t>(payload.size()));
    return pkt;
}

Packet *Frame::MakeBrowseRejected(uint8_t pduId, uint8_t status)
{
    std::vector<uint8_t> params;
    Push8(params, status);
    return MakeBrowseResponse(pduId, params);
}

std::vector<uint8_t> Frame::BuildGetCapabilitiesParams(bool withCompanyIds, const std::vector<uint8_t> &events)
{
    std::vector<uint8_t> params;
    if (withCompanyIds) {
        Push8(params, static_cast<uint8_t>(Capability::COMPANY_ID));
        Push8(params, 1);
        Push24(params, BT_SIG_COMPANY_ID);
        return params;
    }
    Push8(params, static_cast<uint8_t>(Capability::EVENTS_SUPPORTED));
    Push8(params, static_cast<uint8_t>(events.size()));
    PushBytes(params, events.data(), events.size());
    return params;
}

std::vector<uint8_t> Frame::BuildAttributesParams(const std::set<AttributeEntry> &attrs)
{
    std::vector<uint8_t> params;
    Push8(params, static_cast<uint8_t>(attrs.size()));
    for (const auto &entry : attrs) {
        Push32(params, static_cast<uint32_t>(entry.attribute()));
        Push16(params, CHARSET_UTF_8);
        Push16(params, static_cast<uint16_t>(entry.value().size()));
        PushBytes(params, reinterpret_cast<const uint8_t *>(entry.value().data()), entry.value().size());
    }
    return params;
}

std::vector<uint8_t> Frame::BuildPlayStatusParams(uint32_t length, uint32_t position, uint8_t state)
{
    std::vector<uint8_t> params;
    Push32(params, length);
    Push32(params, position);
    Push8(params, state);
    return params;
}

std::vector<uint8_t> Frame::BuildNotifyParams(uint8_t eventId, const NotifyValue &value)
{
    std::vector<uint8_t> params;
    Push8(params, eventId);
    switch (eventId) {
        case static_cast<uint8_t>(Event::PLAYBACK_STATUS_CHANGED):
            Push8(params, value.playState);
            break;
        case static_cast<uint8_t>(Event::TRACK_CHANGED):
            Push64(params, value.uid);
            break;
        case static_cast<uint8_t>(Event::PLAYBACK_POS_CHANGED):
            Push32(params, value.position);
            break;
        case static_cast<uint8_t>(Event::PLAYER_APPLICATION_SETTING_CHANGED):
            Push8(params, static_cast<uint8_t>(value.settings.size()));
            for (size_t i = 0; i < value.settings.size(); ++i) {
                Push8(params, value.settings[i]);
                Push8(params, i < value.settingValues.size() ? value.settingValues[i] : 0);
            }
            break;
        case static_cast<uint8_t>(Event::NOW_PLAYING_CONTENT_CHANGED):
        case static_cast<uint8_t>(Event::AVAILABLE_PLAYERS_CHANGED):
            break;
        case static_cast<uint8_t>(Event::ADDRESSED_PLAYER_CHANGED):
            Push16(params, value.playerId);
            Push16(params, value.uidCounter);
            break;
        case static_cast<uint8_t>(Event::UIDS_CHANGED):
            Push16(params, value.uidCounter);
            break;
        case static_cast<uint8_t>(Event::VOLUME_CHANGED):
            Push8(params, value.volume);
            break;
        default:
            break;
    }
    return params;
}

std::vector<uint8_t> Frame::BuildSetAbsoluteVolumeParams(uint8_t volume)
{
    std::vector<uint8_t> params;
    Push8(params, volume);
    return params;
}

std::vector<uint8_t> Frame::BuildPlayerSettingsList(const std::vector<uint8_t> &items)
{
    std::vector<uint8_t> params;
    Push8(params, static_cast<uint8_t>(items.size()));
    PushBytes(params, items.data(), items.size());
    return params;
}

std::vector<uint8_t> Frame::BuildPlayerSettingsCurrent(
    const std::vector<uint8_t> &attributes, const std::vector<uint8_t> &values)
{
    std::vector<uint8_t> params;
    size_t count = std::min(attributes.size(), values.size());
    Push8(params, static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) {
        Push8(params, attributes[i]);
        Push8(params, values[i]);
    }
    return params;
}

std::vector<uint8_t> Frame::BuildGetFolderItemsParams(uint16_t uidCounter, const std::vector<uint8_t> &items)
{
    std::vector<uint8_t> params;
    Push16(params, uidCounter);
    Push32(params, static_cast<uint32_t>(items.size()));
    PushBytes(params, items.data(), items.size());
    return params;
}

std::vector<uint8_t> Frame::BuildMediaPlayerItem(uint16_t playerId, const std::string &name, bool browsable)
{
    std::vector<uint8_t> item;
    Push8(item, 0x01);
    Push16(item, 0);
    Push16(item, playerId);
    Push8(item, 0x00);
    Push32(item, 0x00000000);
    Push8(item, 0x00);
    for (size_t i = 0; i < PLAYER_FEATURE_LEN; ++i) {
        item.push_back(0x00);
    }
    if (browsable) {
        item[PLAYER_FEATURE_BROWSE_INDEX] = 0x10;
    }
    Push16(item, CHARSET_UTF_8);
    PushString16(item, name);
    PatchItemLength(item);
    return item;
}

std::vector<uint8_t> Frame::BuildFolderItem(uint64_t uid, uint8_t folderType, bool playable, const std::string &name)
{
    std::vector<uint8_t> item;
    Push8(item, 0x02);
    Push16(item, 0);
    Push64(item, uid);
    Push8(item, folderType);
    Push8(item, playable ? 0x01 : 0x00);
    Push16(item, CHARSET_UTF_8);
    PushString16(item, name);
    PatchItemLength(item);
    return item;
}

std::vector<uint8_t> Frame::BuildMediaElementItem(
    uint64_t uid, const std::string &name, const std::set<AttributeEntry> &attrs)
{
    std::vector<uint8_t> item;
    Push8(item, 0x03);
    Push16(item, 0);
    Push64(item, uid);
    Push8(item, 0x00);
    Push16(item, CHARSET_UTF_8);
    PushString16(item, name);
    Push8(item, static_cast<uint8_t>(attrs.size()));
    for (const auto &entry : attrs) {
        Push32(item, static_cast<uint32_t>(entry.attribute()));
        Push16(item, CHARSET_UTF_8);
        Push16(item, static_cast<uint16_t>(entry.value().size()));
        PushBytes(item, reinterpret_cast<const uint8_t *>(entry.value().data()), entry.value().size());
    }
    PatchItemLength(item);
    return item;
}

std::vector<uint8_t> Frame::BuildSetBrowsedPlayerParams(
    uint16_t uidCounter, uint32_t numOfItems, const std::string &rootFolder)
{
    std::vector<uint8_t> params;
    Push16(params, uidCounter);
    Push32(params, numOfItems);
    PushString16(params, rootFolder);
    return params;
}

std::vector<uint8_t> Frame::BuildTotalNumberOfItemsParams(uint16_t uidCounter, uint32_t numOfItems)
{
    std::vector<uint8_t> params;
    Push16(params, uidCounter);
    Push32(params, numOfItems);
    return params;
}
}  // namespace tg
}  // namespace avrcp
}  // namespace bluetooth
