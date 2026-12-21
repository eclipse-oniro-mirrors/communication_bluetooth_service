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

#include "gap_le.h"
#include "gap_internal.h"

#include "smp/smp_common.h"

#include <securec.h>

#include "allocator.h"
#include "log.h"
#include "thread.h"

#include "btm.h"
#include "btm/btm_acl.h"
#include "btm/btm_le_sec.h"
#include "btm/btm_thread.h"

typedef enum {
    SIGNATURE_GENERATION,
    SIGNATURE_CONFIRMATION,
} SignatureType;

typedef struct {
    uint16_t handle;
    uint8_t type;
    uint32_t counter;
    uint8_t signature[GAP_SIGNATURE_SIZE];
    GAP_SignatureResult result;
    bool processing;
    void *callback;
    void *context;
} SignatureRequestInfo;

/* Callback slots: chain-dispatch pair/security events to all registered owners. */
#define GAP_LE_CALLBACK_SLOT_COUNT 3

typedef struct {
    GapLePairCallback callback;
    void *context;
    bool used;
} GapLePairCallbackSlot;

typedef struct {
    GapLeSecurityCallback callback;
    void *context;
    bool used;
} GapLeSecurityCallbackSlot;

static GapLePairCallbackSlot g_lePairCallbacks[GAP_LE_CALLBACK_SLOT_COUNT];
static GapLeSecurityCallbackSlot g_leSecurityCallbacks[GAP_LE_CALLBACK_SLOT_COUNT];

static bool GapHasLePairPassKeyNotification(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairPassKeyNotification) {
            return true;
        }
    }
    return false;
}

static bool GapHasLePairPassKeyReq(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairPassKeyReq) {
            return true;
        }
    }
    return false;
}

static bool GapHasLePairScUserConfirmReq(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairScUserConfirmReq) {
            return true;
        }
    }
    return false;
}

static bool GapHasLePairOobReq(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairOobReq) {
            return true;
        }
    }
    return false;
}

static bool GapHasLePairScOobNotification(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairScOobNotification) {
            return true;
        }
    }
    return false;
}

static bool GapHasLePairScOobReq(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairScOobReq) {
            return true;
        }
    }
    return false;
}

static bool GapHasLePairComplete(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairComplete) {
            return true;
        }
    }
    return false;
}

static bool GapHasLePairFeatureReq(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairFeatureReq) {
            return true;
        }
    }
    return false;
}

static bool GapHasLeRemoteEncryptionKeyReqEvent(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_leSecurityCallbacks[i].used && g_leSecurityCallbacks[i].callback.leRemoteEncryptionKeyReqEvent) {
            return true;
        }
    }
    return false;
}

static bool GapHasLeLocalEncryptionKeyReqEvent(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_leSecurityCallbacks[i].used && g_leSecurityCallbacks[i].callback.leLocalEncryptionKeyReqEvent) {
            return true;
        }
    }
    return false;
}

static int GapLePair(const BtAddr *addr);

static bool GapLeSecurityNeedAuthentication(const LeLocalInfo *localInfo)
{
    return localInfo->mode1Level >= LE_MODE_1_LEVEL_3 || localInfo->mode2Level >= LE_MODE_2_LEVEL_2;
}

void GapDoLeSecurityCallback(const void *data)
{
    uint16_t handle = 0;
    GapLeRequestSecurityResult callback = NULL;
    void *context = NULL;
    uint8_t result;
    uint8_t encryptionStatus = GAP_LE_NO_ENCRYPTION;

    if (data == NULL) {
        return;
    } else {
        handle = *(const uint16_t *)data;
    }

    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByHandle, &handle);
    if (deviceInfo != NULL && deviceInfo->securityReq != NULL) {
        callback = deviceInfo->securityReq->callback;
        context = deviceInfo->securityReq->context;
        result = deviceInfo->securityReq->result;
        MEM_MALLOC.free(deviceInfo->securityReq);
        deviceInfo->securityReq = NULL;
    }

    if (deviceInfo != NULL) {
        encryptionStatus = deviceInfo->encryptionStatus;
        if (callback != NULL) {
            callback(&deviceInfo->addr, result, encryptionStatus, context);
        }
    }
}

static void GapLePasskeyRequestProcess(
    const BtAddr *addr, uint16_t handle, uint8_t pairMethod, const void *displayValue)
{
    int ret;

    if (pairMethod == SMP_PAIR_METHOD_PASSKEY_DISPLAY) {
        if (GapHasLePairPassKeyNotification()) {
            for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
                if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairPassKeyNotification) {
                    g_lePairCallbacks[i].callback.lePairPassKeyNotification(
                        addr, *(uint32_t *)displayValue, g_lePairCallbacks[i].context);
                }
            }
            ret = SMP_AuthenticationRequestReply(handle, true, 0x00, pairMethod, displayValue);
            if (ret != BT_SUCCESS) {
                LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
            }
        } else {
            ret = SMP_AuthenticationRequestReply(handle, false, SMP_PAIR_FAILED_UNSPECIFIED_REASION, pairMethod, NULL);
            if (ret != BT_SUCCESS) {
                LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
            }
        }
    } else if (pairMethod == SMP_PAIR_METHOD_PASSKEY_ENTRY) {
        if (GapHasLePairPassKeyReq()) {
            for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
                if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairPassKeyReq) {
                    g_lePairCallbacks[i].callback.lePairPassKeyReq(addr, g_lePairCallbacks[i].context);
                }
            }
        } else {
            ret = SMP_AuthenticationRequestReply(handle, false, SMP_PAIR_FAILED_UNSPECIFIED_REASION, pairMethod, NULL);
            if (ret != BT_SUCCESS) {
                LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
            }
        }
    }
}

static void GapLeUserConfirmProcess(const BtAddr *addr, uint16_t handle, uint8_t pairMethod, const void *displayValue)
{
    if (GapHasLePairScUserConfirmReq()) {
        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairScUserConfirmReq) {
                g_lePairCallbacks[i].callback.lePairScUserConfirmReq(
                    addr, *(uint32_t *)displayValue, g_lePairCallbacks[i].context);
            }
        }
    } else {
        int ret = SMP_AuthenticationRequestReply(handle, false, SMP_PAIR_FAILED_UNSPECIFIED_REASION, pairMethod, NULL);
        if (ret != BT_SUCCESS) {
            LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
        }
    }
}

static void GapLeLegacyOOBProcess(const BtAddr *addr, uint16_t handle, uint8_t pairMethod, const void *displayValue)
{
    if (GapHasLePairOobReq()) {
        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairOobReq) {
                g_lePairCallbacks[i].callback.lePairOobReq(addr, g_lePairCallbacks[i].context);
            }
        }
    } else {
        int ret = SMP_AuthenticationRequestReply(handle, false, SMP_PAIR_FAILED_UNSPECIFIED_REASION, pairMethod, NULL);
        if (ret != BT_SUCCESS) {
            LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
        }
    }
}

static void GapLeSecureConnectionOOBProcess(
    const BtAddr *addr, uint16_t handle, uint8_t pairMethod, const void *displayValue)
{
    int ret;
    bool accept = true;

    if (pairMethod == SMP_PAIR_METHOD_OOB_SC_LOCAL_SEND_PEER_RECV ||
        pairMethod == SMP_PAIR_METHOD_OOB_SC_BOTH_SIDE_SEND_RECV) {
        if (GapHasLePairScOobNotification()) {
            GapOOBData oobData;
            const uint8_t *data = displayValue;
            if (memcpy_s(oobData.R,
                GAP_OOB_DATA_RANDOM_SIZE, data + BT_ADDRESS_SIZE, GAP_OOB_DATA_RANDOM_SIZE) != EOK) {
                    LOG_WARN("%{public}s: memcpy_s oobData.R fail.", __FUNCTION__);
                    return;
                }
            if (memcpy_s(oobData.C,
                GAP_OOB_DATA_CONFIRM_SIZE,
                data + BT_ADDRESS_SIZE + GAP_OOB_DATA_RANDOM_SIZE,
                GAP_OOB_DATA_CONFIRM_SIZE) != EOK) {
                    LOG_WARN("%{public}s: memcpy_s fail.", __FUNCTION__);
                    return;
                }
            for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
                if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairScOobNotification) {
                    g_lePairCallbacks[i].callback.lePairScOobNotification(
                        addr, &oobData, g_lePairCallbacks[i].context);
                }
            }
        } else {
            accept = false;
        }
    }

    if (pairMethod == SMP_PAIR_METHOD_OOB_SC_LOCAL_RECV_PEER_SEND ||
        pairMethod == SMP_PAIR_METHOD_OOB_SC_BOTH_SIDE_SEND_RECV) {
        if (GapHasLePairScOobReq()) {
            for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
                if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairScOobReq) {
                    g_lePairCallbacks[i].callback.lePairScOobReq(addr, g_lePairCallbacks[i].context);
                }
            }
        } else {
            accept = false;
        }
    }

    if (accept) {
        if (pairMethod == SMP_PAIR_METHOD_OOB_SC_LOCAL_SEND_PEER_RECV) {
            ret = SMP_AuthenticationRequestReply(handle, accept, 0x00, pairMethod, NULL);
            if (ret != BT_SUCCESS) {
                LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
            }
        }
    } else {
        ret = SMP_AuthenticationRequestReply(handle, accept, 0x00, pairMethod, NULL);
        if (ret != BT_SUCCESS) {
            LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
        }
    }
}

static void GapLeAuthenticationRequestProcess(
    BtAddr addr, uint16_t handle, uint8_t pairMethod, const uint8_t *displayValue)
{
    switch (pairMethod) {
        case SMP_PAIR_METHOD_PASSKEY_DISPLAY:
        case SMP_PAIR_METHOD_PASSKEY_ENTRY:
            GapLePasskeyRequestProcess(&addr, handle, pairMethod, displayValue);
            break;
        case SMP_PAIR_METHOD_NUMERIC_COMPARISON:
            GapLeUserConfirmProcess(&addr, handle, pairMethod, displayValue);
            break;
        case SMP_PAIR_METHOD_OOB_LEGACY:
            GapLeLegacyOOBProcess(&addr, handle, pairMethod, displayValue);
            break;
        case SMP_PAIR_METHOD_JUST_WORK: {
            /* Just Works 是无交互配对（Core 5.2, Vol 3, Part H, 2.3.5,1），由协议栈直接接受。
             * 旧实现把 JW 交给 UI 确认（GapLeUserConfirmProcess → lePairScUserConfirmReq →
             * 上层 GAPIF_LePairScUserConfirmRsp）。但上层的确认回复按“地址 + 传输类型”回查
             * 设备：LE 对端常用 RPA，与设备管理里的 identity address 不一致时会查不到设备
             * （日志表现：CheckPairWhiteList not find the device，甚至把确认请求弹到别的设备），
             * 确认永远回不到 SMP，配对只能在 30s 后超时（SMP_PairTimeout）。
             * 这里按规范直接回复接受，解除对上层 UI 的依赖。
             * 若产品确实需要 JW 弹窗，应改为 UI 层按连接 handle（而非地址）应答。 */
            int ret = SMP_AuthenticationRequestReply(handle, true, 0x00, pairMethod, NULL);
            if (ret != BT_SUCCESS) {
                LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
            }
            break;
        }
        case SMP_PAIR_METHOD_OOB_SC_LOCAL_SEND_PEER_RECV:
        case SMP_PAIR_METHOD_OOB_SC_LOCAL_RECV_PEER_SEND:
        case SMP_PAIR_METHOD_OOB_SC_BOTH_SIDE_SEND_RECV:
            GapLeSecureConnectionOOBProcess(&addr, handle, pairMethod, displayValue);
            break;
        default:
            LOG_WARN("%{public}s:Invalid pair method:%hhu.", __FUNCTION__, pairMethod);
            break;
    }
}

void GapLeAuthenticationRequest(uint16_t handle, uint8_t pairMethod, const uint8_t *displayValue)
{
    BtAddr addr = {0};
    int ret;

    LeLocalInfo *localInfo = GapGetLeLocalInfo();
    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByHandle, &handle);
    if (deviceInfo != NULL) {
        (void)memcpy_s(&addr, sizeof(BtAddr), &deviceInfo->addr, sizeof(BtAddr));
        deviceInfo->pairMethod = pairMethod;
    }
    if (deviceInfo != NULL) {
        if (GapLeSecurityNeedAuthentication(localInfo) && pairMethod == SMP_PAIR_METHOD_JUST_WORK) {
            ret = SMP_AuthenticationRequestReply(handle, false, SMP_PAIR_FAILED_AUTH_REQ, pairMethod, NULL);
            if (ret != BT_SUCCESS) {
                LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
            }
            return;
        }

        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairMethodNotify) {
                g_lePairCallbacks[i].callback.lePairMethodNotify(&addr, pairMethod, g_lePairCallbacks[i].context);
            }
        }
        GapLeAuthenticationRequestProcess(addr, handle, pairMethod, displayValue);
    } else {
        ret = SMP_AuthenticationRequestReply(handle, false, SMP_PAIR_FAILED_UNSPECIFIED_REASION, pairMethod, NULL);
        if (ret != BT_SUCCESS) {
            LOG_WARN("%{public}s:pairMethod:%{public}d Call SMP failed:%{public}d.", __FUNCTION__, pairMethod, ret);
        }
    }
}

// Convert the peer keys of the SMP pairing result. Each key slot is filled
// only when the corresponding key-distribution bit is set; otherwise the slot
// is cleared to NULL.
static void GapConvertPeerKeys(const SMP_PairResult *result, LePairedKeys *keys)
{
    if (result->peerKeyDist & SMP_KEY_DIST_BIT_ENC_KEY) {
        if (keys->remoteEncKey == NULL) {
            LOG_WARN("%{public}s: remoteEncKey is NULL", __FUNCTION__);
        } else {
            (void)memcpy_s(keys->remoteEncKey->ltk, SMP_LTK_LEN, result->peerLTK, SMP_LTK_LEN);
            (void)memcpy_s(&keys->remoteEncKey->rand,
                sizeof(keys->remoteEncKey->rand),
                result->peerRandom,
                sizeof(result->peerRandom));
            keys->remoteEncKey->ediv = result->peerEdiv;
            keys->remoteEncKey->keySize = result->encKeySize;
        }
    } else {
        keys->remoteEncKey = NULL;
    }

    if (result->peerKeyDist & SMP_KEY_DIST_BIT_ID_KEY) {
        if (keys->remoteIdKey == NULL) {
            LOG_WARN("%{public}s: remoteIdKey is NULL", __FUNCTION__);
        } else {
            (void)memcpy_s(&keys->remoteIdKey->identityAddr, sizeof(BtAddr), &result->peerIdentAddr, sizeof(BtAddr));
            (void)memcpy_s(keys->remoteIdKey->irk, SMP_IRK_LEN, result->peerIRK, SMP_IRK_LEN);
        }
    } else {
        keys->remoteIdKey = NULL;
    }

    if (result->peerKeyDist & SMP_KEY_DIST_BIT_SIGN_KEY) {
        if (keys->remoteSignKey == NULL) {
            LOG_WARN("%{public}s: remoteSignKey is NULL", __FUNCTION__);
        } else {
            (void)memcpy_s(keys->remoteSignKey->csrk, SMP_CSRK_LEN, result->peerCSRK, SMP_CSRK_LEN);
            keys->remoteSignKey->counter = 0;
        }
    } else {
        keys->remoteSignKey = NULL;
    }
}

// Convert the local keys of the SMP pairing result, mirroring GapConvertPeerKeys.
static void GapConvertLocalKeys(const SMP_PairResult *result, LePairedKeys *keys)
{
    if (result->localKeyDist & SMP_KEY_DIST_BIT_ENC_KEY) {
        if (keys->localEncKey == NULL) {
            LOG_WARN("%{public}s: localEncKey is NULL", __FUNCTION__);
        } else {
            (void)memcpy_s(keys->localEncKey->ltk, SMP_LTK_LEN, result->localLTK, SMP_LTK_LEN);
            (void)memcpy_s(&keys->localEncKey->rand,
                sizeof(keys->localEncKey->rand),
                result->localRandom,
                sizeof(result->localRandom));
            keys->localEncKey->ediv = result->localEdiv;
            keys->localEncKey->keySize = result->encKeySize;
        }
    } else {
        keys->localEncKey = NULL;
    }

    if (result->localKeyDist & SMP_KEY_DIST_BIT_SIGN_KEY) {
        if (keys->localSignKey == NULL) {
            LOG_WARN("%{public}s: localSignKey is NULL", __FUNCTION__);
        } else {
            (void)memcpy_s(keys->localSignKey->csrk, SMP_CSRK_LEN, result->localCSRK, SMP_CSRK_LEN);
            keys->localSignKey->counter = 0;
        }
    } else {
        keys->localSignKey = NULL;
    }
}

static void GapLePairKeyConvert(const SMP_PairResult *result, LePairedKeys *keys)
{
    if (result == NULL || keys == NULL) {
        LOG_WARN("%{public}s: invalid input pointers", __FUNCTION__);
        return;
    }

    // Check each key where it is used instead of requiring all five up front:
    // callers may allocate keys lazily according to keyDist, and a NULL slot
    // for a key that was not distributed must not drop the valid ones.
    GapConvertPeerKeys(result, keys);
    GapConvertLocalKeys(result, keys);
}

static void GapCallbackKeyNotify(const BtAddr *addr, const SMP_PairResult *result)
{
    LeEncKey remoteEncKey;
    LeIdKey remoteIdKey;
    LeSignKey remoteSignKey;
    LeEncKey localEncKey;
    LeSignKey localSignKey;

    LePairedKeys keys;
    keys.remoteEncKey = &remoteEncKey;
    keys.remoteIdKey = &remoteIdKey;
    keys.remoteSignKey = &remoteSignKey;
    keys.localEncKey = &localEncKey;
    keys.localSignKey = &localSignKey;

    GapLePairKeyConvert(result, &keys);

    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairKeyNotify) {
            g_lePairCallbacks[i].callback.lePairKeyNotify(addr, keys, g_lePairCallbacks[i].context);
        }
    }
}

// Derive the BR/EDR link key from the LE Secure Connections LTK after pairing success.
// BLUETOOTH SPECIFICATION Version 5.0 | Vol 3, Part H
// Cross-transport key derivation (h6 see 2.2.10): derive the BR/EDR link key from the LESC LTK.
static void GapCallbackDerivedLinkKey(const BtAddr *addr, const SMP_PairResult *result)
{
    GapLeLinkKey linkKey;
    const uint8_t *ltk = NULL;
    int ret;

    (void)memset_s(&linkKey, sizeof(GapLeLinkKey), 0x00, sizeof(GapLeLinkKey));

    if (result == NULL) {
        return;
    }

    if (result->pairType != SMP_PAIR_TYPE_SECURE_CONNECTION) {
        return;
    }

    // Bluetooth 5.1 Erratum 10734 (Vol 6, Part B, 4.6.26): CTKD must not be
    // performed when the controller does not validate remote public keys (LE
    // feature bit 27) - an unvalidated peer key would otherwise propagate to
    // the other transport.
    if (!BTM_IsControllerSupportRemotePublicKeyValidation()) {
        LOG_WARN("%{public}s: CTKD skipped, controller does not support remote public key validation", __FUNCTION__);
        return;
    }

    // In LE Secure Connections both sides derive the same LTK from the shared DHKey,
    // so peerLTK and localLTK are interchangeable. Prefer peer's copy when available
    // and fall back to the local copy; either source yields the identical BR/EDR link key.
    if (result->peerKeyDist & SMP_KEY_DIST_BIT_ENC_KEY) {
        ltk = result->peerLTK;
    } else if (result->localKeyDist & SMP_KEY_DIST_BIT_ENC_KEY) {
        ltk = result->localLTK;
    }

    if (ltk == NULL) {
        return;
    }

    ret = SMP_DeriveBredrLinkKeyFromLeLtk(ltk, SMP_LTK_LEN, linkKey.key, GAP_LINKKEY_SIZE);
    if (ret != BT_SUCCESS) {
        LOG_WARN("%{public}s: derive link key failed:%{public}d", __FUNCTION__, ret);
        (void)memset_s(&linkKey, sizeof(GapLeLinkKey), 0x00, sizeof(GapLeLinkKey));
        return;
    }

    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.leDerivedLinkKey) {
            g_lePairCallbacks[i].callback.leDerivedLinkKey(addr, linkKey, g_lePairCallbacks[i].context);
        }
    }
    (void)memset_s(&linkKey, sizeof(GapLeLinkKey), 0x00, sizeof(GapLeLinkKey));
}

static void GapSetLeSigningInfo(uint16_t handle, const SMP_PairResult *result)
{
    LeDeviceInfo *deviceInfo =
        ListForEachData(GapGetLeConnectionInfoBlock()->deviceList, GapFindLeConnectionDeviceByHandle, &handle);
    if (deviceInfo != NULL) {
        if (result->localKeyDist & SMP_KEY_DIST_BIT_SIGN_KEY) {
            deviceInfo->localSigningExists = true;
            (void)memcpy_s(deviceInfo->localSigningInfo.csrk, GAP_CSRK_SIZE, result->localCSRK, GAP_CSRK_SIZE);
            deviceInfo->localSigningInfo.counter = 0;
        } else {
            deviceInfo->localSigningExists = false;
        }
        if (result->peerKeyDist & SMP_KEY_DIST_BIT_SIGN_KEY) {
            deviceInfo->remoteSigningExists = true;
            (void)memcpy_s(deviceInfo->remoteSigningInfo.csrk, GAP_CSRK_SIZE, result->peerCSRK, GAP_CSRK_SIZE);
            deviceInfo->remoteSigningInfo.counter = 0;
        } else {
            deviceInfo->remoteSigningExists = false;
        }
    }
}

static void GapSetEncryptionStatusForPairEnd(LeDeviceInfo *deviceInfo, uint8_t status, const SMP_PairResult *result)
{
    if (status == SMP_PAIR_STATUS_SUCCESS) {
        if (result != NULL && deviceInfo->encryptionStatus == GAP_LE_UNAUTHENTICATED_ENCRYPTION && result->authFlag) {
            deviceInfo->encryptionStatus = GAP_LE_AUTHENTICATED_ENCRYPTION;
        }
    } else {
        deviceInfo->encryptionStatus = GAP_LE_NO_ENCRYPTION;
    }
}

void GapDoPairResultCallback(const BtAddr *addr, uint8_t status)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairComplete) {
            g_lePairCallbacks[i].callback.lePairComplete(addr, status, 0, g_lePairCallbacks[i].context);
        }
    }
}

static bool GapLeIsLtkAllZeros(const uint8_t *ltk)
{
    for (size_t i = 0; i < SMP_LTK_LEN; i++) {
        if (ltk[i] != 0x00) {
            return false;
        }
    }
    return true;
}

static bool GapLePairIsAllZeroLtk(const SMP_PairResult *result, uint8_t status)
{
    if (result == NULL || status != SMP_PAIR_STATUS_SUCCESS ||
        result->bondedFlag != SMP_BONDED_FLAG_YES) {
        return false;
    }
    bool peerLtkZero = (result->peerKeyDist & SMP_KEY_DIST_BIT_ENC_KEY) != 0 &&
        GapLeIsLtkAllZeros(result->peerLTK);
    bool localLtkZero = (result->localKeyDist & SMP_KEY_DIST_BIT_ENC_KEY) != 0 &&
        GapLeIsLtkAllZeros(result->localLTK);
    return peerLtkZero || localLtkZero;
}

void GapLePairResult(uint16_t handle, uint8_t status, const SMP_PairResult *result)
{
    BtAddr addr = {0};

    LeDeviceInfo *deviceInfo =
        ListForEachData(GapGetLeConnectionInfoBlock()->deviceList, GapFindLeConnectionDeviceByHandle, &handle);
    if (deviceInfo != NULL) {
        (void)memcpy_s(&addr, sizeof(BtAddr), &deviceInfo->addr, sizeof(BtAddr));
        if (deviceInfo->securityStatus == GAP_LE_SECURITY_STATUS_PAIR) {
            deviceInfo->securityStatus = GAP_LE_SECURITY_STATUS_IDLE;
        }
    }
    bool isPairing = GapGetLeBondBlock()->isPairing;
    if (deviceInfo == NULL && isPairing == true) {
        (void)memcpy_s(&addr, sizeof(BtAddr), &GapGetLeBondBlock()->addr, sizeof(BtAddr));
    }

    // A distributed all-zero LTK is a spec-invalid value that must be treated as a pairing failure.
    // This check must run before updating the link encryption status or notifying the security request
    // so that every downstream observer sees the failed status.
    if (GapLePairIsAllZeroLtk(result, status)) {
        LOG_ERROR("%{public}s: distributed LTK is all zeros, treat pairing as failed", __FUNCTION__);
        status = SMP_PAIR_STATUS_FAILED;
    }

    if (deviceInfo != NULL) {
        GapSetEncryptionStatusForPairEnd(deviceInfo, status, result);
        if (deviceInfo->securityReq != NULL) {
            deviceInfo->securityReq->result = status;
            GapDoLeSecurityCallback(&deviceInfo->handle);
        }
    }

    GapClearPairingStatus(&addr);
    /* Clear SMP session before callbacks so re-entry cannot be cleared by this result. */
    SMP_ClearPairSessionHandle(handle);

    if (deviceInfo != NULL || isPairing) {
        if (status == SMP_PAIR_STATUS_SUCCESS && result != NULL && result->bondedFlag == SMP_BONDED_FLAG_YES) {
            GapCallbackKeyNotify(&addr, result);
            GapCallbackDerivedLinkKey(&addr, result);
            GapSetLeSigningInfo(handle, result);
        }
        if (GapHasLePairComplete()) {
            uint8_t authFlag = 0;
            if (result != NULL) {
                authFlag = result->authFlag;
            } else {
                LOG_WARN("%{public}s: pair result is NULL, falling authFlag back to 0", __FUNCTION__);
            }
            for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
                if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairComplete) {
                    g_lePairCallbacks[i].callback.lePairComplete(&addr, status, authFlag, g_lePairCallbacks[i].context);
                }
            }
        }
    }
}

void GapLeRemotePairRequest(uint16_t handle, const SMP_PairParam *param)
{
    BtAddr addr = {0};
    int ret;

    if (GapGetLeLocalInfo()->minEncKeySize > param->maxEncKeySize) {
        SMP_RemotePairRequestReply(handle, SMP_PAIR_FAILED_ENC_KEY_SIZE, NULL, NULL, NULL);
        return;
    }

    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByHandle, &handle);
    if (deviceInfo != NULL) {
        (void)memcpy_s(&addr, sizeof(BtAddr), &deviceInfo->addr, sizeof(BtAddr));
        deviceInfo->pairFeatureReqAnswered = false;
    }

    if (deviceInfo != NULL) {
        if (GapHasLePairFeatureReq()) {
            for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
                if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairFeatureReq) {
                    g_lePairCallbacks[i].callback.lePairFeatureReq(
                        &deviceInfo->addr, deviceInfo->isLocalSecurityRequest, g_lePairCallbacks[i].context);
                }
            }
        } else {
            ret = SMP_RemotePairRequestReply(handle, SMP_PAIR_FAILED_UNSPECIFIED_REASION, NULL, NULL, NULL);
            if (ret != BT_SUCCESS) {
                LOG_WARN("%{public}s:SMP_RemotePairRequestReply failed:%{public}d.", __FUNCTION__, ret);
            }
        }
    } else {
        ret = SMP_RemotePairRequestReply(handle, SMP_PAIR_FAILED_UNSPECIFIED_REASION, NULL, NULL, NULL);
        if (ret != BT_SUCCESS) {
            LOG_WARN("%{public}s:SMP_RemotePairRequestReply failed:%{public}d.", __FUNCTION__, ret);
        }
    }
}

void GapLeRemotePairResponse(uint16_t handle, const SMP_PairParam *param)
{
    if (GapGetLeLocalInfo()->minEncKeySize > param->maxEncKeySize) {
        SMP_RemotePairResponseReply(handle, false, SMP_PAIR_FAILED_ENC_KEY_SIZE);
        return;
    }
    LeLocalInfo *localInfo = GapGetLeLocalInfo();
    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByHandle, &handle);
    if (deviceInfo != NULL) {
        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairFeatureInd) {
                GapLePairFeature remoteFeature = {0};
                remoteFeature.ioCapability = param->ioCapability;
                remoteFeature.oobDataFlag = param->oobDataFlag;
                remoteFeature.authReq = param->authReq;
                remoteFeature.maxEncKeySize = param->maxEncKeySize;
                remoteFeature.initKeyDis = param->initKeyDist;
                remoteFeature.respKeyDis = param->respKeyDist;
                g_lePairCallbacks[i].callback.lePairFeatureInd(
                    &deviceInfo->addr, remoteFeature, g_lePairCallbacks[i].context);
            }
        }
        if (GapLeSecurityNeedAuthentication(localInfo) && !(param->authReq & SMP_AUTH_REQ_BIT_MITM)) {
            SMP_RemotePairResponseReply(handle, false, SMP_PAIR_FAILED_AUTH_REQ);
        } else {
            SMP_RemotePairResponseReply(handle, true, 0x00);
        }
    } else {
        SMP_RemotePairResponseReply(handle, false, SMP_PAIR_FAILED_UNSPECIFIED_REASION);
    }
}

void GapLeRemoteSecurityRequest(uint16_t handle, uint8_t authReq)
{
    BtAddr addr = {0};

    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByHandle, &handle);
    if (deviceInfo != NULL) {
        (void)memcpy_s(&addr, sizeof(BtAddr), &deviceInfo->addr, sizeof(BtAddr));
        deviceInfo->isRemoteSecurityRequest = true;
        deviceInfo->encKeyReqAnswered = false;
    }

    if (GapHasLeRemoteEncryptionKeyReqEvent()) {
        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (g_leSecurityCallbacks[i].used && g_leSecurityCallbacks[i].callback.leRemoteEncryptionKeyReqEvent) {
                g_leSecurityCallbacks[i].callback.leRemoteEncryptionKeyReqEvent(
                    &addr, g_leSecurityCallbacks[i].context);
            }
        }
    } else {
        int ret = SMP_RemoteSecurityRequestReply(handle, false, SMP_PAIR_FAILED_UNSPECIFIED_REASION);
        if (ret != BT_SUCCESS) {
            LOG_WARN("%{public}s:SMP_RemoteSecurityRequestReply failed:%{public}d.", __FUNCTION__, ret);
        }
    }
}

void GapLeLongTermKeyRequest(uint16_t handle, const uint8_t *random, uint16_t ediv)
{
    BtAddr addr = {0};

    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByHandle, &handle);
    if (deviceInfo != NULL) {
        (void)memcpy_s(&addr, sizeof(BtAddr), &deviceInfo->addr, sizeof(BtAddr));
        deviceInfo->encKeyReqAnswered = false;
    }

    if (GapHasLeLocalEncryptionKeyReqEvent()) {
        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (g_leSecurityCallbacks[i].used && g_leSecurityCallbacks[i].callback.leLocalEncryptionKeyReqEvent) {
                g_leSecurityCallbacks[i].callback.leLocalEncryptionKeyReqEvent(
                    &addr, *(uint64_t *)random, ediv, g_leSecurityCallbacks[i].context);
            }
        }
    } else {
        int ret = SMP_LongTermKeyRequestReply(handle, false, NULL);
        if (ret != BT_SUCCESS) {
            LOG_WARN("%{public}s:SMP_LongTermKeyRequestReply failed:%{public}d.", __FUNCTION__, ret);
        }
    }
}

void GapLeEncryptionComplete(uint16_t handle, uint8_t status)
{
    BtAddr addr = {0};

    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByHandle, &handle);
    if (deviceInfo != NULL) {
        (void)memcpy_s(&addr, sizeof(BtAddr), &deviceInfo->addr, sizeof(BtAddr));
        if (status != HCI_SUCCESS) {
            deviceInfo->encryptionStatus = GAP_LE_NO_ENCRYPTION;
            if (deviceInfo->securityReq != NULL) {
                deviceInfo->securityReq->result = GAP_STATUS_FAILED;
                GapDoLeSecurityCallback(&handle);
            }
        } else {
            if (deviceInfo->keyType == LE_KEY_TYPE_AUTHENTICATION) {
                deviceInfo->encryptionStatus = GAP_LE_AUTHENTICATED_ENCRYPTION;
            } else {
                deviceInfo->encryptionStatus = GAP_LE_UNAUTHENTICATED_ENCRYPTION;
            }
            if (deviceInfo->securityReq != NULL &&
                deviceInfo->encryptionStatus >= deviceInfo->securityReq->secReqStatus) {
                deviceInfo->securityReq->result = GAP_STATUS_SUCCESS;
                GapDoLeSecurityCallback(&handle);
            }
            /* Keep pending until the link reaches the required level. */
        }
    }

    if (deviceInfo != NULL) {
        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (g_leSecurityCallbacks[i].used && g_leSecurityCallbacks[i].callback.encryptionComplete) {
                g_leSecurityCallbacks[i].callback.encryptionComplete(
                    status, &addr, g_leSecurityCallbacks[i].context);
            }
        }
    }
}

int GAP_RegisterLeSecurityCallback(const GapLeSecurityCallback *callback, void *context)
{
    LOG_INFO("%{public}s:%{public}s", __FUNCTION__, callback ? "register" : "NULL");
    if (callback == NULL) {
        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (memset_s(&g_leSecurityCallbacks[i].callback, sizeof(g_leSecurityCallbacks[i].callback),
                    0x00, sizeof(g_leSecurityCallbacks[i].callback)) != EOK) {
                LOG_ERROR("%{public}s: clear security callback slot failed", __FUNCTION__);
            }
            g_leSecurityCallbacks[i].context = NULL;
            g_leSecurityCallbacks[i].used = false;
        }
        return GAP_SUCCESS;
    }
    /* Re-registering an identical callback must stay idempotent: a duplicate
     * would occupy a second slot and every event would be dispatched twice. */
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_leSecurityCallbacks[i].used && g_leSecurityCallbacks[i].context == context &&
            memcmp(&g_leSecurityCallbacks[i].callback, callback, sizeof(*callback)) == 0) {
            LOG_WARN("%{public}s: identical security callback already registered", __FUNCTION__);
            return GAP_SUCCESS;
        }
    }
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (!g_leSecurityCallbacks[i].used) {
            g_leSecurityCallbacks[i].callback = *callback;
            g_leSecurityCallbacks[i].context = context;
            g_leSecurityCallbacks[i].used = true;
            return GAP_SUCCESS;
        }
    }
    LOG_WARN("%{public}s: security callback slots full, registration refused", __FUNCTION__);
    return GAP_ERR_OUT_OF_RES;
}

int GAP_DeregisterLeSecurityCallback(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (memset_s(&g_leSecurityCallbacks[i].callback, sizeof(g_leSecurityCallbacks[i].callback),
                0x00, sizeof(g_leSecurityCallbacks[i].callback)) != EOK) {
            LOG_ERROR("%{public}s: clear security callback slot failed", __FUNCTION__);
        }
        g_leSecurityCallbacks[i].context = NULL;
        g_leSecurityCallbacks[i].used = false;
    }
    return GAP_SUCCESS;
}

int GAP_DeregisterLeSecurityCallbackByContext(void *context)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_leSecurityCallbacks[i].used && g_leSecurityCallbacks[i].context == context) {
            if (memset_s(&g_leSecurityCallbacks[i].callback, sizeof(g_leSecurityCallbacks[i].callback),
                    0x00, sizeof(g_leSecurityCallbacks[i].callback)) != EOK) {
                LOG_ERROR("%{public}s: clear security callback slot failed", __FUNCTION__);
            }
            g_leSecurityCallbacks[i].context = NULL;
            g_leSecurityCallbacks[i].used = false;
        }
    }
    return GAP_SUCCESS;
}

int GAP_LeRemoteEncryptionKeyRsp(const BtAddr *addr, uint8_t accept, LeEncKey encKey, uint8_t keyType)
{
    LOG_INFO("%{public}s:" BT_ADDR_FMT "accept:%hhu keyType:%hhu",
        __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr), accept, keyType);

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    int ret = GAP_ERR_INVAL_PARAM;
    LeLocalInfo *localInfo = GapGetLeLocalInfo();
    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        if (deviceInfo->encKeyReqAnswered) {
            /* Chained slots may both answer; only the first reply reaches SMP. */
            LOG_WARN("%{public}s: encryption key request already answered, duplicate reply dropped", __FUNCTION__);
            return GAP_ERR_INVAL_STATE;
        }
        if (accept == GAP_ACCEPT) {
            deviceInfo->keyType = keyType;
            deviceInfo->keySize = encKey.keySize;
            if (deviceInfo->isRemoteSecurityRequest) {
                ret = SMP_RemoteSecurityRequestReply(deviceInfo->handle, true, 0x00);
                if (ret != BT_SUCCESS) {
                    /* Do not continue into encryption startup after a failed
                     * security-request answer; the latch stays open. */
                    LOG_WARN("%{public}s:SMP_RemoteSecurityRequestReply failed:%{public}d.", __FUNCTION__, ret);
                    return ret;
                }
            }

            if (keyType == LE_KEY_TYPE_AUTHENTICATION) {
                ret = SMP_StartEncryption(deviceInfo->handle, (uint8_t *)&encKey.rand, encKey.ediv, encKey.ltk);
            } else if (GapLeSecurityNeedAuthentication(localInfo)) {
                ret = GapLePair(addr);
                GapGetLeBondBlock()->isPairing = true;
                (void)memcpy_s(&GapGetLeBondBlock()->addr, sizeof(BtAddr), addr, sizeof(BtAddr));
            } else {
                ret = SMP_StartEncryption(deviceInfo->handle, (uint8_t *)&encKey.rand, encKey.ediv, encKey.ltk);
            }
        } else if (accept == GAP_NOT_ACCEPT) {
            ret = GapLePair(addr);
            GapGetLeBondBlock()->isPairing = true;
            (void)memcpy_s(&GapGetLeBondBlock()->addr, sizeof(BtAddr), addr, sizeof(BtAddr));
        } else {
            ret = GAP_ERR_INVAL_PARAM;
        }
        /* Arm the answer latch only on a successful dispatch: a failed reply
         * stays unanswered so the caller can retry instead of being rejected
         * as a duplicate. */
        if (ret == GAP_SUCCESS) {
            deviceInfo->encKeyReqAnswered = true;
        }
    }

    return ret;
}

int GAP_LeLocalEncryptionKeyRsp(const BtAddr *addr, uint8_t accept, LeEncKey encKey, uint8_t keyType)
{
    LOG_INFO("%{public}s:" BT_ADDR_FMT "accept:%hhu keyType:%hhu",
        __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr), accept, keyType);

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }
    int ret = GAP_ERR_INVAL_PARAM;
    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        if (deviceInfo->encKeyReqAnswered) {
            /* Chained slots may both answer; only the first reply reaches SMP. */
            LOG_WARN("%{public}s: encryption key request already answered, duplicate reply dropped", __FUNCTION__);
            return GAP_ERR_INVAL_STATE;
        }
        deviceInfo->keyType = keyType;
        deviceInfo->keySize = encKey.keySize;
        if (accept == GAP_ACCEPT) {
            ret = SMP_LongTermKeyRequestReply(deviceInfo->handle, true, encKey.ltk);
        } else if (accept == GAP_NOT_ACCEPT) {
            ret = SMP_LongTermKeyRequestReply(deviceInfo->handle, false, NULL);
        } else {
            ret = GAP_ERR_INVAL_PARAM;
        }
        /* Arm the answer latch only on a successful reply (see
         * GAP_LeRemoteEncryptionKeyRsp). */
        if (ret == GAP_SUCCESS) {
            deviceInfo->encKeyReqAnswered = true;
        }
    }

    return ret;
}

int GAP_RequestSigningAlgorithmInfoRsp(const BtAddr *addr, uint8_t accept, GapSigningAlgorithmInfo info)
{
    int ret = GAP_SUCCESS;
    LOG_INFO("%{public}s:" BT_ADDR_FMT "accept:%hhu", __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr), accept);

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }
    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        if (accept == GAP_ACCEPT) {
            if (info.localKey != NULL) {
                deviceInfo->localSigningExists = true;
                deviceInfo->localSigningInfo = *info.localKey;
            }
            if (info.remoteKey != NULL) {
                deviceInfo->remoteSigningExists = true;
                deviceInfo->remoteSigningInfo = *info.remoteKey;
            }
        } else if (accept == GAP_NOT_ACCEPT) {
            deviceInfo->localSigningExists = false;
            deviceInfo->remoteSigningExists = false;
        } else {
            ret = GAP_ERR_INVAL_PARAM;
        }
    } else {
        ret = GAP_ERR_INVAL_STATE;
    }

    return ret;
}

static int GapLeRequestSecurityMaster(LeDeviceInfo *deviceInfo)
{
    int ret = GAP_SUCCESS;
    bool isCalled = false;
    const BtAddr *addr = &deviceInfo->addr;

    if (deviceInfo->encryptionStatus >= deviceInfo->securityReq->secReqStatus) {
        GapLeRequestSecurityResult callback = deviceInfo->securityReq->callback;
        void *context = deviceInfo->securityReq->context;
        MEM_MALLOC.free(deviceInfo->securityReq);
        deviceInfo->securityReq = NULL;
        if (callback != NULL) {
            callback(&deviceInfo->addr, GAP_STATUS_SUCCESS, deviceInfo->encryptionStatus, context);
        }
        return ret;
    }

    deviceInfo->encKeyReqAnswered = false;
    /* isCalled is necessarily false at this point (fresh local), so the first
     * dispatch runs unconditionally; the later two only fire when nothing has
     * dispatched yet. */
    if (GapHasLeRemoteEncryptionKeyReqEvent()) {
        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (g_leSecurityCallbacks[i].used &&
                g_leSecurityCallbacks[i].callback.leRemoteEncryptionKeyReqEvent) {
                g_leSecurityCallbacks[i].callback.leRemoteEncryptionKeyReqEvent(
                    addr, g_leSecurityCallbacks[i].context);
            }
        }
        isCalled = true;
    }
    if (!isCalled) {
        if (GapHasLePairFeatureReq()) {
            /* Arm the answer latch before dispatching, symmetric with the
             * encKeyReqAnswered reset above. */
            deviceInfo->pairFeatureReqAnswered = false;
            for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
                if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairFeatureReq) {
                    g_lePairCallbacks[i].callback.lePairFeatureReq(
                        addr, !deviceInfo->isRemoteSecurityRequest, g_lePairCallbacks[i].context);
                }
            }
            isCalled = true;
        }
    }
    if (!isCalled) {
        ret = GAP_ERR_NOT_SUPPORT;
    }

    return ret;
}

int GapLeRequestSecurityProcess(LeDeviceInfo *deviceInfo)
{
    int ret = GAP_SUCCESS;
    uint8_t authReq = AUTH_REQ_DEFAULT;

    if (deviceInfo->securityStatus != GAP_LE_SECURITY_STATUS_IDLE) {
        return ret;
    }
    if (deviceInfo->role == LE_CONNECTION_ROLE_MASTER) {
        if (deviceInfo->securityReq == NULL) {
            return GAP_ERR_INVAL_STATE;
        }
        ret = GapLeRequestSecurityMaster(deviceInfo);
    } else {
        if (deviceInfo->securityReq != NULL && deviceInfo->securityReq->secReqStatus == GAP_LE_NO_ENCRYPTION) {
            deviceInfo->securityReq->result = GAP_STATUS_SUCCESS;
            GapDoLeSecurityCallback(&deviceInfo->handle);
        } else if (deviceInfo->securityReq != NULL &&
                   deviceInfo->securityReq->secReqStatus == GAP_LE_UNAUTHENTICATED_ENCRYPTION) {
            authReq &= GapIsLeBondableMode() ? ~0 : ~SMP_AUTH_REQ_BONDING;
        } else {
            authReq &= GapIsLeBondableMode() ? ~0 : ~SMP_AUTH_REQ_BONDING;
            authReq &= SMP_AUTH_REQ_BIT_MITM;
        }

        deviceInfo->isLocalSecurityRequest = true;
        ret = SMP_SendSecurityRequestToRemote(deviceInfo->handle, authReq);
    }
    return ret;
}

int GAP_LeRequestSecurity(
    const BtAddr *addr, GAP_LeSecurityStatus status, GapLeRequestSecurityResult callback, void *context)
{
    LOG_INFO("%{public}s:" BT_ADDR_FMT " status:%{public}d", __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr), status);
    int ret;

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    LeDeviceInfo *deviceInfo =
        ListForEachData(GapGetLeConnectionInfoBlock()->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL && deviceInfo->securityReq == NULL) {
        deviceInfo->securityReq = MEM_MALLOC.alloc(sizeof(LeSecurityReq));
        if (deviceInfo->securityReq != NULL) {
            deviceInfo->securityReq->secReqStatus = status;
            deviceInfo->securityReq->callback = callback;
            deviceInfo->securityReq->context = context;

            ret = GapLeRequestSecurityProcess(deviceInfo);
            if (ret != GAP_SUCCESS && deviceInfo->securityReq != NULL) {
                /* Release the slot so a later request is not rejected as busy. */
                MEM_MALLOC.free(deviceInfo->securityReq);
                deviceInfo->securityReq = NULL;
            }
        } else {
            ret = GAP_ERR_OUT_OF_RES;
        }
    } else {
        ret = GAP_ERR_INVAL_STATE;
    }

    return ret;
}

static void GapDoLePairFeatureReqCallback(void *data)
{
    LeDeviceInfo *deviceInfo = data;

    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairFeatureReq) {
            g_lePairCallbacks[i].callback.lePairFeatureReq(
                &deviceInfo->addr, !deviceInfo->isRemoteSecurityRequest, g_lePairCallbacks[i].context);
        }
    }
}

int GAP_RegisterLePairCallback(const GapLePairCallback *callback, void *context)
{
    LOG_INFO("%{public}s:%{public}s", __FUNCTION__, callback ? "register" : "NULL");
    if (callback == NULL) {
        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (memset_s(&g_lePairCallbacks[i].callback, sizeof(g_lePairCallbacks[i].callback),
                    0x00, sizeof(g_lePairCallbacks[i].callback)) != EOK) {
                LOG_ERROR("%{public}s: clear pair callback slot failed", __FUNCTION__);
            }
            g_lePairCallbacks[i].context = NULL;
            g_lePairCallbacks[i].used = false;
        }
        return GAP_SUCCESS;
    }
    /* Re-registering an identical callback must stay idempotent: a duplicate
     * would occupy a second slot and every event would be dispatched twice. */
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].context == context &&
            memcmp(&g_lePairCallbacks[i].callback, callback, sizeof(*callback)) == 0) {
            LOG_WARN("%{public}s: identical pair callback already registered", __FUNCTION__);
            return GAP_SUCCESS;
        }
    }
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (!g_lePairCallbacks[i].used) {
            g_lePairCallbacks[i].callback = *callback;
            g_lePairCallbacks[i].context = context;
            g_lePairCallbacks[i].used = true;
            return GAP_SUCCESS;
        }
    }
    LOG_WARN("%{public}s: pair callback slots full, registration refused", __FUNCTION__);
    return GAP_ERR_OUT_OF_RES;
}

int GAP_DeregisterLePairCallback(void)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (memset_s(&g_lePairCallbacks[i].callback, sizeof(g_lePairCallbacks[i].callback),
                0x00, sizeof(g_lePairCallbacks[i].callback)) != EOK) {
            LOG_ERROR("%{public}s: clear pair callback slot failed", __FUNCTION__);
        }
        g_lePairCallbacks[i].context = NULL;
        g_lePairCallbacks[i].used = false;
    }
    return GAP_SUCCESS;
}

int GAP_DeregisterLePairCallbackByContext(void *context)
{
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].context == context) {
            if (memset_s(&g_lePairCallbacks[i].callback, sizeof(g_lePairCallbacks[i].callback),
                    0x00, sizeof(g_lePairCallbacks[i].callback)) != EOK) {
                LOG_ERROR("%{public}s: clear pair callback slot failed", __FUNCTION__);
            }
            g_lePairCallbacks[i].context = NULL;
            g_lePairCallbacks[i].used = false;
        }
    }
    return GAP_SUCCESS;
}

void GapClearPairingStatus(const BtAddr *addr)
{
    LeBondBlock *leBondBlock = GapGetLeBondBlock();
    if (GapAddrCompare(addr, &leBondBlock->addr)) {
        leBondBlock->isPairing = false;
    }
}

static int GapLePair(const BtAddr *addr)
{
    int ret = GAP_SUCCESS;
    LeConnectionInfoBlock *connectionInfoBlock = NULL;
    LeDeviceInfo *deviceInfo = NULL;
    uint8_t authReq = AUTH_REQ_DEFAULT;
    BtmLocalVersionInformation version;

    BTM_GetLocalVersionInformation(&version);
    if (version.hciVersion < BLUETOOTH_CORE_SPECIFICATION_4_2) {
        authReq &= ~SMP_AUTH_REQ_BIT_SC;
    }

    connectionInfoBlock = GapGetLeConnectionInfoBlock();
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        if (deviceInfo->securityStatus == GAP_LE_SECURITY_STATUS_IDLE) {
            deviceInfo->securityStatus = GAP_LE_SECURITY_STATUS_PAIR;
            if (deviceInfo->role == LE_CONNECTION_ROLE_MASTER) {
                deviceInfo->pairFeatureReqAnswered = false;
                GapDoLePairFeatureReqCallback(deviceInfo);
            } else {
                deviceInfo->isLocalSecurityRequest = true;
                SMP_SendSecurityRequestToRemote(deviceInfo->handle, authReq);
            }
        } else {
            ret = GAP_ERR_INVAL_STATE;
        }
    } else {
        ret = GAP_ERR_INVAL_PARAM;
    }

    return ret;
}

void GapLeDoPair(const void *addr)
{
    int ret = GapLePair(addr);
    if (ret != BT_SUCCESS) {
        LOG_WARN("GapLePair ret = %{public}d", ret);
    }
}

/* Gate-1 early return succeeds without pairing, but the upper-layer pair state
 * machines still need a completion event: deliver a synthesized pair-complete
 * asynchronously so it lands after GAP_LePair returns. */
struct Gate1PairCompleteCtx {
    BtAddr addr;
    uint8_t authFlag;
};

static void Gate1PairCompleteTask(void *param)
{
    struct Gate1PairCompleteCtx *ctx = param;
    BtAddr addr = ctx->addr;
    uint8_t authFlag = ctx->authFlag;
    MEM_MALLOC.free(ctx);
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_lePairCallbacks[i].used && g_lePairCallbacks[i].callback.lePairComplete) {
            g_lePairCallbacks[i].callback.lePairComplete(
                &addr, SMP_PAIR_STATUS_SUCCESS, authFlag, g_lePairCallbacks[i].context);
        }
    }
}

static void GapLePostGate1PairComplete(const BtAddr *addr, GAP_LeSecurityStatus encryptionStatus)
{
    struct Gate1PairCompleteCtx *ctx = MEM_MALLOC.alloc(sizeof(struct Gate1PairCompleteCtx));
    if (ctx == NULL) {
        LOG_ERROR("%{public}s: alloc ctx failed", __FUNCTION__);
        return;
    }
    ctx->addr = *addr;
    ctx->authFlag = (encryptionStatus == GAP_LE_AUTHENTICATED_ENCRYPTION) ?
        SMP_AUTH_FLAG_YES : SMP_AUTH_FLAG_NO;
    int ret = BTM_RunTaskInProcessingQueue(PROCESSING_QUEUE_ID_GAP, Gate1PairCompleteTask, ctx);
    if (ret != BT_SUCCESS) {
        MEM_MALLOC.free(ctx);
    }
}

int GAP_LePair(const BtAddr *addr)
{
    int ret;

    LOG_INFO("%{public}s:" BT_ADDR_FMT, __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr));

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    /* Unit 1d gate-1 (four-stack alignment; cf. Linux smp.c "sufficient security"):
     * already connected + encrypted + bonded -> succeed without re-pairing.
     * Without this the call fell through to the BTM_LeConnect branch and failed
     * with "ACL up but no GAP device" for an already-connected bonded peer. */
    {
        LeConnectionInfoBlock *connInfoBlock = GapGetLeConnectionInfoBlock();
        LeDeviceInfo *deviceInfo = ListForEachData(
            connInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
        BtAddr identity;
        if (deviceInfo != NULL && deviceInfo->encryptionStatus != GAP_LE_NO_ENCRYPTION &&
            deviceInfo->securityReq == NULL && !deviceInfo->isLocalSecurityRequest &&
            BTM_GetRemoteIdentityAddress(addr, &identity) == BT_SUCCESS) {
            LOG_WARN("lepair gate-1 satisfied: already connected+encrypted+bonded");
            GapLePostGate1PairComplete(addr, deviceInfo->encryptionStatus);
            return GAP_SUCCESS;
        }
    }

    LeBondBlock *leBondBlock = GapGetLeBondBlock();
    if (leBondBlock->isPairing) {
        ret = GAP_ERR_INVAL_STATE;
    } else {
        LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
        LeDeviceInfo *deviceInfo = NULL;
        deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
        if (deviceInfo != NULL) {
            ret = GapLePair(addr);
            if (ret == GAP_SUCCESS) {
                if (memcpy_s(&leBondBlock->addr, sizeof(BtAddr), addr, sizeof(BtAddr)) == EOK) {
                    leBondBlock->isPairing = true;
                } else {
                    LOG_ERROR("%{public}s: record bond addr failed", __FUNCTION__);
                    ret = GAP_ERR_OUT_OF_RES;
                }
            }
        } else {
            /* Stop colliding initiator/scan before dedicated create-connection.
             * Controllers often return HCI 0x0C (COMMAND_DISALLOWED) otherwise. */
            (void)BtmStopAutoConnection();
            /* The dm scan-arbiter inhibit went away with the core restructure;
             * BTM_LeConnect suspends scanning through its own inhibit. */
            ret = BTM_LeConnect(addr);
            if (ret == BT_SUCCESS) {
                if (memcpy_s(&leBondBlock->addr, sizeof(BtAddr), addr, sizeof(BtAddr)) == EOK) {
                    leBondBlock->isPairing = true;
                } else {
                    LOG_ERROR("%{public}s: record bond addr failed", __FUNCTION__);
                    ret = GAP_ERR_OUT_OF_RES;
                }
            } else if (ret == BT_BAD_STATUS) {
                /* ACL already CONNECTED at BTM but GAP device missing — reconnect
                 * path: try locate by address bytes after a fresh connect complete
                 * already added GAP device under a type-normalized addr. */
                deviceInfo = ListForEachData(
                    connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
                if (deviceInfo != NULL) {
                    ret = GapLePair(addr);
                    if (ret == GAP_SUCCESS) {
                        if (memcpy_s(&leBondBlock->addr, sizeof(BtAddr), addr, sizeof(BtAddr)) == EOK) {
                            leBondBlock->isPairing = true;
                        } else {
                            LOG_ERROR("%{public}s: record bond addr failed", __FUNCTION__);
                            ret = GAP_ERR_OUT_OF_RES;
                        }
                    }
                } else {
                    LOG_WARN("%{public}s: BTM ACL up but no GAP device, fail", __FUNCTION__);
                }
            }
        }
    }

    return ret;
}

int GAP_LeCancelPair(const BtAddr *addr)
{
    LOG_INFO("%{public}s:" BT_ADDR_FMT, __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr));

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    LeBondBlock *leBondBlock = GapGetLeBondBlock();
    if (!leBondBlock->isPairing) {
        LOG_WARN("%{public}s: invalid state", __FUNCTION__);
    }
    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        return SMP_CancelPair(deviceInfo->handle);
    } else {
        return BTM_LeCancelConnect(addr);
    }
}

int GAP_LeSetMinEncKeySize(uint8_t minSize)
{
    LeLocalInfo *localInfo = NULL;

    LOG_INFO("%{public}s: min key size:%hhu", __FUNCTION__, minSize);

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    localInfo = GapGetLeLocalInfo();
    localInfo->minEncKeySize = minSize;

    return GAP_SUCCESS;
}

int GAP_LePairFeatureRsp(const BtAddr *addr, GapLePairFeature localFeature)
{
    int ret;
    LeLocalInfo *localInfo = NULL;
    LeConnectionInfoBlock *connectionInfoBlock = NULL;
    LeDeviceInfo *deviceInfo = NULL;

    LOG_INFO("%{public}s:" BT_ADDR_FMT, __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr));

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    localInfo = GapGetLeLocalInfo();
    connectionInfoBlock = GapGetLeConnectionInfoBlock();

    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        if (deviceInfo->pairFeatureReqAnswered) {
            /* Chained slots may both answer; only the first reply reaches SMP. */
            LOG_WARN("%{public}s: pair feature request already answered, duplicate reply dropped", __FUNCTION__);
            return GAP_ERR_INVAL_STATE;
        }
        if (localInfo->bondableMode == GAP_BONDABLE_MODE_NON) {
            localFeature.authReq &= ~SMP_AUTH_REQ_BONDING;
            localFeature.initKeyDis &= (deviceInfo->role == LE_CONNECTION_ROLE_MASTER) ? GAP_LE_KEY_DIST_ID_KEY : 0;
            localFeature.respKeyDis &= (deviceInfo->role == LE_CONNECTION_ROLE_SLAVE) ? GAP_LE_KEY_DIST_ID_KEY : 0;
        }

        if (deviceInfo->securityReq && deviceInfo->securityReq->secReqStatus == GAP_LE_AUTHENTICATED_ENCRYPTION) {
            localFeature.authReq |= SMP_AUTH_REQ_BIT_MITM;
        }

        /* Cross-transport key derivation is supported in both directions (see
         * SMP_DeriveBredrLinkKeyFromLeLtk / SMP_DeriveLeLtkFromBredrLinkKey), so the
         * CT2 bit is set here for both the Pairing Request and the Pairing Response.
         * The intermediate key uses h7 only when the peer also sets CT2 = 1
         * (Vol 3, Part H, 2.4.2,4 / 2.4.2,5). */
        localFeature.authReq |= SMP_AUTH_REQ_BIT_CT2;

        BtmLocalVersionInformation version;
        BTM_GetLocalVersionInformation(&version);
        if (version.hciVersion < BLUETOOTH_CORE_SPECIFICATION_4_2) {
            localFeature.authReq &= ~SMP_AUTH_REQ_BIT_SC;
        }

        SMP_PairParam pairParam = {
            .ioCapability = localFeature.ioCapability,
            .oobDataFlag = localFeature.oobDataFlag,
            .authReq = localFeature.authReq,
            .maxEncKeySize = localFeature.maxEncKeySize,
            .initKeyDist = localFeature.initKeyDis,
            .respKeyDist = localFeature.respKeyDis,
        };

        if (deviceInfo->role == LE_CONNECTION_ROLE_MASTER) {
            ret = SMP_StartPair(deviceInfo->handle, &deviceInfo->ownAddr, &deviceInfo->peerAddr, &pairParam);
        } else {
            ret = SMP_RemotePairRequestReply(
                deviceInfo->handle, SMP_PAIR_FAILED_NO_FAILED, &deviceInfo->ownAddr, &deviceInfo->peerAddr, &pairParam);
        }
        /* Arm the answer latch only on a successful dispatch (see
         * GAP_LeRemoteEncryptionKeyRsp). */
        if (ret == GAP_SUCCESS) {
            deviceInfo->pairFeatureReqAnswered = true;
        }
    } else {
        ret = GAP_ERR_INVAL_STATE;
    }

    return ret;
}
int GAP_LePairPassKeyRsp(const BtAddr *addr, uint8_t accept, uint32_t number)
{
    LOG_INFO("%{public}s:", __FUNCTION__);
    int ret;
    LeConnectionInfoBlock *connectionInfoBlock = NULL;
    LeDeviceInfo *deviceInfo = NULL;

    LOG_INFO("%{public}s:" BT_ADDR_FMT, __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr));

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    connectionInfoBlock = GapGetLeConnectionInfoBlock();
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        if (accept == GAP_ACCEPT) {
            ret = SMP_AuthenticationRequestReply(
                deviceInfo->handle, true, 0x00, deviceInfo->pairMethod, (uint8_t *)&number);
        } else if (accept == GAP_NOT_ACCEPT) {
            ret = SMP_AuthenticationRequestReply(
                deviceInfo->handle, false, SMP_PAIR_FAILED_PASSKEY_ENTRY, deviceInfo->pairMethod, NULL);
        } else {
            ret = GAP_ERR_INVAL_PARAM;
        }
    } else {
        ret = GAP_ERR_INVAL_PARAM;
    }

    return ret;
}
int GAP_LePairOobRsp(const BtAddr *addr, uint8_t accept, uint8_t oobData[GAP_OOB_DATA_SIZE])
{
    LOG_INFO("%{public}s:", __FUNCTION__);
    int ret;
    LeConnectionInfoBlock *connectionInfoBlock = NULL;
    LeDeviceInfo *deviceInfo = NULL;

    LOG_INFO("%{public}s:" BT_ADDR_FMT, __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr));

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    connectionInfoBlock = GapGetLeConnectionInfoBlock();
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        if (accept == GAP_ACCEPT) {
            ret = SMP_AuthenticationRequestReply(deviceInfo->handle, true, 0x00, deviceInfo->pairMethod, oobData);
        } else if (accept == GAP_NOT_ACCEPT) {
            ret = SMP_AuthenticationRequestReply(
                deviceInfo->handle, false, SMP_PAIR_FAILED_OOB_NOT_AVAILABLE, deviceInfo->pairMethod, NULL);
        } else {
            ret = GAP_ERR_INVAL_PARAM;
        }
    } else {
        ret = GAP_ERR_INVAL_PARAM;
    }

    return ret;
}

int GAP_LePairScOobRsp(const BtAddr *addr, uint8_t accept, const uint8_t oobDataC[GAP_OOB_DATA_SIZE],
    const uint8_t oobDataR[GAP_OOB_DATA_SIZE])
{
    LOG_INFO("%{public}s:", __FUNCTION__);
    int ret;
    LeConnectionInfoBlock *connectionInfoBlock = NULL;
    LeDeviceInfo *deviceInfo = NULL;

    LOG_INFO("%{public}s:" BT_ADDR_FMT, __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr));

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    connectionInfoBlock = GapGetLeConnectionInfoBlock();
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        if (accept == GAP_ACCEPT) {
            const int length = BT_ADDRESS_SIZE + GAP_OOB_DATA_RANDOM_SIZE + GAP_OOB_DATA_CONFIRM_SIZE;
            uint8_t smData[BT_ADDRESS_SIZE + GAP_OOB_DATA_RANDOM_SIZE + GAP_OOB_DATA_CONFIRM_SIZE] = {0};
            int offset = 0;
            (void)memcpy_s(smData + offset, length - offset, deviceInfo->peerAddr.addr, BT_ADDRESS_SIZE);
            offset += BT_ADDRESS_SIZE;
            (void)memcpy_s(smData + offset, length - offset, oobDataR, GAP_OOB_DATA_RANDOM_SIZE);
            offset += GAP_OOB_DATA_RANDOM_SIZE;
            (void)memcpy_s(smData + offset, length - offset, oobDataC, GAP_OOB_DATA_CONFIRM_SIZE);
            
            ret = SMP_AuthenticationRequestReply(deviceInfo->handle, true, 0x00, deviceInfo->pairMethod, smData);
        } else if (accept == GAP_NOT_ACCEPT) {
            ret = SMP_AuthenticationRequestReply(
                deviceInfo->handle, false, SMP_PAIR_FAILED_NUMERIC_COMPARISON, deviceInfo->pairMethod, NULL);
        } else {
            ret = GAP_ERR_INVAL_PARAM;
        }
    } else {
        ret = GAP_ERR_INVAL_STATE;
    }

    return ret;
}
int GAP_LePairScUserConfirmRsp(const BtAddr *addr, uint8_t accept)
{
    LOG_INFO("%{public}s:", __FUNCTION__);
    int ret;
    LeConnectionInfoBlock *connectionInfoBlock = NULL;
    LeDeviceInfo *deviceInfo = NULL;

    LOG_INFO("%{public}s:" BT_ADDR_FMT, __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr));

    if (GapIsLeEnable() == false) {
        return GAP_ERR_NOT_ENABLE;
    }

    connectionInfoBlock = GapGetLeConnectionInfoBlock();
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL) {
        if (accept == GAP_ACCEPT) {
            ret = SMP_AuthenticationRequestReply(deviceInfo->handle, true, 0x00, deviceInfo->pairMethod, NULL);
        } else if (accept == GAP_NOT_ACCEPT) {
            ret = SMP_AuthenticationRequestReply(
                deviceInfo->handle, false, SMP_PAIR_FAILED_NUMERIC_COMPARISON, deviceInfo->pairMethod, NULL);
        } else {
            ret = GAP_ERR_INVAL_PARAM;
        }
    } else {
        ret = GAP_ERR_INVAL_STATE;
    }

    return ret;
}

void GapDoSignatureCallback(void *data)
{
    SignatureRequestInfo *info = data;

    if (info->type == SIGNATURE_GENERATION) {
        GAPSignatureGenerationResult callback = info->callback;
        if (callback != NULL) {
            callback(info->result, info->signature, info->context);
        }
    } else if (info->type == SIGNATURE_CONFIRMATION) {
        GAPSignatureConfirmationResult callback = info->callback;
        if (callback != NULL) {
            callback(info->result, info->context);
        }
    }

    ListRemoveNode(GapGetLeSignatureBlock()->RequestList, data);
}

static SignatureRequestInfo *GapAllocSignatureRequestInfo(
    uint16_t handle, SignatureType type, uint32_t counter, void *callback, void *context)
{
    SignatureRequestInfo *info = MEM_MALLOC.alloc(sizeof(SignatureRequestInfo));
    if (info != NULL) {
        (void)memset_s(info, sizeof(SignatureRequestInfo), 0x00, sizeof(SignatureRequestInfo));
        info->handle = handle;
        info->callback = callback;
        info->context = context;
        info->type = type;
        info->processing = true;
        info->counter = counter;
    }
    return info;
}

int GAP_LeDataSignatureGeneration(
    const BtAddr *addr, GapSignatureData dataInfo, GAPSignatureGenerationResult callback, void *context)
{
    if (callback == NULL) {
        return GAP_ERR_INVAL_PARAM;
    }
    uint8_t signature[GAP_SIGNATURE_SIZE] = {0};
    if (GapIsLeEnable() == false) {
        callback(GAP_SIGNATURE_ERR_EXECUTION, signature, context);
        return GAP_ERR_NOT_ENABLE;
    }

    if (addr == NULL) {
        callback(GAP_SIGNATURE_ERR_EXECUTION, signature, context);
        return GAP_ERR_INVAL_PARAM;
    }

    LOG_INFO("%{public}s:" BT_ADDR_FMT, __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr));

    int ret = GAP_ERR_INVAL_STATE;
    LeConnectionInfoBlock *connectionInfoBlock = GapGetLeConnectionInfoBlock();
    LeDeviceInfo *deviceInfo = NULL;
    deviceInfo = ListForEachData(connectionInfoBlock->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL && deviceInfo->localSigningExists) {
        uint32_t counter = deviceInfo->localSigningInfo.counter;
        SignatureRequestInfo *info =
            GapAllocSignatureRequestInfo(deviceInfo->handle, SIGNATURE_GENERATION, counter, callback, context);
        if (info != NULL) {
            ListAddLast(GapGetLeSignatureBlock()->RequestList, info);

            ret = SMP_GenerateSignature(deviceInfo->localSigningInfo.csrk, counter, dataInfo.data, dataInfo.dataLen);
            if (ret != BT_SUCCESS) {
                ListRemoveLast(GapGetLeSignatureBlock()->RequestList);
            }
        } else {
            ret = GAP_ERR_OUT_OF_RES;
        }
    }

    if (ret != BT_SUCCESS) {
        LOG_INFO("%{public}s: ret = %{public}d", __FUNCTION__, ret);
        callback(GAP_SIGNATURE_ERR_EXECUTION, signature, context);
    }

    return ret;
}

int GAP_LeDataSignatureConfirmation(const BtAddr *addr, GapSignatureData dataInfo,
    const uint8_t signature[GAP_SIGNATURE_SIZE], GAPSignatureConfirmationResult callback, void *context)
{
    int ret = GAP_SUCCESS;

    LOG_INFO("%{public}s:" BT_ADDR_FMT, __FUNCTION__, BT_ADDR_FMT_OUTPUT(addr->addr));

    if (GapIsLeEnable() == false) {
        callback(GAP_SIGNATURE_ERR_EXECUTION, context);
        return GAP_ERR_NOT_ENABLE;
    }

    LeDeviceInfo *deviceInfo =
        ListForEachData(GapGetLeConnectionInfoBlock()->deviceList, GapFindLeConnectionDeviceByAddr, (void *)addr);
    if (deviceInfo != NULL && deviceInfo->remoteSigningExists) {
        uint32_t counter = *(uint32_t *)signature;
        SignatureRequestInfo *info =
            GapAllocSignatureRequestInfo(deviceInfo->handle, SIGNATURE_CONFIRMATION, counter, callback, context);
        if (info != NULL) {
            (void)memcpy_s(info->signature, GAP_SIGNATURE_SIZE, signature, GAP_SIGNATURE_SIZE);
            ListAddLast(GapGetLeSignatureBlock()->RequestList, info);
            if (deviceInfo->remoteSigningInfo.counter > counter) {
                info->processing = false;
                info->result = GAP_SIGNATURE_ERR_COUNTER;
                GapDoSignatureCallback(info);
            } else {
                ret =
                    SMP_GenerateSignature(deviceInfo->remoteSigningInfo.csrk, counter, dataInfo.data, dataInfo.dataLen);
            }
            if (ret != BT_SUCCESS) {
                ListRemoveLast(GapGetLeSignatureBlock()->RequestList);
            }
        }
    } else {
        ret = GAP_ERR_INVAL_STATE;
    }

    if (ret != BT_SUCCESS) {
        LOG_INFO("%{public}s: ret = %{public}d", __FUNCTION__, ret);
        callback(GAP_SIGNATURE_ERR_EXECUTION, context);
    }

    return ret;
}

static void GapDoCallbackSignCounterChange(SignatureRequestInfo *info)
{
    LeSignKey *signKey = NULL;
    GAP_SignCounterType signCounterType = LOCAL_SIGN_COUNTER;
    LeDeviceInfo *deviceInfo =
        ListForEachData(GapGetLeConnectionInfoBlock()->deviceList, GapFindLeConnectionDeviceByHandle, &info->handle);
    if (deviceInfo != NULL) {
        if (info->type == SIGNATURE_GENERATION) {
            signKey = &deviceInfo->localSigningInfo;
            signCounterType = LOCAL_SIGN_COUNTER;
        } else if (info->type == SIGNATURE_CONFIRMATION) {
            signKey = &deviceInfo->remoteSigningInfo;
            signCounterType = REMOTE_SIGN_COUNTER;
        }
        if (signKey == NULL) {
            return;
        }
        signKey->counter = info->counter + 1;

        for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
            if (g_leSecurityCallbacks[i].used &&
                g_leSecurityCallbacks[i].callback.leSignCounterChangeNotification) {
                g_leSecurityCallbacks[i].callback.leSignCounterChangeNotification(
                    &deviceInfo->addr, signCounterType, signKey->counter, g_leSecurityCallbacks[i].context);
            }
        }
    }
}

void GapLeGenerateSignatureResult(uint8_t status, const uint8_t *sign)
{
    LOG_INFO("%{public}s: status:0x%02x", __FUNCTION__, status);

    List *list = GapGetLeSignatureBlock()->RequestList;
    ListNode *node = ListGetFirstNode(list);
    SignatureRequestInfo *info = NULL;
    while (node != 0) {
        info = ListGetNodeData(node);
        if (info != NULL && info->processing) {
            info->processing = false;
            break;
        }
        node = ListGetNextNode(node);
    }

    if (node != NULL) {
        if (status != SMP_GENERATE_SIGN_STATUS_SUCCESS) {
            info->result = GAP_SIGNATURE_ERR_EXECUTION;
        } else {
            if (info->type == SIGNATURE_CONFIRMATION && memcmp(sign, info->signature, GAP_SIGNATURE_SIZE)) {
                info->result = GAP_SIGNATURE_ERR_ALGORITHM;
            } else {
                (void)memcpy_s(info->signature, GAP_SIGNATURE_SIZE, sign, GAP_SIGNATURE_SIZE);
                info->result = GAP_SIGNATURE_OK;
                GapDoCallbackSignCounterChange(info);
            }
        }

        GapDoSignatureCallback(info);
    }
}

int GapRequestSigningAlgorithmInfo(const BtAddr *addr)
{
    int ret;
    bool dispatched = false;
    for (uint8_t i = 0; i < GAP_LE_CALLBACK_SLOT_COUNT; i++) {
        if (g_leSecurityCallbacks[i].used && g_leSecurityCallbacks[i].callback.GapRequestSigningAlgorithmInfo) {
            g_leSecurityCallbacks[i].callback.GapRequestSigningAlgorithmInfo(addr, g_leSecurityCallbacks[i].context);
            dispatched = true;
        }
    }
    if (dispatched) {
        ret = GAP_SUCCESS;
    } else {
        ret = GAP_ERR_NOT_SUPPORT;
    }

    return ret;
}

/* Detach before notifying so the callback may re-enter safely. */
static void GapLeFailSignatureRequest(List *list, SignatureRequestInfo *info)
{
    if (list == NULL || info == NULL) {
        return;
    }
    SignatureType type = info->type;
    void *callback = info->callback;
    void *context = info->context;
    uint8_t signature[GAP_SIGNATURE_SIZE] = {0};
    (void)memcpy_s(signature, sizeof(signature), info->signature, GAP_SIGNATURE_SIZE);

    ListRemoveNode(list, info);

    if (type == SIGNATURE_GENERATION) {
        GAPSignatureGenerationResult generationCallback = (GAPSignatureGenerationResult)callback;
        if (generationCallback != NULL) {
            generationCallback(GAP_SIGNATURE_ERR_EXECUTION, signature, context);
        }
    } else if (type == SIGNATURE_CONFIRMATION) {
        GAPSignatureConfirmationResult confirmationCallback = (GAPSignatureConfirmationResult)callback;
        if (confirmationCallback != NULL) {
            confirmationCallback(GAP_SIGNATURE_ERR_EXECUTION, context);
        }
    }
}

/* Fail pending signing requests of this handle on disconnect. */
static void GapLeCancelSignatureRequests(uint16_t handle)
{
    LeSignatureBlock *signatureBlock = GapGetLeSignatureBlock();
    List *list = (signatureBlock != NULL) ? signatureBlock->RequestList : NULL;
    if (list == NULL) {
        return;
    }

    ListNode *node = ListGetFirstNode(list);
    while (node != NULL) {
        ListNode *next = ListGetNextNode(node);
        SignatureRequestInfo *info = ListGetNodeData(node);
        if (info != NULL && info->handle == handle && !info->processing) {
            GapLeFailSignatureRequest(list, info);
        }
        node = next;
    }
}

/* Cleanup LE security state on disconnect; runs before deviceInfo is freed. */
void GapLeSecurityDisconnectCleanup(LeDeviceInfo *deviceInfo)
{
    if (deviceInfo == NULL) {
        return;
    }

    uint16_t handle = deviceInfo->handle;
    BtAddr addr = deviceInfo->addr;
    GapLeRequestSecurityResult securityCallback = NULL;
    void *securityContext = NULL;

    if (deviceInfo->securityReq != NULL) {
        securityCallback = deviceInfo->securityReq->callback;
        securityContext = deviceInfo->securityReq->context;
        MEM_MALLOC.free(deviceInfo->securityReq);
        deviceInfo->securityReq = NULL;
    }
    deviceInfo->encryptionStatus = GAP_LE_NO_ENCRYPTION;

    LeBondBlock *leBondBlock = GapGetLeBondBlock();
    bool pairingInFlight = leBondBlock->isPairing && GapAddrCompare(&addr, &leBondBlock->addr);
    if (pairingInFlight) {
        if (SMP_IsPairSessionActive(handle)) {
            /* Keep latch while SMP still owns the pairing result. */
            pairingInFlight = false;
        } else {
            GapClearPairingStatus(&addr);
        }
    }

    if (securityCallback != NULL) {
        securityCallback(&addr, GAP_STATUS_FAILED, deviceInfo->encryptionStatus, securityContext);
    }
    if (pairingInFlight) {
        GapDoPairResultCallback(&addr, SMP_PAIR_STATUS_FAILED);
    }
    GapLeCancelSignatureRequests(handle);
}

#ifdef BT_STACK_TEST
bool GapLeSignatureAddGenerationRequestForTest(uint16_t handle, uint32_t counter, bool processing,
    GAPSignatureGenerationResult callback, void *context)
{
    LeSignatureBlock *signatureBlock = GapGetLeSignatureBlock();
    if (signatureBlock == NULL || signatureBlock->RequestList == NULL) {
        return false;
    }
    SignatureRequestInfo *info =
        GapAllocSignatureRequestInfo(handle, SIGNATURE_GENERATION, counter, callback, context);
    if (info == NULL) {
        return false;
    }
    info->processing = processing;
    ListAddLast(signatureBlock->RequestList, info);
    return true;
}

uint32_t GapLeSignaturePendingCountForTest(void)
{
    LeSignatureBlock *signatureBlock = GapGetLeSignatureBlock();
    if (signatureBlock == NULL || signatureBlock->RequestList == NULL) {
        return 0;
    }
    uint32_t count = 0;
    ListNode *node = ListGetFirstNode(signatureBlock->RequestList);
    while (node != NULL) {
        count++;
        node = ListGetNextNode(node);
    }
    return count;
}

void GapLeSignatureClearPendingForTest(void)
{
    LeSignatureBlock *signatureBlock = GapGetLeSignatureBlock();
    if (signatureBlock == NULL || signatureBlock->RequestList == NULL) {
        return;
    }
    ListClear(signatureBlock->RequestList);
}
#endif