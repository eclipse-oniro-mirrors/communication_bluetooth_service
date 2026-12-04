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

#ifndef CORE_BLE_SCAN_FILTER_INTERNAL_H
#define CORE_BLE_SCAN_FILTER_INTERNAL_H

#include <cstdint>
#include <map>
#include <set>
#include <vector>
#include <array>

#include "btif/core/core_ble_scan_filter.h"
#include "hardware/ble_scanner.h"
#include "hardware/bt_common_types.h"
#include "types/raw_address.h"

namespace bluetooth {
namespace core {

/* One HCI command of an APCF operation; param is the built vendor payload. */
struct ApcfHciCmd {
    uint8_t subcode = 0;
    std::vector<uint8_t> param;
};

/* bestEffortFrom marker: no best-effort tail in the operation. */
constexpr uint8_t APCF_BEST_EFFORT_NONE = 0xFF;

/* A serialized APCF operation: built commands plus service callbacks and the
 * bookkeeping the dispatch completion path needs (scanner-id map, DISCOVERY
 * reserved entry, 0x17 self-heal). */
struct ApcfPendingOperation {
    uint8_t filterIndex = 0;
    uint8_t clientIf = 0;
    uint8_t action = 0;
    uint8_t enableValue = 0;
    FilterParamSetupCallback paramSetupCb;
    FilterConfigCallback configCb;
    EnableCallback enableCb;
    std::vector<ApcfHciCmd> cmds;
    size_t nextCmdIndex = 0;
    /* One-shot 0x17 self-heal: compensating DELETE then re-drive original cmds. */
    bool resyncTried = false;
    bool resyncPending = false;
    uint8_t resyncOrigStatus = 0;
    std::vector<ApcfHciCmd> resyncOrigCmds;
    /* Stack-internal operation (reserved DISCOVERY entry, lamp governance):
     * exempt from the scanner-id map bookkeeping in the completion path. */
    bool internal = false;
    /* True when the op carries content-subcode commands (service Add): on
     * successful completion the filter index joins the controller-side
     * content bookkeeping. */
    bool hasContentCmds = false;
    /* First index in cmds whose failure is logged and swallowed (0xFF = none):
     * a decisive command already succeeded, so a rejected optional tail
     * command must not fail the whole operation. */
    uint8_t bestEffortFrom = APCF_BEST_EFFORT_NONE;
};

/* Encode a SET_FILTERING_PARAMETERS APCF command payload. */
std::vector<uint8_t> BuildSetFilteringParameters(uint8_t action, uint8_t filterIndex,
    const btgatt_filt_param_setup_t *filtParam);

/* Encode one service-layer filter condition as an APCF command appended to op. */
bool AppendApcfCommandToOperation(ApcfPendingOperation &op, const ApcfCommand &f);

}  // namespace core
namespace soft_filter {

/* IRK byte length (Vol 6 Part B 1.3.1 resolvable private address). */
constexpr size_t IRK_BYTE_LEN = 16;

/* Service-layer BleScanFilter "any addr type"; not HCI BLE_ADDR_PUBLIC_ID. */
constexpr uint8_t SOFT_FILTER_ADDR_TYPE_ALL = 0x02;

/* Same as BleScanFilter::DELIVERY_MODE_* / FILTER_ACTION_* (service layer). */
constexpr uint8_t DELIVERY_MODE_IMMEDIATE = 0x00;
constexpr uint8_t DELIVERY_MODE_ON_FOUND = 0x01;
constexpr uint8_t DELIVERY_MODE_BATCHED = 0x02;
constexpr uint8_t FILTER_ACTION_ADD = 0x00;
constexpr uint8_t FILTER_ACTION_DELETE = 0x01;
constexpr uint8_t FILTER_ACTION_CLEAR = 0x02;
constexpr uint8_t FILTER_INDEX_ALL = 0xFF;

bool MatchOneApcfCommand(const ApcfCommand &cmd, const RawAddress &bda, uint8_t reportAddrType,
    const uint8_t *advData, size_t advLen);

bool IrkIsPresent(const std::array<uint8_t, IRK_BYTE_LEN> &irk);

bool MatchFilterCommands(const std::vector<ApcfCommand> &cmds, const RawAddress &bda,
    uint8_t reportAddrType, const uint8_t *advData, size_t advLen);

bool PassRssiHighThres(int8_t rssi, const btgatt_filt_param_setup_t &param);

bool PassHostSoftFilterSnapshot(bool filterEnabled,
    const std::map<int, std::vector<ApcfCommand>> &hostFilters,
    const std::map<int, btgatt_filt_param_setup_t> &hostFiltParams, const RawAddress &bda,
    uint8_t reportAddrType, const uint8_t *advData, size_t advLen, int8_t rssi);

void ClearRpaResolveCache();

/**
 * Apply ParamSetup action to host soft-filter tables (no locking).
 * @param filtParam nullable; required for meaningful ADD of RSSI params
 * @param filtersMutated set true when filters/params tables were cleared/erased
 * @return BT_STATUS_SUCCESS / UNSUPPORTED / FAIL
 */
uint8_t ApplyScanFilterParamAction(uint8_t action, uint8_t filtIndex,
    const btgatt_filt_param_setup_t *filtParam,
    std::map<int, std::vector<ApcfCommand>> &hostFilters,
    std::map<int, btgatt_filt_param_setup_t> &hostFiltParams,
    std::set<uint8_t> &filterIndices, bool &filtersMutated);

/**
 * Reject Add when filterIndex == FILTER_INDEX_ALL.
 * Otherwise store the filter vector for the index; an empty vector is kept
 * and treated as match-all (no content condition).
 */
uint8_t ApplyScanFilterAdd(int filterIndex, std::vector<ApcfCommand> filters,
    std::map<int, std::vector<ApcfCommand>> &hostFilters, std::set<uint8_t> &filterIndices);

void ApplyScanFilterClear(int filtIndex,
    std::map<int, std::vector<ApcfCommand>> &hostFilters,
    std::map<int, btgatt_filt_param_setup_t> &hostFiltParams,
    std::set<uint8_t> &filterIndices);

}  // namespace soft_filter
}  // namespace bluetooth

#endif /* CORE_BLE_SCAN_FILTER_H */
