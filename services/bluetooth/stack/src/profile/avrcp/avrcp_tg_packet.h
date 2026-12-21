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

#ifndef BTSTACK_PROFILE_AVRCP_AVRCP_TG_PACKET_H
#define BTSTACK_PROFILE_AVRCP_AVRCP_TG_PACKET_H

#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "hardware/avrcp/avrcp.h"
#include "hardware/avrcp/avrcp_common.h"
#include "packet.h"

namespace bluetooth {
namespace avrcp {
namespace tg {

constexpr uint8_t AVC_SUBUNIT_TYPE = 0x09;
constexpr uint8_t AVC_SUBUNIT_ID = 0x00;
constexpr uint8_t AVC_UNIT_TYPE = 0x05;
constexpr uint8_t AVC_UNIT_ID = 0x00;

constexpr uint8_t RSP_NOT_IMPLEMENTED = 0x8;
constexpr uint8_t RSP_ACCEPTED = 0x9;
constexpr uint8_t RSP_REJECTED = 0xA;
constexpr uint8_t RSP_IN_TRANSITION = 0xB;
constexpr uint8_t RSP_STABLE = 0xC;
constexpr uint8_t RSP_CHANGED = 0xD;
constexpr uint8_t RSP_INTERIM = 0xF;

constexpr uint32_t BT_SIG_COMPANY_ID = 0x001958;
constexpr uint16_t CHARSET_UTF_8 = 0x006A;

constexpr size_t VENDOR_FIXED_OPERAND_SIZE = 7;
constexpr size_t BROWSE_FIXED_OPERAND_SIZE = 4;

constexpr uint8_t PDU_GET_CAPABILITIES = 0x10;
constexpr uint8_t PDU_LIST_PLAYER_APP_ATTRIBUTES = 0x11;
constexpr uint8_t PDU_LIST_PLAYER_APP_VALUES = 0x12;
constexpr uint8_t PDU_GET_CURRENT_PLAYER_APP_VALUE = 0x13;
constexpr uint8_t PDU_SET_PLAYER_APP_VALUE = 0x14;
constexpr uint8_t PDU_GET_ELEMENT_ATTRIBUTES = 0x20;
constexpr uint8_t PDU_GET_PLAY_STATUS = 0x30;
constexpr uint8_t PDU_REGISTER_NOTIFICATION = 0x31;
constexpr uint8_t PDU_REQUEST_CONTINUING_RESPONSE = 0x40;
constexpr uint8_t PDU_ABORT_CONTINUING_RESPONSE = 0x41;
constexpr uint8_t PDU_SET_ABSOLUTE_VOLUME = 0x50;
constexpr uint8_t PDU_SET_ADDRESSED_PLAYER = 0x60;
constexpr uint8_t PDU_SET_BROWSED_PLAYER = 0x70;
constexpr uint8_t PDU_GET_FOLDER_ITEMS = 0x71;
constexpr uint8_t PDU_CHANGE_PATH = 0x72;
constexpr uint8_t PDU_GET_ITEM_ATTRIBUTES = 0x73;
constexpr uint8_t PDU_PLAY_ITEM = 0x74;
constexpr uint8_t PDU_GET_TOTAL_NUMBER_OF_ITEMS = 0x75;
constexpr uint8_t PDU_ADD_TO_NOW_PLAYING = 0x90;
constexpr uint8_t PDU_GENERAL_REJECT = 0xA0;

enum class PlayerAttribute : uint8_t {
    EQUALIZER = 0x01,
    REPEAT = 0x02,
    SHUFFLE = 0x03,
    SCAN = 0x04,
};

struct VendorCommand {
    uint8_t pduId = 0;
    uint8_t packetType = 0;
    std::vector<uint8_t> params;
};

struct BrowseCommand {
    uint8_t pduId = 0;
    uint8_t packetType = 0;
    std::vector<uint8_t> params;
};

struct NotifyValue {
    uint8_t playState = 0;
    uint64_t uid = 0;
    uint32_t position = 0;
    uint8_t volume = 0;
    uint16_t playerId = 1;
    uint16_t uidCounter = 0;
    std::vector<uint8_t> settings;
    std::vector<uint8_t> settingValues;
};

class Frame final {
public:
    Frame() = delete;

    static bool ParseControlCommand(const std::vector<uint8_t> &payload, uint8_t &opcode, VendorCommand &vendor,
        uint8_t &passOpId, uint8_t &passOpState);

    static bool ParseBrowseCommand(const std::vector<uint8_t> &payload, BrowseCommand &browse);

    static Packet *MakePassThroughResponse(uint8_t responseCode, uint8_t opId, uint8_t opState);
    static Packet *MakeUnitInfoResponse();
    static Packet *MakeSubUnitInfoResponse();
    static Packet *MakeVendorResponse(uint8_t responseCode, uint8_t pduId, const std::vector<uint8_t> &params);
    static Packet *MakeVendorAccepted(uint8_t pduId);
    static Packet *MakeVendorRejected(uint8_t pduId, uint8_t status);

    static Packet *MakeBrowseResponse(uint8_t pduId, const std::vector<uint8_t> &params);
    static Packet *MakeBrowseRejected(uint8_t pduId, uint8_t status);

    static std::vector<uint8_t> BuildGetCapabilitiesParams(
        bool withCompanyIds, const std::vector<uint8_t> &events);
    static std::vector<uint8_t> BuildAttributesParams(const std::set<AttributeEntry> &attrs);
    static std::vector<uint8_t> BuildPlayStatusParams(uint32_t length, uint32_t position, uint8_t state);
    static std::vector<uint8_t> BuildNotifyParams(uint8_t eventId, const NotifyValue &value);
    static std::vector<uint8_t> BuildSetAbsoluteVolumeParams(uint8_t volume);
    static std::vector<uint8_t> BuildPlayerSettingsList(const std::vector<uint8_t> &items);
    static std::vector<uint8_t> BuildPlayerSettingsCurrent(
        const std::vector<uint8_t> &attributes, const std::vector<uint8_t> &values);

    static std::vector<uint8_t> BuildGetFolderItemsParams(
        uint16_t uidCounter, const std::vector<uint8_t> &items);
    static std::vector<uint8_t> BuildMediaPlayerItem(
        uint16_t playerId, const std::string &name, bool browsable);
    static std::vector<uint8_t> BuildFolderItem(
        uint64_t uid, uint8_t folderType, bool playable, const std::string &name);
    static std::vector<uint8_t> BuildMediaElementItem(
        uint64_t uid, const std::string &name, const std::set<AttributeEntry> &attrs);
    static std::vector<uint8_t> BuildSetBrowsedPlayerParams(
        uint16_t uidCounter, uint32_t numOfItems, const std::string &rootFolder);
    static std::vector<uint8_t> BuildTotalNumberOfItemsParams(uint16_t uidCounter, uint32_t numOfItems);

    static void Push8(std::vector<uint8_t> &out, uint8_t v);
    static void Push16(std::vector<uint8_t> &out, uint16_t v);
    static void Push24(std::vector<uint8_t> &out, uint32_t v);
    static void Push32(std::vector<uint8_t> &out, uint32_t v);
    static void Push64(std::vector<uint8_t> &out, uint64_t v);
    static void PushBytes(std::vector<uint8_t> &out, const uint8_t *data, size_t len);
    static void PushString16(std::vector<uint8_t> &out, const std::string &str);
};
}  // namespace tg
}  // namespace avrcp
}  // namespace bluetooth

#endif  // BTSTACK_PROFILE_AVRCP_AVRCP_TG_PACKET_H
