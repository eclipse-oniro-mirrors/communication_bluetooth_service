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

#include "btif/profiles/hid/hid.h"
#include "btif/profiles/profile_interfaces.h"

#include "btif/core/core_pairing_manager.h"
#include "gap_comm.h"
#include "log.h"

/* HID Device transport is selected at build time: BR/EDR or BLE (HOGP). */
#ifdef BT_HID_DEVICE_TRANSPORT_BLE
#include "BleHidDevice.h"
#define BTIF_HID_DEVICE_IMPL BleHidDevice
#else
#include "BrHidDevice.h"
#define BTIF_HID_DEVICE_IMPL BrHidDevice
#endif

namespace {

using namespace OHOS::bluetooth;

#ifdef BT_HID_DEVICE_TRANSPORT_BLE
constexpr bool HID_DEVICE_USES_BLE = true;

/* NoInputNoOutput IO capability: HID devices pair without display/keypad. */
uint8_t HidDeviceSubclassToIoCapability(uint8_t subclass)
{
    (void)subclass;
    return static_cast<uint8_t>(GAP_IO_NOINPUTNOOUTPUT);
}
#else
constexpr bool HID_DEVICE_USES_BLE = false;
#endif

#ifdef BT_HID_DEVICE_TRANSPORT_BLE
CorePairingManager::LeIoCapabilityState g_hidSavedIoCapability {};
bool g_hidSavedIoCapabilityValid = false;
uint8_t g_hidAppliedIoCapability = 0;
uint32_t g_hidAppliedIoGeneration = 0;
#endif

void ApplyHidDeviceIoCapability(const bthd_app_param_t* appParam)
{
#ifdef BT_HID_DEVICE_TRANSPORT_BLE
    uint8_t subclass = (appParam != nullptr) ? appParam->subclass : 0;
    uint8_t ioCapability = HidDeviceSubclassToIoCapability(subclass);
    if (!g_hidSavedIoCapabilityValid) {
        g_hidSavedIoCapability = CorePairingManager::GetLeIoCapabilityState();
        g_hidSavedIoCapabilityValid = true;
    }
    CorePairingManager::LeIoCapabilityState applied = CorePairingManager::SetLeIoCapability(ioCapability);
    g_hidAppliedIoCapability = applied.ioCapability;
    g_hidAppliedIoGeneration = applied.generation;
    HILOGI("HdRegisterApp subclass=0x%{public}02x ioCapability=%{public}u", subclass, ioCapability);
#else
    (void)appParam;
#endif
}

void RestoreHidDeviceIoCapability()
{
#ifdef BT_HID_DEVICE_TRANSPORT_BLE
    if (g_hidSavedIoCapabilityValid) {
        /* Restore only if the policy is still the exact value we applied. */
        CorePairingManager::LeIoCapabilityState current = CorePairingManager::GetLeIoCapabilityState();
        if (current.valid && current.ioCapability == g_hidAppliedIoCapability &&
            current.generation == g_hidAppliedIoGeneration) {
            CorePairingManager::RestoreLeIoCapability(g_hidSavedIoCapability);
        } else {
            HILOGW("skip LE io capability restore: current=%{public}u valid=%{public}d applied=%{public}u",
                current.ioCapability, current.valid ? 1 : 0, g_hidAppliedIoCapability);
        }
        g_hidSavedIoCapabilityValid = false;
    }
#endif
}

/* btif only forwards; the profile singleton owns the state. */
bt_status_t BtifHidDeviceInit(bthd_callbacks_t* callbacks)
{
    HILOGI("HdInit transport=%{public}s", HID_DEVICE_USES_BLE ? "le" : "br/edr");
    return BTIF_HID_DEVICE_IMPL::GetInstance().Init(callbacks);
}

void BtifHidDeviceCleanup(void)
{
    BTIF_HID_DEVICE_IMPL::GetInstance().Cleanup();
    RestoreHidDeviceIoCapability();
    HILOGI("HdCleanup done");
}

bt_status_t BtifHidDeviceRegisterApp(bthd_app_param_t* app_param, bthd_qos_param_t* in_qos,
    bthd_qos_param_t* out_qos)
{
    /* Apply IO capability before RegisterApp starts advertising. */
    ApplyHidDeviceIoCapability(app_param);
    bt_status_t result = BTIF_HID_DEVICE_IMPL::GetInstance().RegisterApp(app_param, in_qos, out_qos);
    if (result != BT_STATUS_SUCCESS) {
        RestoreHidDeviceIoCapability();
    }
    return result;
}

bt_status_t BtifHidDeviceUnregisterApp(void)
{
    bt_status_t result = BTIF_HID_DEVICE_IMPL::GetInstance().UnregisterApp();
    RestoreHidDeviceIoCapability();
    return result;
}

bt_status_t BtifHidDeviceConnect(RawAddress* bd_addr)
{
    return BTIF_HID_DEVICE_IMPL::GetInstance().Connect(bd_addr);
}

bt_status_t BtifHidDeviceDisconnect(void)
{
    return BTIF_HID_DEVICE_IMPL::GetInstance().Disconnect();
}

bt_status_t BtifHidDeviceSendReport(bthd_report_type_t type, uint8_t id, uint16_t len, uint8_t* p_data)
{
    return BTIF_HID_DEVICE_IMPL::GetInstance().SendReport(type, id, len, p_data);
}

bt_status_t BtifHidDeviceReportError(uint8_t error)
{
    return BTIF_HID_DEVICE_IMPL::GetInstance().ReportError(error);
}

bt_status_t BtifHidDeviceVirtualCableUnplug(void)
{
    return BTIF_HID_DEVICE_IMPL::GetInstance().VirtualCableUnplug();
}

}  // namespace

const void *ProfileInterfaces::GetHidDevice()
{
    static const bthd_interface_t table = {
        sizeof(bthd_interface_t),
        BtifHidDeviceInit,
        BtifHidDeviceCleanup,
        BtifHidDeviceRegisterApp,
        BtifHidDeviceUnregisterApp,
        BtifHidDeviceConnect,
        BtifHidDeviceDisconnect,
        BtifHidDeviceSendReport,
        BtifHidDeviceReportError,
        BtifHidDeviceVirtualCableUnplug,
    };
    return &table;
}
