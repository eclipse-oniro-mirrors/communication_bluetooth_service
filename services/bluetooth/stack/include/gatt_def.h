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

#ifndef BTSTACK_GATT_DEF_H
#define BTSTACK_GATT_DEF_H

/* Assigned Numbers: GATT attribute type UUIDs used by the gatt layer
 * (declarations and descriptors). The service/characteristic UUID literals
 * live next to their builders in gatt_server_manager.cpp. */

/* GATT attribute types (UUID 16-bit). */
#define GATT_UUID_PRI_SERVICE 0x2800
#define GATT_UUID_INCLUDE_SERVICE 0x2802
#define GATT_UUID_CHAR_DECLARE 0x2803

/* GATT characteristic descriptors (UUID 16-bit). */
#define GATT_UUID_CHAR_CLIENT_CONFIG 0x2902

/* Client Characteristic Configuration descriptor bit values (spec Vol 3 Part G, CCCD section). */
#define GATT_CHAR_CLIENT_CONFIG_NOTIFICATION 0x0001
#define GATT_CHAR_CLIENT_CONFIG_INDICTION 0x0002

/* GATT characteristics (UUID 16-bit). */
#define GATT_UUID_GATT_SRV_CHGD 0x2A05

#endif /* BTSTACK_GATT_DEF_H */
