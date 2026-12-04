/*
 * Copyright (C) 2021 Huawei Device Co., Ltd.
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

#ifndef BTM_ACL_H
#define BTM_ACL_H

#include "btstack.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void BtmInitAcl();
void BtmCloseAcl();
void BtmStartAcl();
void BtmStopAcl();

int BtmGetAclHandleByAddress(const BtAddr *addr, uint16_t *handle);
int BtmGetLeAclHandleByAddress(const BtAddr *addr, uint16_t *handle);
int BtmGetAclAddressByHandle(const uint16_t handle, BtAddr *addr);

void BtmCloseAclConnectionByTransport(uint8_t transport);

int BtmStartAutoConnection();
int BtmStopAutoConnection();

/* Unit D test hooks (create-command-family fallback lock). Only for the unit
 * tests: production code touches the latch exclusively through
 * BtmLeCreateMaybeLockExt. */
bool BtmIsLeCreateExtOnlyForTest(void);
void BtmSetLeCreateExtOnlyForTest(bool extOnly);
void BtmResetLeCreateExtOnlyForTest(void);

/* Malformed Command_Complete for LE_Create_Connection (no return parameters per
 * Vol 4 Part E 7.8.12): carries the full watcher semantics (latch gate before the
 * peer-addr-type marker is consumed, guarded retry). With this handler installed
 * the hci layer no longer funnels the refusal to the connection-complete watcher,
 * so this path is the primary one for CC-form controllers. When firmware fires
 * both events for one rejection, only the retry slot flag is duplicate-safe; the
 * later event's 0x0C teardown branch would destroy the CONNECTING record and
 * whitelist entry the retry lives on (race registered: needs firmware
 * double-fire evidence before a pending-retry-aware gate is added). */
void BtmNotifyLeCreateCmdStatus(uint8_t status);

#ifdef __cplusplus
}
#endif

#endif