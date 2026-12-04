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

#ifndef CORE_BLE_ADV_COD_H
#define CORE_BLE_ADV_COD_H

#include <stdint.h>

/* Synthesize a display-only device class for an LE discovery report from the
 * Appearance AD type (0x19) or the HID service UUID (0x1812); returns 0 when
 * nothing recognizable is advertised. The packed (major << 8) | minor form
 * matches the class values carried by the inquiry path.
 *
 * The "nothing recognizable" result is 0 on purpose, where a generic
 * unclassified class (0x1F00) would overwrite a class already learned over
 * BR/EDR and would drive the Settings "uncategorized + audio profile =>
 * headphone" rule. */
uint32_t SynthesizeHidCod(const uint8_t *data, uint8_t dataLen);

#endif /* CORE_BLE_ADV_COD_H */
