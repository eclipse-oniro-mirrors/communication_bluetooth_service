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
#define LOG_TAG "bt_stack_hid_common"
#endif

#include "hid_common.h"

#include "log.h"
#include "log_util.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {

void RawToBtAddr(const RawAddress &in, BtAddr *out, uint8_t addrType)
{
    if (out == nullptr) {
        return;
    }
    if (memcpy_s(out->addr, sizeof(out->addr), in.address, BT_ADDRESS_SIZE) != EOK) {
        HILOGE("memcpy_s failed");
        return;
    }
    out->type = addrType;
}

void RawToBtAddr(const RawAddress &in, BtAddr *out)
{
    RawToBtAddr(in, out, BT_PUBLIC_DEVICE_ADDRESS);
}

RawAddress BtAddrToRaw(const BtAddr &in)
{
    RawAddress raw {};
    if (memcpy_s(raw.address, sizeof(raw.address), in.addr, BT_ADDRESS_SIZE) != EOK) {
        HILOGE("convert address failed");
        return raw;
    }
    return raw;
}

void BtAddrToRaw(const BtAddr &in, RawAddress *out)
{
    if (out == nullptr) {
        return;
    }
    if (memcpy_s(out->address, sizeof(out->address), in.addr, BT_ADDRESS_SIZE) != EOK) {
        HILOGE("memcpy_s failed");
        return;
    }
}

std::string RawToAddrString(const RawAddress &in)
{
    BtAddr addr = {};
    if (memcpy_s(addr.addr, sizeof(addr.addr), in.address, BT_ADDRESS_SIZE) != EOK) {
        return {};
    }
    return BtAddrToString(addr);
}

}  // namespace bluetooth
}  // namespace OHOS
