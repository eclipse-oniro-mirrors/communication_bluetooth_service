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

#ifndef BTSTACK_PROFILE_AVRCP_AVRCP_TG_SERVICE_H
#define BTSTACK_PROFILE_AVRCP_AVRCP_TG_SERVICE_H

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "avctp.h"
#include "avrcp_channel.h"
#include "avrcp_tg_packet.h"
#include "hardware/avrcp/avrcp.h"
#include "hardware/avrcp/avrcp_common.h"
#include "packet.h"

namespace bluetooth {
namespace avrcp {
namespace tg {
constexpr uint32_t DEFAULT_TG_FEATURES = 0x0001 |
                                         0x0002 |
                                         0x0010 |
                                         0x0040 |
                                         0x0100 |
                                         (0x01 << 16) |
                                         (0x01 << 17) |
                                         (0x01 << 18) |
                                         (0x01 << 23);

constexpr uint16_t TG_CONTROL_MTU = 512;
constexpr uint16_t TG_BROWSE_MTU = 335;

constexpr uint16_t TG_PLAYER_ID = 0x0001;

constexpr char DEFAULT_IMAGE_HANDLE[] = "0000001";

constexpr uint16_t UID_COUNTER_MAX = 0xFFFF;
constexpr uint16_t UID_COUNTER_MIN = 0x0001;

constexpr size_t BROWSE_UID_MAP_MAX = 512;

/**
 * Thread safety: ServiceInterface and MediaCallbacks entry points may be called
 * from any thread; they Post work onto the AvrcpChannel worker thread, where
 * devices_, media_, volume_ and all per-device state are read and modified.
 * AvrcpChannelHandler callbacks (OnAvctChannelEvent/OnAvctMessage) and
 * MediaInterface/VolumeInterface callbacks also land on that worker thread via
 * Post before touching shared state. PostTask() is the same thread hop;
 * GetConnIdByAddr() only reads devices_ and must be called from the worker.
 */
class AvrcpTgService final : public ServiceInterface, public MediaCallbacks, public AvrcpChannelHandler {
public:
    static AvrcpTgService &GetInstance();

    void Init(MediaInterface *mediaInterface, VolumeInterface *volumeInterface) override;
    void RegisterBipServer(int psm) override;
    void UnregisterBipServer() override;
    bool ConnectDevice(const RawAddress &bdaddr) override;
    bool DisconnectDevice(const RawAddress &bdaddr) override;
    void SetBipClientStatus(const RawAddress &bdaddr, bool connected) override;
    bool Cleanup() override;

    using VolumeFallback = std::function<void(uint8_t volume)>;
    void SetVolumeFallback(VolumeFallback fallback);

private:
    AvrcpTgService() = default;
    ~AvrcpTgService() override = default;

    enum DeviceState : uint8_t { DEV_CONNECTING = 0, DEV_CONNECTED, DEV_DISCONNECTING };

    struct Device {
        RawAddress addr;
        uint8_t connId = 0xFF;
        uint8_t state = DEV_CONNECTING;
        bool browseConnected = false;
        bool hasBipClient = false;
        std::map<uint8_t, uint8_t> notifications;
        uint64_t browseUidCounter = 0;
        std::map<std::string, uint64_t> browseUids;
        std::map<uint64_t, std::string> browseMediaIds;
        uint8_t playState = static_cast<uint8_t>(PlayState::PAUSED);
        uint64_t trackUid = 0;
        uint32_t position = 0;
        uint32_t duration = 0;
        uint8_t cachedVolume = 0;
        uint16_t uidCounter = 0;
        std::string imageHandle = DEFAULT_IMAGE_HANDLE;
        std::vector<uint8_t> settingValues = {0x01, 0x01, 0x01};
    };

    using Task = std::function<void()>;

    void Post(Task task);

    void OnAvctChannelEvent(uint8_t connId, uint8_t event, uint16_t result,
        const RawAddress &addr) override;
    void OnAvctMessage(uint8_t connId, uint8_t label, uint8_t cr, uint8_t chType,
        const std::vector<uint8_t> &payload) override;

    void HandleConnectInd(uint8_t connId, const RawAddress &addr);
    void HandleConnectCfm(uint8_t connId, uint16_t result, const RawAddress &addr);
    void HandleDisconnectEvt(uint8_t connId, uint8_t event, const RawAddress &addr);
    void HandleBrowseConnectEvt(uint8_t connId, uint8_t event, bool connected);
    void RegisterVolumeCallback(const RawAddress &addr);

    bool HandleEnable();
    void HandleDisable();
    void HandleControlCommand(Device &dev, uint8_t label, const std::vector<uint8_t> &payload);
    void HandleBrowseCommand(Device &dev, uint8_t label, const std::vector<uint8_t> &payload);

    void HandlePassThrough(Device &dev, uint8_t label, uint8_t opId, uint8_t opState);
    void HandleUnitInfo(Device &dev, uint8_t label);
    void HandleSubUnitInfo(Device &dev, uint8_t label);
    void HandleVendorCommand(Device &dev, uint8_t label, const VendorCommand &cmd);
    void HandleUnsupportedVendorPdu(Device &dev, uint8_t label, const VendorCommand &cmd);
    void HandleGetCapabilities(Device &dev, uint8_t label, const VendorCommand &cmd);
    void HandleGetElementAttributes(Device &dev, uint8_t label, const VendorCommand &cmd);
    void HandleGetPlayStatus(Device &dev, uint8_t label);
    void HandleRegisterNotification(Device &dev, uint8_t label, const VendorCommand &cmd);
    void HandleSetAbsoluteVolume(Device &dev, uint8_t label, const VendorCommand &cmd);
    void HandleSetAddressedPlayer(Device &dev, uint8_t label, const VendorCommand &cmd);
    void HandlePlayItem(Device &dev, uint8_t label, const VendorCommand &cmd, bool toNowPlaying);
    void HandleListPlayerAppAttributes(Device &dev, uint8_t label);
    void HandleListPlayerAppValues(Device &dev, uint8_t label, const VendorCommand &cmd);
    void HandleGetCurrentPlayerAppValue(Device &dev, uint8_t label);
    void HandleSetPlayerAppValue(Device &dev, uint8_t label, const VendorCommand &cmd);

    void HandleSetBrowsedPlayer(Device &dev, uint8_t label, const BrowseCommand &cmd);
    void HandleGetFolderItems(Device &dev, uint8_t label, const BrowseCommand &cmd, bool totalOnly);
    void HandleChangePath(Device &dev, uint8_t label);
    void HandleGetItemAttributes(Device &dev, uint8_t label);
    std::vector<uint8_t> BuildFolderItemsBytes(Device &dev, const std::vector<ListItem> &items);
    void HandleGetFolderItemsResult(uint8_t connId, const RawAddress &addr, uint8_t label,
        const BrowseCommand &cmd, bool totalOnly, uint32_t startItem, uint64_t itemCount, bool invalidRange,
        const std::vector<ListItem> &items);
    void HandleGetElementAttributesResult(uint8_t connId, const RawAddress &addr, uint8_t label,
        const SongInfo &info, const std::vector<uint32_t> &requestedAttrs);
    bool ParsePlayerAppSettings(Device &dev, uint8_t label, const VendorCommand &cmd, bool &hasRepeat,
        bool &hasShuffle, bool &hasEq, uint8_t &repeatMode, uint8_t &shuffleMode, uint8_t &eqMode);
    void HandleSetPlayerAppValueResult(uint8_t connId, const RawAddress &addr, uint8_t label, bool hasRepeat,
        bool hasShuffle, uint8_t repeatMode, uint8_t shuffleMode, uint8_t curShuffle, uint8_t curRepeat);
    bool ApplyPlayerSettings(Device &dev, const std::vector<PlayerAttribute> &attributes,
        const std::vector<uint8_t> &values);

    void SendControl(Device &dev, uint8_t label, Packet *pkt);
    void SendBrowse(Device &dev, uint8_t label, Packet *pkt);
    void SendVendor(Device &dev, uint8_t label, uint8_t code, uint8_t pduId, const std::vector<uint8_t> &params);
    void SendBrowsePdu(Device &dev, uint8_t label, uint8_t pduId, const std::vector<uint8_t> &params);

    uint64_t AllocateBrowseUid(Device &dev, const std::string &mediaId);
    std::string ResolveBrowseMediaId(const Device &dev, uint64_t uid) const;
    static std::string FormatBrowseAddress(uint64_t uid);

    void NotifyDevice(Device &dev, uint8_t eventId, const NotifyValue &value);
    NotifyValue MakeNotifyValue(const Device &dev) const;
    void NotifyVolumeChangedToAddr(const RawAddress &addr, int8_t volume);
    void NotifyAllDevices(Event event);
    void NotifyTrackChanged();
    static uint64_t MakeTrackUid(const std::string &mediaId);
    void UpdateTrackUidFromSongInfo(const SongInfo &info);
    void ApplyTrackInfoToDevice(Device &dev, const SongInfo &info);
    void SyncDeviceMediaState(uint8_t connId, const RawAddress &addr);
    void RefreshPlayStatus();
    std::set<AttributeEntry> NormalizeAttributes(const SongInfo &info, const Device &dev) const;

    Device *FindDeviceByConnId(uint8_t connId);
    Device *FindDeviceByAddr(const RawAddress &addr);

public:
    void PostTask(std::function<void()> task);
    uint8_t GetConnIdByAddr(const RawAddress &addr) const;

private:
    void SendMediaUpdate(bool trackChanged, bool playState, bool queue) override;
    void SendFolderUpdate(bool availablePlayers, bool addressedPlayers, bool uidsChanged) override;
    void SendActiveDeviceChanged(const RawAddress &address) override;

    // Not a MediaCallbacks virtual override: the sibling bluetooth repo's
    // MediaCallbacks (hardware/avrcp/avrcp.h) declares no SendPlayerSettingsChanged;
    // this is a local notification entry used by the player-settings change path.
    void SendPlayerSettingsChanged(std::vector<PlayerAttribute> attributes, std::vector<uint8_t> values);
    void HandleQueueUpdate();
    void HandleTrackChangedUpdate(bool playState);

    MediaInterface *media_ = nullptr;
    VolumeInterface *volume_ = nullptr;
    VolumeFallback volumeFallback_ = nullptr;

    bool enabled_ = false;
    uint16_t bipPsm_ = 0;
    // Owned exclusively by AvrcpTgService; all reads/writes happen on the AvrcpChannel
    // dispatcher thread (guard code paths with Post() from external threads).
    std::map<uint8_t, std::unique_ptr<Device>> devices_;

    std::vector<uint8_t> settingAttrs_ = {0x01, 0x02, 0x03};
};

}  // namespace tg
}  // namespace avrcp
}  // namespace bluetooth

#endif
