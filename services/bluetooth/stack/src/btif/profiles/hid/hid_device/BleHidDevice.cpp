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
#define LOG_TAG "bt_stack_hid_device"
#endif

#include "BleHidDevice.h"

#include <cstdlib>
#include <cstring>

#include <string>
#include <utility>
#include <vector>

#include "btif/common/bt_log_addr.h"
#include "btif/profiles/gatt/gatt_internal.h"
#include "btm.h"
#include "gap_le_if.h"
#include "hid_common.h"
#include "hardware/bt_gatt_server.h"
#include "log.h"
#include "securec.h"

/* Defined in btif/entry/btif_entry.cpp; the stack_interface headers do not declare it. */
extern "C" const btgatt_server_interface_t *get_gatt_server_interface(void);

namespace OHOS {
namespace bluetooth {

namespace {

/* HOGP (HID over GATT Profile) application UUID. */
constexpr uint16_t HID_DEV_HOGP_APP_UUID = 0x1812;

/* GATT service / characteristic / descriptor UUIDs (Bluetooth Assigned Numbers). */
constexpr uint16_t HID_DEV_SVC_HID = 0x1812;        /* Human Interface Device service */
constexpr uint16_t HID_DEV_CHAR_REPORT_MAP = 0x2A4B;  /* Report Map characteristic. */
constexpr uint16_t HID_DEV_CHAR_REPORT = 0x2A4D;
constexpr uint16_t HID_DEV_DESC_REPORT_REF = 0x2908; /* Report Reference descriptor. */
constexpr uint16_t HID_DEV_CHAR_HID_INFO = 0x2A4A;
constexpr uint16_t HID_DEV_CHAR_HID_CTRL_PT = 0x2A4C;
constexpr uint16_t HID_DEV_CHAR_PROTOCOL_MODE = 0x2A4E;
constexpr uint16_t HID_DEV_DESC_CCCD = 0x2902;
constexpr uint16_t HID_DEV_SVC_BATTERY = 0x180F;    /* Battery service */
constexpr uint16_t HID_DEV_CHAR_BATTERY_LEVEL = 0x2A19;

/* GATT characteristic properties (Core Spec Vol 3, Part G). */
constexpr uint8_t GATT_PROP_READ = 0x02;
constexpr uint8_t GATT_PROP_WRITE_NO_RSP = 0x04;
constexpr uint8_t GATT_PROP_WRITE = 0x08;
constexpr uint8_t GATT_PROP_NOTIFY = 0x10;

/* Plain permissions: the GATT permission bridge drops encryption/MITM bits;
 * HOGP link encryption is tracked separately. */
constexpr uint16_t GATT_PERM_READ = 0x0001;
constexpr uint16_t GATT_PERM_WRITE = 0x0010;

/* GAP Appearance values (Bluetooth Assigned Numbers). */
constexpr uint16_t HID_DEV_APPEARANCE_GENERIC = 0x03C0;
constexpr uint16_t HID_DEV_APPEARANCE_KEYBOARD = 0x03C1;
constexpr uint16_t HID_DEV_APPEARANCE_MOUSE = 0x03C2;

/* Attribute values served from gatt_.staticValues (the GATT database carries none). */

constexpr uint8_t HID_DEV_INFO_BCD_HID_LO = 0x11;
constexpr uint8_t HID_DEV_INFO_BCD_HID_HI = 0x01;
constexpr uint8_t HID_DEV_INFO_COUNTRY = 0x00;
constexpr uint8_t HID_DEV_INFO_FLAGS = 0x02;
constexpr uint8_t HID_DEV_REPORT_REF_ID = 0x00;
constexpr uint8_t HID_DEV_REPORT_REF_TYPE_INPUT = static_cast<uint8_t>(BTHD_REPORT_TYPE_INPUT);
constexpr uint8_t HID_DEV_REPORT_REF_TYPE_OUTPUT = static_cast<uint8_t>(BTHD_REPORT_TYPE_OUTPUT);
constexpr uint8_t HID_DEV_BATTERY_DEFAULT = 100;
constexpr uint16_t HID_DEV_CCCD_NOTIFY_BIT = 0x0001;
constexpr uint16_t HID_DEV_UINT16_HIGH_BYTE_SHIFT = 8;
constexpr uint8_t HID_DEV_MOUSE_REPORT_LEN = 3;
constexpr uint8_t HID_DEV_INPUT_REPORT_LEN = 8;
constexpr size_t HID_DEV_SERVICE_ELEMENT_COUNT = 13;
constexpr int HID_DEV_GATT_SUCCESS = 0;
constexpr uint8_t HID_DEV_CCCD_OFF = 0x00;
constexpr size_t HID_DEV_CCCD_LEN = 2;
/* ATT error: Invalid Attribute Value Length. */
constexpr uint8_t HID_DEV_ATT_INVALID_ATTRIBUTE_VALUE_LENGTH = 0x0D;
/* ATT error: Value Not Allowed. */
constexpr uint8_t HID_DEV_ATT_VALUE_NOT_ALLOWED = 0x13;
/* HID Control Point values. */
constexpr uint8_t HID_DEV_CTRL_POINT_SUSPEND = 0x00;
constexpr uint8_t HID_DEV_CTRL_POINT_EXIT_SUSPEND = 0x01;
constexpr uint16_t HID_DEV_MTU_DEFAULT = 23;
constexpr uint16_t HID_DEV_ATT_NOTIFY_OVERHEAD = 3;
constexpr uint8_t HID_DEV_PROTOCOL_MODE_BOOT = 0x00;
constexpr uint8_t HID_DEV_PROTOCOL_MODE_REPORT = 0x01;

/* Advertising data element layout: [length][type][payload]. */
constexpr uint8_t HID_DEV_AD_LEN_FLAGS = 2;
constexpr uint8_t HID_DEV_AD_LEN_UUID16 = 3;
constexpr uint8_t HID_DEV_AD_LEN_APPEARANCE = 3;
constexpr uint8_t HID_DEV_AD_TYPE_FLAGS = 0x01;
constexpr uint8_t HID_DEV_AD_FLAGS_LE_GENERAL_DISCOVERABLE = 0x06;
constexpr uint8_t HID_DEV_AD_TYPE_UUID16_COMPLETE = 0x03;
constexpr uint8_t HID_DEV_AD_TYPE_APPEARANCE = 0x19;
constexpr uint8_t HID_DEV_AD_TYPE_NAME_COMPLETE = 0x09;
constexpr uint8_t HID_DEV_AD_TYPE_NAME_SHORT = 0x08;
constexpr size_t HID_DEV_AD_NAME_HEADER_LEN = 2;
constexpr char HID_DEV_LE_NAME[] = "OpenHarmony-hid-device";

/* Advertising interval 100~160ms (unit 0.625ms). */
constexpr uint16_t HID_DEV_ADV_INTERVAL_MIN = 0x00A0;
constexpr uint16_t HID_DEV_ADV_INTERVAL_MAX = 0x0100;

/* Single extended advertising set with legacy PDU. */
constexpr uint8_t HID_DEV_EX_ADV_HANDLE = 0x00;
/* Connectable + Scannable + Legacy PDU (ADV_IND). */
constexpr uint16_t HID_DEV_EX_ADV_PROPERTIES = 0x0013;
constexpr int8_t HID_DEV_EX_ADV_TX_POWER = 0x00;       /* 0 dBm, explicit value */
constexpr uint8_t HID_DEV_ADV_DATA_OP_COMPLETE = 0x03;
constexpr uint8_t HID_DEV_ADV_FRAG_PREF = GAP_CONTROLLER_SHOULD_NOT_FRAGMENT;

/* HID report descriptor item encoding (HID 1.11 section 6.2.2). */
constexpr uint8_t HID_DEV_REPORT_ITEM_LONG_PREFIX = 0xFE;
constexpr uint8_t HID_DEV_REPORT_ITEM_LONG_HEADER_LEN = 2;
constexpr uint8_t HID_DEV_REPORT_ITEM_SIZE_MASK = 0x03;
constexpr uint8_t HID_DEV_REPORT_ITEM_SIZE_CODE_4 = 0x03;
constexpr uint8_t HID_DEV_REPORT_ITEM_SIZE_MAX = 4;
constexpr uint8_t HID_DEV_REPORT_ITEM_TYPE_SHIFT = 2;
constexpr uint8_t HID_DEV_REPORT_ITEM_TYPE_MASK = 0x03;
constexpr uint8_t HID_DEV_REPORT_ITEM_TAG_SHIFT = 4;
constexpr uint8_t HID_DEV_REPORT_ITEM_TYPE_MAIN = 0x00;
constexpr uint8_t HID_DEV_REPORT_ITEM_TYPE_GLOBAL = 0x01;
constexpr uint8_t HID_DEV_REPORT_ITEM_TAG_REPORT_SIZE = 0x07;
constexpr uint8_t HID_DEV_REPORT_ITEM_TAG_REPORT_ID = 0x08;
constexpr uint8_t HID_DEV_REPORT_ITEM_TAG_REPORT_COUNT = 0x09;
constexpr uint8_t HID_DEV_REPORT_ITEM_TAG_INPUT = 0x08;
constexpr uint8_t HID_DEV_BITS_PER_BYTE = 8;
constexpr uint8_t HID_DEV_BITS_ROUND_UP = 7;

struct HidReportParseState {
    uint16_t reportSize = 0;
    uint16_t reportCount = 0;
    uint8_t reportId = 0;
    std::map<uint8_t, uint32_t> inputBytes;
};

bool SkipHidLongItem(const std::vector<uint8_t> &descriptor, size_t &pos)
{
    if (pos + HID_DEV_REPORT_ITEM_LONG_HEADER_LEN > descriptor.size()) {
        return false;
    }
    uint8_t dataSize = descriptor[pos++];
    pos++;  /* long item tag */
    if (pos + dataSize > descriptor.size()) {
        return false;
    }
    pos += dataSize;
    return true;
}

uint32_t ReadHidItemData(const std::vector<uint8_t> &descriptor, size_t pos, uint8_t size)
{
    uint32_t data = 0;
    for (uint8_t i = 0; i < size; ++i) {
        data |= static_cast<uint32_t>(descriptor[pos + i]) << (HID_DEV_BITS_PER_BYTE * i);
    }
    return data;
}

void ApplyHidReportItem(uint8_t prefix, uint32_t data, HidReportParseState &state)
{
    uint8_t itemType =
        (prefix >> HID_DEV_REPORT_ITEM_TYPE_SHIFT) & HID_DEV_REPORT_ITEM_TYPE_MASK;
    uint8_t tag = prefix >> HID_DEV_REPORT_ITEM_TAG_SHIFT;
    if (itemType == HID_DEV_REPORT_ITEM_TYPE_GLOBAL) {
        if (tag == HID_DEV_REPORT_ITEM_TAG_REPORT_SIZE) {
            state.reportSize = static_cast<uint16_t>(data);
        } else if (tag == HID_DEV_REPORT_ITEM_TAG_REPORT_COUNT) {
            state.reportCount = static_cast<uint16_t>(data);
        } else if (tag == HID_DEV_REPORT_ITEM_TAG_REPORT_ID) {
            state.reportId = static_cast<uint8_t>(data);
        }
    } else if (itemType == HID_DEV_REPORT_ITEM_TYPE_MAIN &&
        tag == HID_DEV_REPORT_ITEM_TAG_INPUT) {
        uint32_t bits = static_cast<uint32_t>(state.reportSize) * state.reportCount;
        state.inputBytes[state.reportId] +=
            (bits + HID_DEV_BITS_ROUND_UP) / HID_DEV_BITS_PER_BYTE;
    }
}

void ApplyHidControlPointWrite(uint8_t value, bool &suspended)
{
    if (value == HID_DEV_CTRL_POINT_SUSPEND) {
        suspended = true;
    } else if (value == HID_DEV_CTRL_POINT_EXIT_SUSPEND) {
        suspended = false;
    }
}

bool IsHidProtocolModeValue(const std::vector<uint8_t> &value)
{
    return value.size() == 1 &&
        (value[0] == HID_DEV_PROTOCOL_MODE_BOOT || value[0] == HID_DEV_PROTOCOL_MODE_REPORT);
}

void SendWriteCharacteristicRsp(const btgatt_server_interface_t *gatt, int connId, int transId,
    int attrHandle, int status)
{
    btgatt_response_t rsp = {};
    rsp.attr_value.handle = static_cast<uint16_t>(attrHandle);
    if (gatt != nullptr && gatt->send_response != nullptr) {
        gatt->send_response(connId, transId, status, rsp);
    }
}

}  // namespace

BleHidDevice &BleHidDevice::GetInstance()
{
    static BleHidDevice instance;
    return instance;
}

/* ---- Helpers ----------------------------------------------------------- */

const btgatt_server_interface_t *BleHidDevice::GetGattServer()
{
    return get_gatt_server_interface();
}

bool BleHidDevice::PostTask(const std::function<void()> &task)
{
    HILOGD("post task");
    if (dispatcher_ == nullptr || !ready_.load()) {
        HILOGE("dispatcher is not running, task dropped");
        return false;
    }
    if (!dispatcher_->PostTask(task)) {
        HILOGE("post task failed, task dropped");
        return false;
    }
    return true;
}

void BleHidDevice::NotifyConnectionState(RawAddress *bdAddr, bthd_connection_state_t state)
{
    HILOGI("HID Dev NotifyConnectionState state=%{public}d", state);
    if (app_.callbacks != nullptr && app_.callbacks->connection_state_cb != nullptr) {
        app_.callbacks->connection_state_cb(bdAddr, state);
    }
}

uint16_t BleHidDevice::FindHandleByUuid(const std::vector<btgatt_db_element_t> &service, uint16_t uuid16)
{
    for (const auto &elem : service) {
        if (elem.uuid.Is16Bit() && elem.uuid.As16Bit() == uuid16) {
            return elem.attribute_handle;
        }
    }
    return 0;
}

/* ---- GATT server callbacks -------------------------------------------- */

const btgatt_server_callbacks_t &BleHidDevice::GetServerCallbacks()
{
    static const btgatt_server_callbacks_t kCallbacks = {
        RegisterServerCb,
        ConnectionCb,
        ServiceAddedCb,
        ServiceStoppedCb,
        ServiceDeletedCb,
        RequestReadCharacteristicCb,
        RequestReadDescriptorCb,
        RequestWriteCharacteristicCb,
        RequestWriteDescriptorCb,
        RequestExecWriteCb,
        ResponseConfirmationCb,
        IndicationSentCb,
        CongestionCb,
        MtuChangedCb,
        PhyUpdatedCb,
        ConnUpdatedCb,
    };
    return kCallbacks;
}

btgatt_server_callbacks_t BleHidDevice::GetPrevServerCallbacks() const
{
    return prevCallbacks_;
}

void BleHidDevice::RegisterServerCb(int status, int serverIf, const ::bluetooth::Uuid &appUuid)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    const bool own = dev.registering_.load() && appUuid.Is16Bit() &&
        appUuid.As16Bit() == HID_DEV_HOGP_APP_UUID;
    if (!own) {
        const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
        if (prev.register_server_cb != nullptr) {
            prev.register_server_cb(status, serverIf, appUuid);
        }
        return;
    }
    HILOGI("HID Dev register_server_cb status=%{public}d server_if=%{public}d",
        status, serverIf);
    if (dev.dispatcher_ == nullptr) {
        HILOGE("HID Dev register_server_cb no dispatcher");
        return;
    }
    if (!dev.dispatcher_->PostTaskAndWait([&dev, status, serverIf]() {
            dev.HandleRegisterServer(status, serverIf);
        })) {
        HILOGE("HID Dev register_server task dropped");
    }
}

void BleHidDevice::HandleRegisterServer(int status, int serverIf)
{
    if (status == HID_DEV_GATT_SUCCESS) {
        session_.serverIf = serverIf;
        ownerServerIf_.store(serverIf);
    }
}

void BleHidDevice::ConnectionCb(int connId, int serverIf, int connected, const RawAddress &bda, int reason)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (serverIf != dev.ownerServerIf_.load()) {
        const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
        if (prev.connection_cb != nullptr) {
            prev.connection_cb(connId, serverIf, connected, bda, reason);
        }
        return;
    }
    /* Publish the owner before enqueueing so immediate callbacks route to HID. */
    bool ownerMatched = false;
    if (connected != 0 && connId != 0 && dev.registered_.load()) {
        int expected = 0;
        (void)dev.ownerConnId_.compare_exchange_strong(expected, connId);
    } else if (connected == 0 && connId != 0) {
        /* Clear the published owner so a reconnect can publish immediately. */
        int expected = connId;
        ownerMatched = dev.ownerConnId_.compare_exchange_strong(expected, 0);
    }
    if (!dev.PostTask([connId, serverIf, connected, bda, reason, ownerMatched]() {
            BleHidDevice::GetInstance().HandleConnection(connId, serverIf, connected, bda, reason, ownerMatched);
        })) {
        HILOGE("HID Dev connection_cb dropped conn_id=%{public}d", connId);
    }
}

void BleHidDevice::RejectConnection(const RawAddress &bda, int connId)
{
    /* Undo a publish done for this rejected link; an active owner is untouched. */
    int expected = connId;
    (void)ownerConnId_.compare_exchange_strong(expected, 0);
    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt != nullptr && gatt->disconnect != nullptr) {
        (void)gatt->disconnect(session_.serverIf, bda, connId);
    }
}

void BleHidDevice::HandleConnection(int connId, int serverIf, int connected, const RawAddress &bda, int reason,
    bool ownerMatched)
{
    HILOGI("HID Dev connection_cb conn_id=%{public}d server_if=%{public}d connected=%{public}d "
        "reason=%{public}d addr=%{public}s",
        connId, serverIf, connected, reason, BtLogAnonAddr(bda.ToString()).c_str());
    if (serverIf != session_.serverIf) {
        return;
    }
    if (connected != 0) {
        if (!app_.registered) {
            /* An in-flight connect may complete after UnregisterApp: never accept it. */
            HILOGW("HID Dev reject connection while app not registered conn_id=%{public}d", connId);
            RejectConnection(bda, connId);
            return;
        }
        const bool busyConnected = session_.state == BTHD_CONN_STATE_CONNECTED &&
            session_.connId != 0 && session_.connId != connId;
        /* While an outgoing connect is in flight, only its own peer may open. */
        const bool busyConnecting = session_.state == BTHD_CONN_STATE_CONNECTING && bda != session_.peer;
        if (busyConnected || busyConnecting) {
            /* Reject a connection that is not our active or in-flight link. */
            HILOGW("HID Dev reject second connection state=%{public}d conn_id=%{public}d addr=%{public}s",
                static_cast<int>(session_.state), connId, BtLogAnonAddr(bda.ToString()).c_str());
            RejectConnection(bda, connId);
            return;
        }
        session_.connId = connId;
        session_.peer = bda;
        session_.state = BTHD_CONN_STATE_CONNECTED;
        app_.suspended = false;
        session_.mtu = HID_DEV_MTU_DEFAULT;
        ownerConnId_.store(connId);
        NotifyConnectionState(&session_.peer, BTHD_CONN_STATE_CONNECTED);
    } else {
        if (!(ownerMatched && session_.connId == 0) &&
            connId != session_.connId && connId != ownerConnId_.load()) {
            /* Disconnect of a non-active link. */
            return;
        }
        session_.connId = 0;
        ownerConnId_.store(0);
        session_.state = BTHD_CONN_STATE_DISCONNECTED;
        session_.reportCccdValue = 0;
        app_.suspended = false;
        RawAddress peer = session_.peer;
        NotifyConnectionState(&peer, BTHD_CONN_STATE_DISCONNECTED);
    }
}

void BleHidDevice::ServiceAddedCb(int status, int serverIf, std::vector<btgatt_db_element_t> service)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (serverIf != dev.ownerServerIf_.load()) {
        const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
        if (prev.service_added_cb != nullptr) {
            prev.service_added_cb(status, serverIf, std::move(service));
        }
        return;
    }
    if (!dev.PostTask([status, serverIf, service = std::move(service)]() {
            BleHidDevice::GetInstance().HandleServiceAdded(status, serverIf, service);
        })) {
        HILOGE("HID Dev service_added_cb dropped server_if=%{public}d", serverIf);
    }
}

void BleHidDevice::HandleServiceAdded(int status, int serverIf,
    const std::vector<btgatt_db_element_t> &service)
{
    HILOGI("HID Dev service_added_cb status=%{public}d elements=%{public}zu", status, service.size());
    if (status != HID_DEV_GATT_SUCCESS || serverIf != session_.serverIf) {
        return;
    }
    gatt_.handles.service = service.empty() ? 0 : service[0].attribute_handle;
    gatt_.handles.reportMap = FindHandleByUuid(service, HID_DEV_CHAR_REPORT_MAP);
    gatt_.handles.hidInfo = FindHandleByUuid(service, HID_DEV_CHAR_HID_INFO);
    gatt_.handles.hidCtrlPt = FindHandleByUuid(service, HID_DEV_CHAR_HID_CTRL_PT);
    gatt_.handles.protocolMode = FindHandleByUuid(service, HID_DEV_CHAR_PROTOCOL_MODE);
    gatt_.handles.batteryLevel = FindHandleByUuid(service, HID_DEV_CHAR_BATTERY_LEVEL);
    /* First CCCD belongs to the Input Report. */
    gatt_.handles.reportCccd = FindHandleByUuid(service, HID_DEV_DESC_CCCD);

    /* Two Report characteristics (0x2A4D): Input added first, Output second. */
    gatt_.handles.reportInput = 0;
    gatt_.handles.reportOutput = 0;
    for (const auto &elem : service) {
        if (elem.type == BTGATT_DB_CHARACTERISTIC && elem.uuid.Is16Bit() &&
            elem.uuid.As16Bit() == HID_DEV_CHAR_REPORT) {
            if (gatt_.handles.reportInput == 0) {
                gatt_.handles.reportInput = elem.attribute_handle;
            } else {
                gatt_.handles.reportOutput = elem.attribute_handle;
            }
        }
    }
    BuildStaticValues(service);
    HILOGI("HID Dev handles: service=%{public}04x report_map=%{public}04x report(in)=%{public}04x "
        "report(out)=%{public}04x hid_info=%{public}04x ctrl_pt=%{public}04x proto=%{public}04x "
        "battery=%{public}04x cccd=%{public}04x",
        gatt_.handles.service, gatt_.handles.reportMap, gatt_.handles.reportInput, gatt_.handles.reportOutput,
        gatt_.handles.hidInfo, gatt_.handles.hidCtrlPt, gatt_.handles.protocolMode, gatt_.handles.batteryLevel,
        gatt_.handles.reportCccd);
}

/* Attribute values served on read (dispatcher thread only). */
void BleHidDevice::BuildStaticValues(const std::vector<btgatt_db_element_t> &service)
{
    gatt_.staticValues.clear();
    gatt_.reportIdByHandle.clear();
    gatt_.cccdHandles.clear();
    int reportRefIndex = 0;
    uint16_t lastReportHandle = 0;
    for (const auto &elem : service) {
        if (!elem.uuid.Is16Bit()) {
            continue;
        }
        switch (elem.uuid.As16Bit()) {
            case HID_DEV_CHAR_PROTOCOL_MODE:
                gatt_.staticValues[elem.attribute_handle] = { app_.protocolMode };
                break;
            case HID_DEV_CHAR_HID_INFO:
                gatt_.staticValues[elem.attribute_handle] = { HID_DEV_INFO_BCD_HID_LO, HID_DEV_INFO_BCD_HID_HI,
                    HID_DEV_INFO_COUNTRY, HID_DEV_INFO_FLAGS };
                break;
            case HID_DEV_CHAR_REPORT_MAP:
                gatt_.staticValues[elem.attribute_handle] = app_.descriptor;
                break;
            case HID_DEV_CHAR_REPORT:
                lastReportHandle = elem.attribute_handle;
                break;
            case HID_DEV_DESC_REPORT_REF: {
                uint8_t reportType = (reportRefIndex++ == 0)
                    ? HID_DEV_REPORT_REF_TYPE_INPUT : HID_DEV_REPORT_REF_TYPE_OUTPUT;
                gatt_.staticValues[elem.attribute_handle] = { HID_DEV_REPORT_REF_ID, reportType };
                if (lastReportHandle != 0) {
                    gatt_.reportIdByHandle[lastReportHandle] = HID_DEV_REPORT_REF_ID;
                }
                break;
            }
            case HID_DEV_DESC_CCCD:
                gatt_.staticValues[elem.attribute_handle] = { HID_DEV_CCCD_OFF, HID_DEV_CCCD_OFF };
                gatt_.cccdHandles.insert(static_cast<uint16_t>(elem.attribute_handle));
                break;
            case HID_DEV_CHAR_BATTERY_LEVEL:
                gatt_.staticValues[elem.attribute_handle] = { HID_DEV_BATTERY_DEFAULT };
                break;
            default:
                break;
        }
    }
}

uint8_t BleHidDevice::GetReportIdForHandle(uint16_t handle) const
{
    auto it = gatt_.reportIdByHandle.find(handle);
    return (it != gatt_.reportIdByHandle.end()) ? it->second : HID_DEV_REPORT_REF_ID;
}

/* Compute Input report length from the report descriptor. */
uint16_t BleHidDevice::GetInitialInputReportLength() const
{
    HidReportParseState state;
    size_t pos = 0;
    while (pos < app_.descriptor.size()) {
        uint8_t prefix = app_.descriptor[pos++];
        if (prefix == HID_DEV_REPORT_ITEM_LONG_PREFIX) {
            if (!SkipHidLongItem(app_.descriptor, pos)) {
                break;
            }
            continue;
        }
        uint8_t size = prefix & HID_DEV_REPORT_ITEM_SIZE_MASK;
        if (size == HID_DEV_REPORT_ITEM_SIZE_CODE_4) {
            size = HID_DEV_REPORT_ITEM_SIZE_MAX;
        }
        if (pos + size > app_.descriptor.size()) {
            break;
        }
        uint32_t data = ReadHidItemData(app_.descriptor, pos, size);
        pos += size;
        ApplyHidReportItem(prefix, data, state);
    }
    uint16_t len = 0;
    auto it = state.inputBytes.find(HID_DEV_REPORT_REF_ID);
    if (it != state.inputBytes.end() && it->second > 0) {
        len = static_cast<uint16_t>(it->second);
    } else {
        len = (app_.subclass == HID_DEV_SUBCLASS_POINTING) ? HID_DEV_MOUSE_REPORT_LEN
                                                              : HID_DEV_INPUT_REPORT_LEN;
    }
    if (len == 0) {
        len = HID_DEV_INPUT_REPORT_LEN;
    }
    if (len > BTGATT_MAX_ATTR_LEN) {
        len = BTGATT_MAX_ATTR_LEN;
    }
    return len;
}

/* Reply from the requested offset; long reads are paged by offset. */
void BleHidDevice::SendReadResponse(int connId, int transId, int attrHandle, int offset, bool isLong)
{
    btgatt_response_t rsp = {};
    rsp.attr_value.handle = static_cast<uint16_t>(attrHandle);
    rsp.attr_value.offset = static_cast<uint16_t>(offset);
    rsp.attr_value.len = 0;
    auto it = gatt_.staticValues.find(rsp.attr_value.handle);
    if (it != gatt_.staticValues.end() && offset >= 0) {
        size_t start = static_cast<size_t>(offset);
        if (start < it->second.size()) {
            size_t len = it->second.size() - start;
            if (len > BTGATT_MAX_ATTR_LEN) {
                len = BTGATT_MAX_ATTR_LEN;
            }
            if (memcpy_s(rsp.attr_value.value, sizeof(rsp.attr_value.value),
                it->second.data() + start, len) == EOK) {
                rsp.attr_value.len = static_cast<uint16_t>(len);
            }
        }
    }
    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt != nullptr && gatt->send_response != nullptr) {
        gatt->send_response(connId, transId, 0, rsp);
    }
    HILOGI("HID Dev read answered conn_id=%{public}d handle=0x%{public}04x offset=%{public}d len=%{public}u "
        "long=%{public}d", connId, attrHandle, offset, rsp.attr_value.len, static_cast<int>(isLong));
}

void BleHidDevice::RequestReadCharacteristicCb(int connId, int transId, const RawAddress &bda,
    int attrHandle, int offset, bool isLong)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (connId != dev.ownerConnId_.load()) {
        const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
        if (prev.request_read_characteristic_cb != nullptr) {
            prev.request_read_characteristic_cb(connId, transId, bda, attrHandle, offset, isLong);
        }
        return;
    }
    if (!dev.PostTask([connId, transId, bda, attrHandle, offset, isLong]() {
            BleHidDevice::GetInstance().HandleReadCharacteristic(
                connId, transId, bda, attrHandle, offset, isLong);
        })) {
        HILOGE("HID Dev read characteristic task dropped conn_id=%{public}d", connId);
    }
}

void BleHidDevice::HandleReadCharacteristic(int connId, int transId, const RawAddress &bda,
    int attrHandle, int offset, bool isLong)
{
    HILOGI("HID Dev read characteristic conn_id=%{public}d trans_id=%{public}d peer=%{public}s "
        "handle=0x%{public}04x offset=%{public}d is_long=%{public}d",
        connId, transId, BtLogAnonAddr(bda.ToString()).c_str(), attrHandle, offset,
        static_cast<int>(isLong));
    if (connId != session_.connId) {
        return;
    }
    SendReadResponse(connId, transId, attrHandle, offset, isLong);
}

void BleHidDevice::RequestReadDescriptorCb(int connId, int transId, const RawAddress &bda,
    int attrHandle, int offset, bool isLong)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (connId != dev.ownerConnId_.load()) {
        const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
        if (prev.request_read_descriptor_cb != nullptr) {
            prev.request_read_descriptor_cb(connId, transId, bda, attrHandle, offset, isLong);
        }
        return;
    }
    if (!dev.PostTask([connId, transId, bda, attrHandle, offset, isLong]() {
            BleHidDevice::GetInstance().HandleReadDescriptor(
                connId, transId, bda, attrHandle, offset, isLong);
        })) {
        HILOGE("HID Dev read descriptor task dropped conn_id=%{public}d", connId);
    }
}

void BleHidDevice::HandleReadDescriptor(int connId, int transId, const RawAddress &bda,
    int attrHandle, int offset, bool isLong)
{
    HILOGI("HID Dev read descriptor conn_id=%{public}d trans_id=%{public}d peer=%{public}s "
        "handle=0x%{public}04x offset=%{public}d is_long=%{public}d",
        connId, transId, BtLogAnonAddr(bda.ToString()).c_str(), attrHandle, offset,
        static_cast<int>(isLong));
    if (connId != session_.connId) {
        return;
    }
    SendReadResponse(connId, transId, attrHandle, offset, isLong);
}

void BleHidDevice::RequestWriteCharacteristicCb(int connId, int transId, const RawAddress &bda,
    int attrHandle, int offset, bool needRsp, bool isPrep, std::vector<uint8_t> value)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (connId != dev.ownerConnId_.load()) {
        const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
        if (prev.request_write_characteristic_cb != nullptr) {
            prev.request_write_characteristic_cb(connId, transId, bda, attrHandle, offset, needRsp,
                isPrep, std::move(value));
        }
        return;
    }
    if (!dev.PostTask([connId, transId, bda, attrHandle, offset, needRsp, isPrep,
        value = std::move(value)]() mutable {
            BleHidDevice::GetInstance().HandleWriteCharacteristic(
                connId, transId, bda, attrHandle, offset, needRsp, isPrep, std::move(value));
        })) {
        HILOGE("HID Dev write characteristic task dropped conn_id=%{public}d", connId);
    }
}

void BleHidDevice::HandleWriteCharacteristic(int connId, int transId, const RawAddress &bda,
    int attrHandle, int offset, bool needRsp, bool isPrep, std::vector<uint8_t> value)
{
    (void)bda;
    (void)offset;
    (void)isPrep;
    HILOGI("HID Dev write characteristic conn_id=%{public}d handle=0x%{public}04x need_rsp=%{public}d "
        "len=%{public}zu", connId, attrHandle, needRsp, value.size());
    if (connId != session_.connId) {
        return;
    }
    const bool isOutput = (attrHandle == gatt_.handles.reportOutput);
    const bool isProtocol = (attrHandle == gatt_.handles.protocolMode);
    const bool isCtrlPt = (attrHandle == gatt_.handles.hidCtrlPt);
    bool protocolInvalid = false;
    uint8_t reportId = 0;
    uint8_t ctrlValue = 0;
    if (isProtocol) {
        if (IsHidProtocolModeValue(value)) {
            app_.protocolMode = value[0];
            gatt_.staticValues[gatt_.handles.protocolMode] = { value[0] };
        } else {
            protocolInvalid = true;
        }
    } else if (isCtrlPt && !value.empty()) {
        ctrlValue = value[0];
        ApplyHidControlPointWrite(ctrlValue, app_.suspended);
    } else if (isOutput) {
        reportId = GetReportIdForHandle(static_cast<uint16_t>(attrHandle));
    }

    if (isOutput) {
        if (app_.callbacks != nullptr && app_.callbacks->set_report_cb != nullptr) {
            app_.callbacks->set_report_cb(
                BTHD_REPORT_TYPE_OUTPUT, reportId, static_cast<uint16_t>(value.size()), value.data());
        }
    } else if (isProtocol) {
        if (protocolInvalid) {
            HILOGW("HID Dev invalid protocol mode write len=%{public}zu", value.size());
        } else if (app_.callbacks != nullptr && app_.callbacks->set_protocol_cb != nullptr) {
            app_.callbacks->set_protocol_cb(value[0]);
        }
    } else if (isCtrlPt) {
        HILOGI("HID Dev control point value=0x%{public}02x", ctrlValue);
    }

    if (needRsp) {
        const int status = protocolInvalid ? HID_DEV_ATT_VALUE_NOT_ALLOWED : 0;
        SendWriteCharacteristicRsp(GetGattServer(), connId, transId, attrHandle, status);
    }
}

void BleHidDevice::RequestWriteDescriptorCb(int connId, int transId, const RawAddress &bda,
    int attrHandle, int offset, bool needRsp, bool isPrep, std::vector<uint8_t> value)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (connId != dev.ownerConnId_.load()) {
        const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
        if (prev.request_write_descriptor_cb != nullptr) {
            prev.request_write_descriptor_cb(connId, transId, bda, attrHandle, offset, needRsp,
                isPrep, std::move(value));
        }
        return;
    }
    if (!dev.PostTask([connId, transId, bda, attrHandle, offset, needRsp, isPrep,
        value = std::move(value)]() mutable {
            BleHidDevice::GetInstance().HandleWriteDescriptor(
                connId, transId, bda, attrHandle, offset, needRsp, isPrep, std::move(value));
        })) {
        HILOGE("HID Dev write descriptor task dropped conn_id=%{public}d", connId);
    }
}

bool BleHidDevice::ApplyCccdWrite(int attrHandle, const std::vector<uint8_t> &value, bool &invalid,
    uint16_t &reportLen)
{
    invalid = false;
    reportLen = 0;
    if (gatt_.cccdHandles.find(static_cast<uint16_t>(attrHandle)) == gatt_.cccdHandles.end()) {
        return false;
    }
    if (value.size() < HID_DEV_CCCD_LEN) {
        /* CCCD is 16 bits; shorter write is invalid. */
        HILOGW("HID Dev CCCD write too short handle=0x%{public}04x len=%{public}zu", attrHandle, value.size());
        invalid = true;
        return false;
    }
    const uint16_t cccd = static_cast<uint16_t>(value[0]) |
        (static_cast<uint16_t>(value[1]) << HID_DEV_UINT16_HIGH_BYTE_SHIFT);
    /* Keep read-back in sync with the accepted CCCD write (any CCCD). */
    gatt_.staticValues[static_cast<uint16_t>(attrHandle)] = { value[0], value[1] };
    if (attrHandle != gatt_.handles.reportCccd) {
        return false;
    }
    session_.reportCccdValue = cccd;
    if ((cccd & HID_DEV_CCCD_NOTIFY_BIT) == 0 || gatt_.handles.reportInput == 0) {
        return false;
    }
    /* Send an initial zero report when notifications get enabled. */
    reportLen = GetInitialInputReportLength();
    return true;
}

void BleHidDevice::HandleCccdWrite(int connId, int attrHandle, const std::vector<uint8_t> &value,
    bool &invalid)
{
    uint16_t reportLen = 0;
    if (!ApplyCccdWrite(attrHandle, value, invalid, reportLen)) {
        return;
    }
    HILOGI("HID Dev CCCD notifications enabled, sending initial %{public}u-byte report", reportLen);
    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt == nullptr || gatt->send_indication == nullptr) {
        return;
    }
    std::vector<uint8_t> initValue(reportLen, 0);
    /* confirm == 0 sends a notification. */
    bt_status_t st = gatt->send_indication(session_.serverIf, gatt_.handles.reportInput, connId, 0, initValue);
    HILOGI("HID Dev initial report sent ret=%{public}d", st);
}

void BleHidDevice::SendDescriptorWriteRsp(int connId, int transId, int attrHandle, bool needRsp,
    bool cccdInvalid)
{
    if (!needRsp) {
        if (cccdInvalid) {
            HILOGW("HID Dev CCCD write command dropped handle=0x%{public}04x", attrHandle);
        }
        return;
    }
    btgatt_response_t rsp = {};
    rsp.attr_value.handle = static_cast<uint16_t>(attrHandle);
    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt != nullptr && gatt->send_response != nullptr) {
        gatt->send_response(connId, transId, cccdInvalid ? HID_DEV_ATT_INVALID_ATTRIBUTE_VALUE_LENGTH : 0, rsp);
    }
}

void BleHidDevice::HandleWriteDescriptor(int connId, int transId, const RawAddress &bda,
    int attrHandle, int offset, bool needRsp, bool isPrep, std::vector<uint8_t> value)
{
    (void)bda;
    (void)offset;
    (void)isPrep;
    HILOGI("HID Dev write descriptor conn_id=%{public}d handle=0x%{public}04x need_rsp=%{public}d "
        "len=%{public}zu", connId, attrHandle, needRsp, value.size());
    if (connId != session_.connId) {
        return;
    }
    bool cccdInvalid = false;
    HandleCccdWrite(connId, attrHandle, value, cccdInvalid);
    SendDescriptorWriteRsp(connId, transId, attrHandle, needRsp, cccdInvalid);
}

void BleHidDevice::ServiceStoppedCb(int status, int serverIf, int srvcHandle)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (serverIf == dev.ownerServerIf_.load()) {
        return;
    }
    const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
    if (prev.service_stopped_cb != nullptr) {
        prev.service_stopped_cb(status, serverIf, srvcHandle);
    }
}

void BleHidDevice::ServiceDeletedCb(int status, int serverIf, int srvcHandle)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (serverIf == dev.ownerServerIf_.load()) {
        return;
    }
    const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
    if (prev.service_deleted_cb != nullptr) {
        prev.service_deleted_cb(status, serverIf, srvcHandle);
    }
}

void BleHidDevice::RequestExecWriteCb(int connId, int transId, const RawAddress &bda, int execWrite)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (connId == dev.ownerConnId_.load()) {
        return;
    }
    const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
    if (prev.request_exec_write_cb != nullptr) {
        prev.request_exec_write_cb(connId, transId, bda, execWrite);
    }
}

void BleHidDevice::ResponseConfirmationCb(int status, int handle)
{
    const btgatt_server_callbacks_t prev = GetInstance().GetPrevServerCallbacks();
    if (prev.response_confirmation_cb != nullptr) {
        prev.response_confirmation_cb(status, handle);
    }
}

void BleHidDevice::IndicationSentCb(int connId, int status)
{
    const btgatt_server_callbacks_t prev = GetInstance().GetPrevServerCallbacks();
    if (prev.indication_sent_cb != nullptr) {
        prev.indication_sent_cb(connId, status);
    }
}

void BleHidDevice::CongestionCb(int connId, bool congested)
{
    const btgatt_server_callbacks_t prev = GetInstance().GetPrevServerCallbacks();
    if (prev.congestion_cb != nullptr) {
        prev.congestion_cb(connId, congested);
    }
}

void BleHidDevice::MtuChangedCb(int connId, int mtu)
{
    BleHidDevice &dev = BleHidDevice::GetInstance();
    if (mtu >= HID_DEV_MTU_DEFAULT && connId == dev.ownerConnId_.load()) {
        if (!dev.PostTask([connId, mtu]() {
                BleHidDevice::GetInstance().HandleMtuChanged(connId, mtu);
            })) {
            HILOGE("HID Dev mtu changed task dropped conn_id=%{public}d", connId);
        }
    }
    const btgatt_server_callbacks_t prev = dev.GetPrevServerCallbacks();
    if (prev.mtu_changed_cb != nullptr) {
        prev.mtu_changed_cb(connId, mtu);
    }
}

void BleHidDevice::HandleMtuChanged(int connId, int mtu)
{
    if (connId == session_.connId && mtu >= HID_DEV_MTU_DEFAULT) {
        session_.mtu = static_cast<uint16_t>(mtu);
    }
}

void BleHidDevice::PhyUpdatedCb(int connId, uint8_t txPhy, uint8_t rxPhy, uint8_t status)
{
    const btgatt_server_callbacks_t prev = GetInstance().GetPrevServerCallbacks();
    if (prev.phy_updated_cb != nullptr) {
        prev.phy_updated_cb(connId, txPhy, rxPhy, status);
    }
}

void BleHidDevice::ConnUpdatedCb(int connId, uint16_t interval, uint16_t latency, uint16_t timeout, uint8_t status)
{
    const btgatt_server_callbacks_t prev = GetInstance().GetPrevServerCallbacks();
    if (prev.conn_updated_cb != nullptr) {
        prev.conn_updated_cb(connId, interval, latency, timeout, status);
    }
}

/* ---- GATT service construction ---------------------------------------- */

btgatt_db_element_t BleHidDevice::MakeElement(uint16_t &id, uint16_t uuid16,
    bt_gatt_db_attribute_type_t type, uint8_t properties, uint16_t permissions)
{
    btgatt_db_element_t element = {};
    element.id = id++;
    element.uuid = ::bluetooth::Uuid::From16Bit(uuid16);
    element.type = type;
    element.attribute_handle = 0;
    element.properties = properties;
    element.permissions = permissions;
    return element;
}

void BleHidDevice::AddHidDefinitionElements(std::vector<btgatt_db_element_t> &service, uint16_t &id)
{
    /* HID service (0x1812). */
    service.push_back(MakeElement(id, HID_DEV_SVC_HID, BTGATT_DB_PRIMARY_SERVICE, 0, 0));

    /* Protocol Mode (0x2A4E): read + write-without-response, default Report mode. */
    service.push_back(MakeElement(id, HID_DEV_CHAR_PROTOCOL_MODE, BTGATT_DB_CHARACTERISTIC,
        GATT_PROP_READ | GATT_PROP_WRITE_NO_RSP, GATT_PERM_READ | GATT_PERM_WRITE));

    /* Input Report (0x2A4D): read + notify. */
    service.push_back(MakeElement(id, HID_DEV_CHAR_REPORT, BTGATT_DB_CHARACTERISTIC,
        GATT_PROP_READ | GATT_PROP_NOTIFY, GATT_PERM_READ));

    /* Report Reference must directly follow the Input Report value. */
    service.push_back(MakeElement(id, HID_DEV_DESC_REPORT_REF, BTGATT_DB_DESCRIPTOR, 0, GATT_PERM_READ));

    /* CCCD (0x2902) for the Input Report, so the host can enable notifications. */
    service.push_back(MakeElement(id, HID_DEV_DESC_CCCD, BTGATT_DB_DESCRIPTOR, 0,
        GATT_PERM_READ | GATT_PERM_WRITE));

    /* Output Report (0x2A4D): write. Host writes LED state (output report). */
    service.push_back(MakeElement(id, HID_DEV_CHAR_REPORT, BTGATT_DB_CHARACTERISTIC,
        GATT_PROP_WRITE, GATT_PERM_WRITE));

    service.push_back(MakeElement(id, HID_DEV_DESC_REPORT_REF, BTGATT_DB_DESCRIPTOR, 0, GATT_PERM_READ));
}

void BleHidDevice::AddHidInfoElements(std::vector<btgatt_db_element_t> &service, uint16_t &id)
{
    /* Report Map (0x2A4B): read-only, value = report descriptor. */
    service.push_back(MakeElement(id, HID_DEV_CHAR_REPORT_MAP, BTGATT_DB_CHARACTERISTIC,
        GATT_PROP_READ, GATT_PERM_READ));

    /* HID Information: bcdHID=0x0111, country=0, flags=0x02. */
    service.push_back(MakeElement(id, HID_DEV_CHAR_HID_INFO, BTGATT_DB_CHARACTERISTIC,
        GATT_PROP_READ, GATT_PERM_READ));

    /* HID Control Point (0x2A4C): write-without-response. */
    service.push_back(MakeElement(id, HID_DEV_CHAR_HID_CTRL_PT, BTGATT_DB_CHARACTERISTIC,
        GATT_PROP_WRITE_NO_RSP, GATT_PERM_WRITE));
}

void BleHidDevice::AddBatteryElements(std::vector<btgatt_db_element_t> &service, uint16_t &id)
{
    /* Battery service (0x180F). */
    service.push_back(MakeElement(id, HID_DEV_SVC_BATTERY, BTGATT_DB_PRIMARY_SERVICE, 0, 0));

    /* Battery Level (0x2A19): read + notify, default 100%. */
    service.push_back(MakeElement(id, HID_DEV_CHAR_BATTERY_LEVEL, BTGATT_DB_CHARACTERISTIC,
        GATT_PROP_READ | GATT_PROP_NOTIFY, GATT_PERM_READ));

    /* CCCD (0x2902) for Battery Level notifications. */
    service.push_back(MakeElement(id, HID_DEV_DESC_CCCD, BTGATT_DB_DESCRIPTOR, 0,
        GATT_PERM_READ | GATT_PERM_WRITE));
}

bt_status_t BleHidDevice::AddHidService()
{
    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt == nullptr || gatt->add_service == nullptr) {
        HILOGE("HID Dev gatt server interface unavailable");
        return BT_STATUS_NOT_READY;
    }
    if (session_.serverIf < 0) {
        HILOGE("HID Dev server not registered yet");
        return BT_STATUS_NOT_READY;
    }

    std::vector<btgatt_db_element_t> service;
    service.reserve(HID_DEV_SERVICE_ELEMENT_COUNT);
    uint16_t id = 0;
    AddHidDefinitionElements(service, id);
    AddHidInfoElements(service, id);
    AddBatteryElements(service, id);
    HILOGI("HID Dev add_service serverIf=%{public}d elements=%{public}zu", session_.serverIf, service.size());
    return gatt->add_service(session_.serverIf, service);
}

uint16_t BleHidDevice::SubclassToAppearance(uint8_t subclass)
{
    switch (subclass) {
        case HID_DEV_SUBCLASS_KEYBOARD:
            return HID_DEV_APPEARANCE_KEYBOARD;
        case HID_DEV_SUBCLASS_POINTING:
            return HID_DEV_APPEARANCE_MOUSE;
        case HID_DEV_SUBCLASS_COMBO:
        default:
            return HID_DEV_APPEARANCE_GENERIC;
    }
}

/* Build advertising payload: Flags + HID UUID + Appearance + Name. */
size_t BleHidDevice::BuildHidAdvData(uint8_t *advData) const
{
    uint16_t appearance = SubclassToAppearance(app_.subclass);
    size_t len = 0;
    /* Flags AD: LE General Discoverable + BR/EDR Not Supported. */
    advData[len++] = HID_DEV_AD_LEN_FLAGS;
    advData[len++] = HID_DEV_AD_TYPE_FLAGS;
    advData[len++] = HID_DEV_AD_FLAGS_LE_GENERAL_DISCOVERABLE;
    /* Complete List of 16-bit Service Class UUIDs: 0x1812 (HID service). */
    advData[len++] = HID_DEV_AD_LEN_UUID16;
    advData[len++] = HID_DEV_AD_TYPE_UUID16_COMPLETE;
    advData[len++] = static_cast<uint8_t>(HID_DEV_SVC_HID);
    advData[len++] = static_cast<uint8_t>(HID_DEV_SVC_HID >> HID_DEV_UINT16_HIGH_BYTE_SHIFT);
    /* Appearance AD. */
    advData[len++] = HID_DEV_AD_LEN_APPEARANCE;
    advData[len++] = HID_DEV_AD_TYPE_APPEARANCE;
    advData[len++] = static_cast<uint8_t>(appearance);
    advData[len++] = static_cast<uint8_t>(appearance >> HID_DEV_UINT16_HIGH_BYTE_SHIFT);

    std::string name = HID_DEV_LE_NAME;
    size_t maxNameLen = (GAP_ADVERTISING_DATA_LENGTH_MAX > len + HID_DEV_AD_NAME_HEADER_LEN)
        ? (GAP_ADVERTISING_DATA_LENGTH_MAX - len - HID_DEV_AD_NAME_HEADER_LEN) : 0;
    bool complete = (name.size() <= maxNameLen);
    size_t nameLen = complete ? name.size() : maxNameLen;
    if (nameLen > 0) {
        advData[len++] = static_cast<uint8_t>(nameLen + 1);
        advData[len++] = complete ? HID_DEV_AD_TYPE_NAME_COMPLETE : HID_DEV_AD_TYPE_NAME_SHORT;
        if (memcpy_s(&advData[len], GAP_ADVERTISING_DATA_LENGTH_MAX - len, name.c_str(), nameLen) != EOK) {
            return len;
        }
        len += nameLen;
    }
    return len;
}

/* Extended-adv controllers only accept the extended command set. */
void BleHidDevice::StartHidLeAdvertising()
{
    if (BTM_IsControllerSupportLeExtendedAdvertising()) {
        StartHidLeExtendedAdvertising();
    } else {
        StartHidLeLegacyAdvertising();
    }
}

void BleHidDevice::StartHidLeLegacyAdvertising()
{
    /* Parameters and data can only be rewritten while advertising is off. */
    int ret = GAPIF_LeAdvSetEnable(0);
    if (ret != BT_SUCCESS) {
        HILOGI("HID Dev legacy adv pre-disable ret=%{public}d", ret);
    }

    GapLeAdvParam advParam = {};
    advParam.advIntervalMin = HID_DEV_ADV_INTERVAL_MIN;
    advParam.advIntervalMax = HID_DEV_ADV_INTERVAL_MAX;
    advParam.advChannelMap =
        GAP_ADVERTISING_CHANNEL_37 | GAP_ADVERTISING_CHANNEL_38 | GAP_ADVERTISING_CHANNEL_39;
    advParam.advFilterPolicy = GAP_ADVERTISING_NOT_USE_WL;
    BtAddr emptyPeerAddr = {};
    advParam.peerAddr = &emptyPeerAddr;

    ret = GAPIF_LeAdvSetParam(GAP_ADV_TYPE_CONN_UNDIR, advParam);
    if (ret != BT_SUCCESS) {
        HILOGE("HID Dev SetAdvParam failed: %{public}d", ret);
        return;
    }

    uint8_t advData[GAP_ADVERTISING_DATA_LENGTH_MAX] = {0};
    size_t len = BuildHidAdvData(advData);
    ret = GAPIF_LeAdvSetData(static_cast<uint8_t>(len), advData);
    if (ret != BT_SUCCESS) {
        HILOGE("HID Dev SetAdvData failed: %{public}d", ret);
        return;
    }

    ret = GAPIF_LeAdvSetEnable(1);
    if (ret != BT_SUCCESS) {
        HILOGE("HID Dev SetAdvEnable failed: %{public}d", ret);
        return;
    }
    HILOGI("HID Dev BLE legacy advertising started, appearance=0x%{public}04x",
        SubclassToAppearance(app_.subclass));
}

void BleHidDevice::StartHidLeExtendedAdvertising()
{
    /* Single set, legacy PDU: keeps the 31-byte legacy payload phones expect. */
    GapExAdvSet set = {};
    set.advHandle = HID_DEV_EX_ADV_HANDLE;
    (void)GAPIF_LeExAdvSetEnable(0, 1, &set);

    GapLeExAdvParam advParam = {};
    advParam.advIntervalMin = HID_DEV_ADV_INTERVAL_MIN;
    advParam.advIntervalMax = HID_DEV_ADV_INTERVAL_MAX;
    advParam.advChannelMap =
        GAP_ADVERTISING_CHANNEL_37 | GAP_ADVERTISING_CHANNEL_38 | GAP_ADVERTISING_CHANNEL_39;
    advParam.advFilterPolicy = GAP_ADVERTISING_NOT_USE_WL;
    advParam.peerAddr = nullptr;
    advParam.primaryAdvPhy = GAP_LE_PHY_1M;
    advParam.secondaryAdvPhy = GAP_LE_PHY_1M;
    advParam.secondaryAdvMaxSkip = 0;
    advParam.advSid = 0;
    advParam.scanRequestNotifyEnable = 0;

    HILOGI("HID Dev ex_adv param props=0x%{public}04x interval=%{public}u-%{public}u txPower=%{public}d "
        "phy=%{public}u/%{public}u", HID_DEV_EX_ADV_PROPERTIES, advParam.advIntervalMin,
        advParam.advIntervalMax, HID_DEV_EX_ADV_TX_POWER, advParam.primaryAdvPhy, advParam.secondaryAdvPhy);
    int ret = GAPIF_LeExAdvSetParam(
        HID_DEV_EX_ADV_HANDLE, HID_DEV_EX_ADV_PROPERTIES, HID_DEV_EX_ADV_TX_POWER, advParam);
    if (ret != BT_SUCCESS) {
        HILOGE("HID Dev ExSetAdvParam failed: %{public}d", ret);
        return;
    }

    uint8_t advData[GAP_ADVERTISING_DATA_LENGTH_MAX] = {0};
    size_t len = BuildHidAdvData(advData);
    ret = GAPIF_LeExAdvSetData(HID_DEV_EX_ADV_HANDLE, HID_DEV_ADV_DATA_OP_COMPLETE,
        HID_DEV_ADV_FRAG_PREF, static_cast<uint8_t>(len), advData);
    if (ret != BT_SUCCESS) {
        HILOGE("HID Dev ExSetAdvData failed: %{public}d", ret);
        return;
    }

    ret = GAPIF_LeExAdvSetEnable(1, 1, &set);
    if (ret != BT_SUCCESS) {
        HILOGE("HID Dev ExSetAdvEnable failed: %{public}d", ret);
        return;
    }
    HILOGI("HID Dev BLE extended advertising started, appearance=0x%{public}04x",
        SubclassToAppearance(app_.subclass));
}

void BleHidDevice::StopHidLeAdvertising()
{
    if (BTM_IsControllerSupportLeExtendedAdvertising()) {
        GapExAdvSet set = {};
        set.advHandle = HID_DEV_EX_ADV_HANDLE;
        (void)GAPIF_LeExAdvSetEnable(0, 1, &set);
    } else {
        (void)GAPIF_LeAdvSetEnable(0);
    }
    HILOGI("HID Dev BLE advertising stopped");
}

/* ---- bthd interface implementation ------------------------------------ */

BleHidDevice::AppParamSnapshot BleHidDevice::MakeAppSnapshot(const bthd_app_param_t *appParam)
{
    AppParamSnapshot snap;
    if (appParam == nullptr) {
        return snap;
    }
    snap.subclass = appParam->subclass;
    if (appParam->desc_list != nullptr && appParam->desc_list_len > 0) {
        snap.descriptor.assign(appParam->desc_list, appParam->desc_list + appParam->desc_list_len);
    }
    return snap;
}

bt_status_t BleHidDevice::Init(bthd_callbacks_t *callbacks)
{
    if (callbacks == nullptr) {
        HILOGE("HdInit invalid callbacks");
        return BT_STATUS_PARM_INVALID;
    }
    if (ready_.load()) {
        HILOGE("HdInit already initialized");
        return BT_STATUS_BUSY;
    }
    if (dispatcher_ == nullptr) {
        dispatcher_ = std::make_unique<utility::Dispatcher>("hid_device-dispatcher");
    }
    dispatcher_->Initialize();
    if (!dispatcher_->PostTaskAndWait([this, callbacks]() {
            app_.callbacks = callbacks;
            app_.initialized = true;
            ready_ = true;
        })) {
        HILOGE("HdInit dispatcher start task dropped");
        dispatcher_->Uninitialize();
        return BT_STATUS_FAIL;
    }

    /* Interpose GATT server callbacks, keeping framework table for chaining. */
    prevCallbacks_ = BtifGetGattServerCallbacksRawSnapshot();
    registering_ = true;
    BtifGattOverrideServerCallbacks(&GetServerCallbacks());
    const btgatt_server_interface_t *gatt = GetGattServer();
    bt_status_t status = BT_STATUS_NOT_READY;
    if (gatt != nullptr && gatt->register_server != nullptr) {
        status = gatt->register_server(::bluetooth::Uuid::From16Bit(HID_DEV_HOGP_APP_UUID), false);
    }
    registering_ = false;
    if (status != BT_STATUS_SUCCESS) {
        HILOGE("HdInit register_server failed status=%{public}d", status);
        ready_ = false;
        BtifGattOverrideServerCallbacks(nullptr);
        dispatcher_->Uninitialize();
        CleanupTask();
        return status;
    }
    return BT_STATUS_SUCCESS;
}

void BleHidDevice::Cleanup()
{
    HILOGI("HdCleanup enter");
    ready_ = false;
    BtifGattOverrideServerCallbacks(nullptr);
    if (dispatcher_ != nullptr) {
        dispatcher_->Uninitialize();
    }
    CleanupTask();
    HILOGI("HdCleanup done");
}

void BleHidDevice::CleanupTask()
{
    if (!app_.initialized) {
        return;
    }
    app_.initialized = false;
    app_.registered = false;
    registered_.store(false);
    int serverIf = session_.serverIf;
    session_.serverIf = -1;
    ownerServerIf_.store(-1);
    ownerConnId_.store(0);
    session_.connId = 0;
    session_.state = BTHD_CONN_STATE_DISCONNECTED;
    app_.protocolMode = HID_DEV_PROTOCOL_MODE_REPORT;
    app_.subclass = 0;
    gatt_.handles.service = 0;
    gatt_.handles.reportMap = 0;
    gatt_.handles.reportInput = 0;
    gatt_.handles.reportOutput = 0;
    gatt_.handles.hidInfo = 0;
    gatt_.handles.hidCtrlPt = 0;
    gatt_.handles.protocolMode = 0;
    gatt_.handles.batteryLevel = 0;
    gatt_.handles.reportCccd = 0;
    gatt_.reportIdByHandle.clear();
    gatt_.staticValues.clear();
    app_.descriptor.clear();
    app_.callbacks = nullptr;
    session_.reportCccdValue = 0;
    app_.suspended = false;
    session_.mtu = HID_DEV_MTU_DEFAULT;
    StopHidLeAdvertising();
    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt != nullptr && gatt->unregister_server != nullptr && serverIf >= 0) {
        int result = gatt->unregister_server(serverIf);
        if (result != 0) {
            HILOGE("HdCleanup unregister_server failed result=%{public}d serverIf=%{public}d", result, serverIf);
        }
    }
}

bt_status_t BleHidDevice::RegisterApp(bthd_app_param_t *appParam, bthd_qos_param_t *inQos,
    bthd_qos_param_t *outQos)
{
    (void)inQos;
    (void)outQos;
    HILOGI("HdRegisterApp enter");
    if (dispatcher_ == nullptr || !ready_.load()) {
        HILOGE("HdRegisterApp not initialized");
        return BT_STATUS_NOT_READY;
    }

    /* Log the report descriptor. */
    if (appParam == nullptr) {
        HILOGI("HdRegisterApp appParam :  is null");
        return BT_STATUS_PARM_INVALID;
    } else if (appParam->desc_list == nullptr || appParam->desc_list_len <= 0) {
        HILOGI("HdRegisterApp desc_list: empty (len=%{public}d)", appParam->desc_list_len);
        return BT_STATUS_PARM_INVALID;
    } else {
        HILOGI("HdRegisterApp desc_list len=%{public}d", appParam->desc_list_len);
    }

    AppParamSnapshot snap = MakeAppSnapshot(appParam);
    bt_status_t ret = BT_STATUS_FAIL;
    if (!dispatcher_->PostTaskAndWait([this, &snap, &ret]() {
            ret = RegisterAppTask(snap);
        })) {
        HILOGE("HdRegisterApp task dropped: dispatcher stopped");
        return BT_STATUS_NOT_READY;
    }
    return ret;
}

bt_status_t BleHidDevice::RegisterAppTask(const AppParamSnapshot &snap)
{
    if (!app_.initialized || app_.callbacks == nullptr) {
        HILOGE("HdRegisterApp not initialized");
        return BT_STATUS_NOT_READY;
    }
    if (app_.registered) {
        HILOGE("HdRegisterApp already registered");
        return BT_STATUS_BUSY;
    }
    app_.registered = true;
    registered_.store(true);
    app_.subclass = snap.subclass;
    app_.protocolMode = HID_DEV_PROTOCOL_MODE_REPORT;
    app_.suspended = false;
    app_.descriptor = snap.descriptor;

    /* Add the HID service to the server registered by Init. */
    bt_status_t status = AddHidService();
    if (status != BT_STATUS_SUCCESS) {
        HILOGE("HdRegisterApp add HID service failed");
        app_.registered = false;
        registered_.store(false);
        app_.descriptor.clear();
        app_.subclass = 0;
        app_.protocolMode = HID_DEV_PROTOCOL_MODE_REPORT;
        return status;
    }
    StartHidLeAdvertising();
    if (app_.callbacks != nullptr && app_.callbacks->application_state_cb != nullptr) {
        app_.callbacks->application_state_cb(nullptr, BTHD_APP_STATE_REGISTERED);
    }
    HILOGI("HdRegisterApp success subclass=0x%{public}x", app_.subclass);
    return BT_STATUS_SUCCESS;
}

bt_status_t BleHidDevice::UnregisterApp()
{
    if (dispatcher_ == nullptr || !ready_.load()) {
        return BT_STATUS_SUCCESS;
    }
    bt_status_t ret = BT_STATUS_SUCCESS;
    if (!dispatcher_->PostTaskAndWait([this, &ret]() {
            ret = UnregisterAppTask();
        })) {
        HILOGE("HdUnregisterApp task dropped: dispatcher stopped");
        return BT_STATUS_NOT_READY;
    }
    HILOGI("HdUnregisterApp result=%{public}d", ret);
    return ret;
}

void BleHidDevice::DisconnectActiveSession(int serverIf)
{
    if (session_.state == BTHD_CONN_STATE_DISCONNECTED && session_.connId == 0) {
        return;
    }
    /* Disconnect the stale peer so the next connection starts clean. */
    const int connId = session_.connId;
    RawAddress peer = session_.peer;
    session_.connId = 0;
    session_.peer = RawAddress::kEmpty;
    session_.state = BTHD_CONN_STATE_DISCONNECTED;
    session_.mtu = HID_DEV_MTU_DEFAULT;
    ownerConnId_.store(0);
    const btgatt_server_interface_t *server = GetGattServer();
    if (connId > 0 && server != nullptr && server->disconnect != nullptr) {
        int result = server->disconnect(serverIf, peer, connId);
        HILOGI("HdUnregisterApp disconnect result=%{public}d connId=%{public}d", result, connId);
    }
    NotifyConnectionState(&peer, BTHD_CONN_STATE_DISCONNECTED);
}

void BleHidDevice::ResetHidGattState()
{
    gatt_.handles = {};
    gatt_.reportIdByHandle.clear();
    gatt_.staticValues.clear();
    gatt_.cccdHandles.clear();
    session_.reportCccdValue = 0;
    app_.protocolMode = HID_DEV_PROTOCOL_MODE_REPORT;
    app_.subclass = 0;
    app_.descriptor.clear();
    app_.suspended = false;
}

bt_status_t BleHidDevice::DeleteHidService(int serverIf, uint16_t serviceHandle)
{
    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt == nullptr || gatt->delete_service == nullptr || serverIf < 0 || serviceHandle == 0) {
        return BT_STATUS_SUCCESS;
    }
    int result = gatt->delete_service(serverIf, serviceHandle);
    HILOGI("HdUnregisterApp delete_service result=%{public}d serverIf=%{public}d handle=%{public}04x",
        result, serverIf, serviceHandle);
    if (result != 0) {
        HILOGE("HdUnregisterApp delete_service failed result=%{public}d", result);
        return BT_STATUS_FAIL;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t BleHidDevice::UnregisterAppTask()
{
    if (!app_.registered) {
        return BT_STATUS_SUCCESS;
    }
    const int serverIf = session_.serverIf;
    const uint16_t serviceHandle = gatt_.handles.service;
    bthd_callbacks_t *callbacks = app_.callbacks;
    app_.registered = false;
    registered_.store(false);
    StopHidLeAdvertising();
    DisconnectActiveSession(serverIf);
    ResetHidGattState();
    /* UnregisterApp deletes only the HID service; server belongs to Init/Cleanup. */
    bt_status_t ret = DeleteHidService(serverIf, serviceHandle);
    if (callbacks != nullptr && callbacks->application_state_cb != nullptr) {
        callbacks->application_state_cb(nullptr, BTHD_APP_STATE_NOT_REGISTERED);
    }
    return ret;
}

bt_status_t BleHidDevice::Connect(RawAddress *bdAddr)
{
    HILOGI("HdConnect enter");
    if (bdAddr == nullptr) {
        HILOGE("HdConnect invalid bdAddr");
        return BT_STATUS_PARM_INVALID;
    }
    if (dispatcher_ == nullptr || !ready_.load()) {
        HILOGE("HdConnect not initialized");
        return BT_STATUS_NOT_READY;
    }
    RawAddress peer = *bdAddr;
    bt_status_t ret = BT_STATUS_FAIL;
    if (!dispatcher_->PostTaskAndWait([this, &peer, &ret]() {
            ret = ConnectTask(peer);
        })) {
        HILOGE("HdConnect task dropped: dispatcher stopped");
        return BT_STATUS_NOT_READY;
    }
    return ret;
}

bt_status_t BleHidDevice::ConnectTask(const RawAddress &bdAddr)
{
    if (session_.serverIf < 0) {
        HILOGE("HdConnect server not registered");
        return BT_STATUS_NOT_READY;
    }
    session_.peer = bdAddr;
    session_.state = BTHD_CONN_STATE_CONNECTING;
    NotifyConnectionState(&session_.peer, BTHD_CONN_STATE_CONNECTING);

    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt == nullptr || gatt->connect == nullptr) {
        if (session_.state == BTHD_CONN_STATE_CONNECTING) {
            session_.state = BTHD_CONN_STATE_DISCONNECTED;
        }
        NotifyConnectionState(&session_.peer, BTHD_CONN_STATE_DISCONNECTED);
        return BT_STATUS_FAIL;
    }
    bt_status_t status = gatt->connect(session_.serverIf, session_.peer, true, GATT_TRANSPORT_LE);
    if (status != BT_STATUS_SUCCESS) {
        HILOGE("HdConnect gatt connect failed status=%{public}d", status);
        if (session_.state == BTHD_CONN_STATE_CONNECTING) {
            session_.state = BTHD_CONN_STATE_DISCONNECTED;
        }
        /* Report DISCONNECTED when connect fails. */
        NotifyConnectionState(&session_.peer, BTHD_CONN_STATE_DISCONNECTED);
        return status;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t BleHidDevice::Disconnect()
{
    HILOGI("HdDisconnect enter");
    if (dispatcher_ == nullptr || !ready_.load()) {
        return BT_STATUS_SUCCESS;
    }
    if (!PostTask([this]() {
            (void)DisconnectTask();
        })) {
        HILOGE("HdDisconnect task dropped: dispatcher stopped");
        return BT_STATUS_NOT_READY;
    }
    return BT_STATUS_SUCCESS;
}

bt_status_t BleHidDevice::DisconnectTask()
{
    int serverIf = session_.serverIf;
    int connId = session_.connId;
    RawAddress peer = session_.peer;
    session_.connId = 0;
    session_.state = BTHD_CONN_STATE_DISCONNECTED;
    session_.reportCccdValue = 0;
    app_.suspended = false;
    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt != nullptr && gatt->disconnect != nullptr && connId > 0) {
        int result = gatt->disconnect(serverIf, peer, connId);
        HILOGI("result=%{public}d serverIf=%{public}d connId=%{public}d peer=%{public}s",
            result, serverIf, connId, BtLogAnonAddr(peer.ToString()).c_str());
        if (result != 0) {
            HILOGE("HdDisconnect gatt disconnect failed result=%{public}d", result);
            ownerConnId_.store(0);
            NotifyConnectionState(&peer, BTHD_CONN_STATE_DISCONNECTED);
        }
    }
    /* DISCONNECTED is reported by ConnectionCb. */
    return BT_STATUS_SUCCESS;
}

bt_status_t BleHidDevice::SendReport(bthd_report_type_t type, uint8_t id, uint16_t len, uint8_t *pData)
{
    if (type != BTHD_REPORT_TYPE_INPUT && type != BTHD_REPORT_TYPE_INTRDATA) {
        HILOGW("HdSendReport unsupported report type=%{public}d", type);
        return BT_STATUS_UNSUPPORTED;
    }
    if (id != 0) {
        /* Single unnumbered input report (ID 0). */
        HILOGE("HdSendReport unsupported report id=%{public}u: single unnumbered report only", id);
        return BT_STATUS_PARM_INVALID;
    }
    if (pData == nullptr && len > 0) {
        HILOGE("HdSendReport invalid pData");
        return BT_STATUS_PARM_INVALID;
    }
    if (dispatcher_ == nullptr || !ready_.load()) {
        HILOGE("HdSendReport not initialized");
        return BT_STATUS_NOT_READY;
    }
    std::vector<uint8_t> payload;
    if (pData != nullptr && len > 0) {
        payload.assign(pData, pData + len);
    }
    bt_status_t ret = BT_STATUS_FAIL;
    if (!dispatcher_->PostTaskAndWait([this, type, id, len, payload, &ret]() {
            ret = SendReportTask(type, id, len, payload);
        })) {
        HILOGE("HdSendReport task dropped: dispatcher stopped");
        return BT_STATUS_NOT_READY;
    }
    return ret;
}

bt_status_t BleHidDevice::SendReportTask(
    bthd_report_type_t type, uint8_t id, uint16_t len, const std::vector<uint8_t> &payload)
{
    HILOGI("HdSendReport type=%{public}d id=%{public}u len=%{public}u connId=%{public}d reportHandle=%{public}04x",
        type, id, len, session_.connId, gatt_.handles.reportInput);
    if (session_.connId <= 0 || gatt_.handles.reportInput == 0) {
        HILOGE("HdSendReport not connected or service not added connId=%{public}d reportHandle=%{public}04x",
            session_.connId, gatt_.handles.reportInput);
        return BT_STATUS_NOT_READY;
    }
    if (app_.suspended) {
        HILOGW("HdSendReport suspended connId=%{public}d", session_.connId);
        return BT_STATUS_NOT_READY;
    }
    if ((session_.reportCccdValue & HID_DEV_CCCD_NOTIFY_BIT) == 0) {
        HILOGW("HdSendReport no notify subscription connId=%{public}d", session_.connId);
        return BT_STATUS_NOT_READY;
    }

    /* Single unnumbered input report: send payload as-is. */
    const std::vector<uint8_t> &value = payload;
    if (session_.mtu <= HID_DEV_ATT_NOTIFY_OVERHEAD ||
        value.size() > static_cast<size_t>(session_.mtu - HID_DEV_ATT_NOTIFY_OVERHEAD)) {
        HILOGE("HdSendReport length=%{public}zu exceeds mtu=%{public}u", value.size(), session_.mtu);
        return BT_STATUS_FAIL;
    }

    const btgatt_server_interface_t *gatt = GetGattServer();
    if (gatt == nullptr || gatt->send_indication == nullptr) {
        return BT_STATUS_FAIL;
    }
    const size_t valueLen = value.size();
    bt_status_t status = gatt->send_indication(
        session_.serverIf, gatt_.handles.reportInput, session_.connId, 0, std::move(value));
    HILOGI("HdSendReport send_indication serverIf=%{public}d handle=%{public}04x connId=%{public}d "
           "confirm=0 valueLen=%{public}zu ret=%{public}d",
        session_.serverIf, gatt_.handles.reportInput, session_.connId, valueLen, status);
    return status;
}

bt_status_t BleHidDevice::ReportError(uint8_t error)
{
    HILOGI("HdReportError error=%{public}u", error);
    /* HOGP has no error data unit. */
    return BT_STATUS_UNSUPPORTED;
}

bt_status_t BleHidDevice::VirtualCableUnplug()
{
    HILOGI("HdVirtualCableUnplug enter");
    return Disconnect();
}
}  // namespace bluetooth
}  // namespace OHOS
