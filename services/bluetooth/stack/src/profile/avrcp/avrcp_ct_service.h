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

#ifndef BTSTACK_PROFILE_AVRCP_AVRCP_CT_SERVICE_H
#define BTSTACK_PROFILE_AVRCP_AVRCP_CT_SERVICE_H

#include <atomic>
#include <functional>
#include <map>
#include <queue>
#include <string>
#include <utility>
#include <vector>

#include "hardware/bt_rc.h"

namespace bluetooth {
namespace avrcp {
namespace ct {
/**
 * Thread safety: public command/response APIs are safe to call from any thread.
 * They validate inputs synchronously and Post work onto the AvrcpChannel worker
 * thread, which serializes every access to pending_, labelInUse_, notifications_,
 * browseReady_ and pendingBrowse_, and sends AVCT messages from that thread.
 * Callbacks stored in callbacks_ are invoked from the worker thread.
 * HandleConnectionEvent/HandleResponseFrame/HandleBrowseChannelEvent are also
 * delivered on the worker thread by AvrcpChannel.
 */
class AvrcpCtService final {
public:
    static AvrcpCtService &GetInstance();

    bt_status_t Init(btrc_ctrl_callbacks_t *callbacks);
    void Cleanup();

    void HandleConnectionEvent(const RawAddress &addr, bool connected, uint8_t connId);
    void HandleResponseFrame(const RawAddress &addr, uint8_t label, uint8_t chType,
        const std::vector<uint8_t> &payload);

    bt_status_t SendPassThroughCmd(const RawAddress &addr, uint8_t keyCode, uint8_t keyState);
    bt_status_t SendGroupNavigationCmd(const RawAddress &addr, uint8_t keyCode, uint8_t keyState);
    bt_status_t SetPlayerAppSettingCmd(const RawAddress &addr, uint8_t numAttrib, uint8_t *attribIds,
        uint8_t *attribVals);
    bt_status_t PlayItemCmd(const RawAddress &addr, uint8_t scope, uint8_t *uid, uint16_t uidCounter);
    bt_status_t GetCurrentMetadataCmd(const RawAddress &addr);
    bt_status_t GetPlaybackStateCmd(const RawAddress &addr);
    bt_status_t SetAddressedPlayerCmd(const RawAddress &addr, uint16_t playerId);
    bt_status_t SetVolumeRsp(const RawAddress &addr, uint8_t absVol, uint8_t label);
    bt_status_t RegisterAbsVolRsp(const RawAddress &addr, btrc_notification_type_t rspType, uint8_t absVol,
        uint8_t label);
    bt_status_t SetAbsoluteVolume(const RawAddress &addr, uint8_t volume);

    bt_status_t GetPlayerListCmd(const RawAddress &addr, uint32_t start, uint32_t end);
    bt_status_t GetFolderListCmd(const RawAddress &addr, uint32_t start, uint32_t end);
    bt_status_t GetNowPlayingListCmd(const RawAddress &addr, uint32_t start, uint32_t end);
    bt_status_t ChangeFolderPathCmd(const RawAddress &addr, uint8_t direction, uint8_t *uid);
    bt_status_t SetBrowsedPlayerCmd(const RawAddress &addr, uint16_t playerId);
    void HandleBrowseChannelEvent(const RawAddress &addr, bool connected);

private:
    AvrcpCtService() = default;
    ~AvrcpCtService() = default;

    enum class PendingKind : uint8_t {
        PASS_THROUGH = 0,
        GROUP_NAVIGATION,
        APP_SETTING,
        PLAY_ITEM,
        NOTIFICATION,
        METADATA,
        PLAY_STATUS,
        ADDRESSED_PLAYER,
        CAPABILITIES,
        ABS_VOLUME,
        BROWSE,
    };

    struct PendingRequest {
        RawAddress addr;
        PendingKind kind = PendingKind::PASS_THROUGH;
        uint8_t keyCode = 0;
        uint8_t keyState = 0;
        int64_t timestampMs = 0;
    };

    void Post(std::function<void()> task);
    uint8_t GetConnId(const RawAddress &addr);

    uint8_t AllocLabel();
    void FreeLabel(uint8_t label);
    void SweepExpiredPending();

    bt_status_t SendCommand(const RawAddress &addr, const std::vector<uint8_t> &frame, PendingKind kind,
        uint8_t keyCode = 0, uint8_t keyState = 0);

    static std::vector<uint8_t> BuildPassThroughFrame(uint8_t keyCode, uint8_t keyState);
    static std::vector<uint8_t> BuildVendorFrame(uint8_t ctype, uint8_t pduId, const std::vector<uint8_t> &params);
    static std::vector<uint8_t> BuildGetElementAttributesParams();
    static std::vector<uint8_t> BuildRegisterNotificationParams(uint8_t eventId);
    static std::vector<uint8_t> BuildGetCapabilitiesParams(uint8_t capId);
    static std::vector<uint8_t> BuildPlayItemParams(uint8_t scope, const uint8_t *uid, uint16_t uidCounter);
    static std::vector<uint8_t> BuildSetPlayerAppSettingParams(uint8_t numAttrib, const uint8_t *attribIds,
        const uint8_t *attribVals);

    void RegisterNotification(const RawAddress &addr, uint8_t eventId);
    bool HasPendingNotification(const RawAddress &addr, uint8_t eventId);
    void ProcessCapabilitiesResponse(const RawAddress &addr, const std::vector<uint8_t> &params);

    void ProcessResponse(const RawAddress &addr, uint8_t label, const std::vector<uint8_t> &payload);
    void ProcessVendorResponse(const RawAddress &addr, PendingRequest &pending, uint8_t responseCode,
        uint8_t pduId, const std::vector<uint8_t> &params);
    void HandlePlayStatusResponse(const RawAddress &addr, bool rejected, uint8_t responseCode,
        const std::vector<uint8_t> &params);
    void HandlePlayerCommandResponse(const RawAddress &addr, uint8_t pduId, bool rejected);
    void HandleAbsVolumeResponse(uint8_t responseCode, bool rejected, const std::vector<uint8_t> &params);
    void DispatchMetadata(const RawAddress &addr, const std::vector<uint8_t> &params);
    void DispatchNotification(const RawAddress &addr, uint8_t eventId, bool changed,
        const std::vector<uint8_t> &params);
    void DispatchPlayStatusNotification(const RawAddress &addr, bool changed, const std::vector<uint8_t> &params);
    void DispatchTrackChangedNotification(const RawAddress &addr, bool changed, const std::vector<uint8_t> &params);
    void DispatchPlayPosNotification(const RawAddress &addr, const std::vector<uint8_t> &params);
    void DispatchAddrPlayerNotification(const RawAddress &addr, const std::vector<uint8_t> &params);
    void DispatchVolumeNotification(const RawAddress &addr, const std::vector<uint8_t> &params);

    static std::vector<uint8_t> BuildBrowseFrame(uint8_t pduId, const std::vector<uint8_t> &params);
    static std::vector<uint8_t> BuildBrowseFolderItemsParams(uint8_t scope, uint32_t start, uint32_t end);
    void SendBrowseCommand(const RawAddress &addr, const std::vector<uint8_t> &frame, uint8_t pduId,
        bool fromDrain = false);
    void DrainPendingBrowseQueue(const RawAddress &addr);
    void SendBrowseFrame(uint8_t connId, uint8_t label, const std::vector<uint8_t> &frame);
    void ProcessBrowseResponse(const RawAddress &addr, uint8_t label, const std::vector<uint8_t> &payload);
    void HandleBrowseResponse(const RawAddress &addr, const PendingRequest &pending, uint8_t pduId,
        const std::vector<uint8_t> &params);
    void HandleSetBrowsedPlayerRsp(const RawAddress &addr, uint8_t status, const std::vector<uint8_t> &params);
    void HandleGetFolderItemsRsp(const RawAddress &addr, uint8_t status, const std::vector<uint8_t> &params);
    void HandleChangePathRsp(const RawAddress &addr, uint8_t status, const std::vector<uint8_t> &params);
    void HandleTotalItemsRsp(const RawAddress &addr, uint8_t status, const std::vector<uint8_t> &params);
    static uint8_t ParseFolderItems(const std::vector<uint8_t> &params, btrc_folder_items_t *items,
        uint8_t maxItems);

    btrc_ctrl_callbacks_t callbacks_ {};
    std::atomic<bool> initialized_ {false};

    std::map<uint8_t, PendingRequest> pending_;
    std::map<std::string, std::vector<uint8_t>> notifications_;
    std::map<std::string, uint32_t> songLengths_;
    std::map<std::string, bool> browseReady_;
    std::map<std::string, std::queue<std::pair<std::vector<uint8_t>, uint8_t>>> pendingBrowse_;
    bool labelInUse_[16] = {};
};
}  // namespace ct
}  // namespace avrcp
}  // namespace bluetooth

#endif  // BTSTACK_PROFILE_AVRCP_AVRCP_CT_SERVICE_H
