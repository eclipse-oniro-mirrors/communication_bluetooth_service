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
#define LOG_TAG "avrcp_tg_bip"
#endif

#include "avrcp_tg_bip.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "avrcp_tg_service.h"
#include "l2cap_if.h"
#include "log.h"
#include "log_util.h"
#include "packet.h"
#include "securec.h"

namespace bluetooth {
namespace avrcp {
namespace tg {
namespace {
constexpr uint16_t BIP_L2CAP_LOCAL_MTU = 0xFFFF;
constexpr uint16_t BIP_OBEX_MAX_PKT = 0xFFFF;
/* L2CAP spec minimum SDU MTU (see l2cap_def.h); below this no OBEX frame can be carried. */
constexpr uint16_t BIP_L2CAP_MIN_PEER_MTU = 48;

constexpr int SHIFT_8 = 8;
constexpr size_t OBEX_PKT_MIN_LEN = 3;
constexpr size_t OBEX_LEN_HI_OFFSET = 1;
constexpr size_t OBEX_LEN_LO_OFFSET = 2;
constexpr size_t OBEX_SEQ_HEADER_LEN = 3;
constexpr size_t OBEX_BYTE_HEADER_LEN = 2;
constexpr size_t OBEX_UINT32_HEADER_LEN = 5;
constexpr size_t OBEX_REQ_HEADER_LEN = 3;

constexpr uint8_t OBEX_CONNECT = 0x80;
constexpr uint8_t OBEX_DISCONNECT = 0x81;
constexpr uint8_t OBEX_GET = 0x03;
constexpr uint8_t OBEX_GET_FINAL = 0x83;
constexpr uint8_t OBEX_OK = 0xA0;
constexpr uint8_t OBEX_BAD_REQUEST = 0xC0;
constexpr uint8_t OBEX_NOT_FOUND = 0xC4;
constexpr uint8_t OBEX_REQUIRED_SIZE_EXCEEDED = 0xC7;
constexpr uint8_t OBEX_HDR_TYPE = 0x42;
constexpr uint8_t OBEX_HDR_BODY __attribute__((unused)) = 0x48;
constexpr uint8_t OBEX_HDR_END_OF_BODY = 0x49;
constexpr uint8_t OBEX_HDR_WHO = 0x4A;
constexpr uint8_t OBEX_HDR_APP_PARAMS = 0x4C;
constexpr uint8_t OBEX_HDR_IMG_HANDLE = 0x30;
const char BIP_TYPE_IMG_PROPERTIES[] = "x-bt/img-properties";
const char BIP_TYPE_IMG_IMG[] = "x-bt/img-img";
const uint8_t BIP_UUID_AVRCP_IMAGE[] = {0x71, 0x63, 0xDD, 0x54, 0x4A, 0x7E, 0x11, 0xE2,
    0xB4, 0x7C, 0x00, 0x50, 0xC2, 0x49, 0x00, 0x48};
constexpr int32_t BIP_COVER_WIDTH = 200;
constexpr int32_t BIP_COVER_HEIGHT = 200;

struct BipChannel {
    RawAddress addr {};
    std::string addrStr;
    uint16_t peerMtu = L2CAP_DEFAULT_MTU;
    bool bipClientConnected = false;
    uint32_t generation = 0;
};

struct BipSession {
    uint16_t lcid = 0;
    uint32_t generation = 0;
};

RawAddress BipToRawAddress(const BtAddr &btAddr)
{
    uint8_t addr[RawAddress::kLength];
    for (size_t i = 0; i < RawAddress::kLength; ++i) {
        addr[i] = btAddr.addr[i];
    }
    return RawAddress(addr);
}

std::string BipReadableAddrText(const RawAddress &addr)
{
    RawAddress readable;
    for (size_t i = 0; i < RawAddress::kLength; ++i) {
        readable.address[i] = addr.address[RawAddress::kLength - 1 - i];
    }
    return readable.ToString();
}

std::mutex g_bipLock;
std::map<uint16_t, BipChannel> g_bipChannels;
MediaInterface *g_bipMedia = nullptr;
bool g_bipL2capRegistered = false;
uint16_t g_bipRegisteredPsm = 0;
uint32_t g_bipGeneration = 0;

void BipNotifyBipClientGone(uint16_t lcid)
{
    RawAddress addr;
    bool was = false;
    {
        std::lock_guard<std::mutex> lock(g_bipLock);
        auto it = g_bipChannels.find(lcid);
        if (it != g_bipChannels.end()) {
            was = it->second.bipClientConnected;
            it->second.bipClientConnected = false;
            addr = it->second.addr;
        }
    }
    if (was) {
        AvrcpTgService::GetInstance().SetBipClientStatus(addr, false);
    }
}

L2capConfigInfo BipMakeLocalConfig()
{
    L2capConfigInfo cfg {};
    cfg.mtu = BIP_L2CAP_LOCAL_MTU;
    cfg.flushTimeout = 0xFFFF;
    cfg.rfc.mode = L2CAP_BASIC_MODE;
    return cfg;
}

uint16_t BipReadBE16(const uint8_t *p)
{
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << SHIFT_8) | p[1]);
}

void BipAppendBE16(std::vector<uint8_t> &out, uint16_t v)
{
    out.push_back(static_cast<uint8_t>(v >> SHIFT_8));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void BipAppendSeqHeader(std::vector<uint8_t> &out, uint8_t id, const uint8_t *data, size_t len)
{
    out.push_back(id);
    BipAppendBE16(out, static_cast<uint16_t>(len + OBEX_SEQ_HEADER_LEN));
    out.insert(out.end(), data, data + len);
}

void BipFixupLength(std::vector<uint8_t> &out)
{
    if (out.size() < OBEX_PKT_MIN_LEN) {
        return;
    }
    out[OBEX_LEN_HI_OFFSET] = static_cast<uint8_t>((out.size() >> SHIFT_8) & 0xFF);
    out[OBEX_LEN_LO_OFFSET] = static_cast<uint8_t>(out.size() & 0xFF);
}

std::string BipParseImageHandle(const std::vector<uint8_t> &raw)
{
    std::string out;
    out.reserve(raw.size());
    for (uint8_t c : raw) {
        if (c == 0x00) {
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string BipXmlEscape(const std::string &value)
{
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        switch (c) {
            case '&':
                out.append("&amp;");
                break;
            case '<':
                out.append("&lt;");
                break;
            case '>':
                out.append("&gt;");
                break;
            case '"':
                out.append("&quot;");
                break;
            case '\'':
                out.append("&apos;");
                break;
            default:
                out.push_back(c);
                break;
        }
    }
    return out;
}

void BipParseHeaders(const std::vector<uint8_t> &pkt, size_t off, std::vector<uint8_t> &type,
    std::vector<uint8_t> &imgHandle, std::vector<uint8_t> &appParams)
{
    size_t pos = off;
    while (pos + 1 <= pkt.size()) {
        uint8_t id = pkt[pos];
        uint8_t hi = static_cast<uint8_t>(id & 0xC0);
        if (hi == 0x00 || hi == 0x40) {
            if (pos + OBEX_SEQ_HEADER_LEN > pkt.size()) {
                break;
            }
            uint16_t headerLen = BipReadBE16(&pkt[pos + 1]);
            if (headerLen < OBEX_SEQ_HEADER_LEN || pos + headerLen > pkt.size()) {
                break;
            }
            const uint8_t *data = &pkt[pos + OBEX_SEQ_HEADER_LEN];
            size_t dataLen = static_cast<size_t>(headerLen) - OBEX_SEQ_HEADER_LEN;
            if (id == OBEX_HDR_TYPE) {
                type.assign(data, data + dataLen);
            } else if (id == OBEX_HDR_IMG_HANDLE) {
                imgHandle.assign(data, data + dataLen);
            } else if (id == OBEX_HDR_APP_PARAMS) {
                appParams.assign(data, data + dataLen);
            }
            pos += headerLen;
        } else if (hi == 0x80) {
            pos += OBEX_BYTE_HEADER_LEN;
        } else {
            pos += OBEX_UINT32_HEADER_LEN;
        }
    }
}

bool BipGetSession(uint16_t lcid, BipSession &session)
{
    std::lock_guard<std::mutex> lock(g_bipLock);
    auto it = g_bipChannels.find(lcid);
    if (it == g_bipChannels.end()) {
        return false;
    }
    session.lcid = lcid;
    session.generation = it->second.generation;
    return true;
}

void BipSendL2cap(const BipSession &session, const std::vector<uint8_t> &data)
{
    uint16_t peerMtu = L2CAP_DEFAULT_MTU;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(g_bipLock);
        auto it = g_bipChannels.find(session.lcid);
        if (it != g_bipChannels.end() && it->second.generation == session.generation) {
            peerMtu = it->second.peerMtu;
            found = true;
        }
    }
    if (!found) {
        HILOGW("channel 0x%{public}04X gone, drop %{public}zu bytes", session.lcid, data.size());
        return;
    }
    if (data.size() > peerMtu) {
        HILOGE("response too large: %{public}zu > peerMtu %{public}u, reply error", data.size(), peerMtu);
        std::vector<uint8_t> err {OBEX_REQUIRED_SIZE_EXCEEDED, 0x00, 0x03};
        if (err.size() <= peerMtu) {
            BipSendL2cap(session, err);
        } else {
            HILOGE("peer mtu %{public}u too small for an obex error frame, drop", peerMtu);
        }
        return;
    }
    Packet *pkt = PacketMalloc(0x00, 0x00, static_cast<uint32_t>(data.size()));
    if (pkt == nullptr) {
        HILOGE("PacketMalloc failed");
        return;
    }
    PacketPayloadWrite(pkt, data.data(), 0, static_cast<uint32_t>(data.size()));
    L2CIF_SendData(session.lcid, pkt, nullptr);
    PacketFree(pkt);
}

void BipSendStatusResponse(const BipSession &session, uint8_t code)
{
    std::vector<uint8_t> out {code, 0x00, 0x03};
    BipSendL2cap(session, out);
}

void BipHandleConnect(const BipSession &session)
{
    HILOGI("obex connect, lcid=0x%{public}04X", session.lcid);
    std::vector<uint8_t> out;
    out.push_back(OBEX_OK);
    BipAppendBE16(out, 0x0003);
    out.push_back(0x10);
    out.push_back(0x00);
    BipAppendBE16(out, BIP_OBEX_MAX_PKT);
    BipAppendSeqHeader(out, OBEX_HDR_WHO, BIP_UUID_AVRCP_IMAGE, sizeof(BIP_UUID_AVRCP_IMAGE));
    BipFixupLength(out);
    BipSendL2cap(session, out);
    RawAddress addr;
    {
        std::lock_guard<std::mutex> lock(g_bipLock);
        auto it = g_bipChannels.find(session.lcid);
        if (it == g_bipChannels.end() || it->second.generation != session.generation) {
            return;
        }
        it->second.bipClientConnected = true;
        addr = it->second.addr;
    }
    AvrcpTgService::GetInstance().SetBipClientStatus(addr, true);
}

void BipHandleGetImageProperties(const BipSession &session, const std::string &handle)
{
    if (handle.empty()) {
        BipSendStatusResponse(session, OBEX_BAD_REQUEST);
        return;
    }
    std::string xml = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";
    xml.append("<image-properties version=\"1.0\"");
    xml.append(" handle=\"").append(BipXmlEscape(handle)).append("\"");
    xml.append(">\n    <native encoding=\"JPEG\" pixel=\"");
    xml.append(std::to_string(BIP_COVER_WIDTH)).append("*").append(std::to_string(BIP_COVER_HEIGHT));
    xml.append("\" />\n</image-properties>\n");
    std::vector<uint8_t> xmlBytes(xml.begin(), xml.end());

    std::vector<uint8_t> out;
    out.push_back(OBEX_OK);
    BipAppendBE16(out, 0x0003);
    BipAppendSeqHeader(out, OBEX_HDR_END_OF_BODY, xmlBytes.data(), xmlBytes.size());
    BipFixupLength(out);
    BipSendL2cap(session, out);
}

void BipHandleGetImage(const BipSession &session, const std::string &handle)
{
    if (handle.empty()) {
        BipSendStatusResponse(session, OBEX_BAD_REQUEST);
        return;
    }
    MediaInterface *media = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_bipLock);
        media = g_bipMedia;
    }
    HILOGW("album image data is not available from the media layer (media=%{public}p), "
        "reply NOT_FOUND, lcid=0x%{public}04X", media, session.lcid);
    BipSendStatusResponse(session, OBEX_NOT_FOUND);
}

void BipHandleGet(const BipSession &session, const std::vector<uint8_t> &pkt)
{
    std::vector<uint8_t> type;
    std::vector<uint8_t> imgHandleRaw;
    std::vector<uint8_t> appParams;
    BipParseHeaders(pkt, OBEX_REQ_HEADER_LEN, type, imgHandleRaw, appParams);
    std::string typeStr(type.begin(), type.end());
    std::string handle = BipParseImageHandle(imgHandleRaw);
    HILOGI("get, lcid=0x%{public}04X, type=%{public}s, handle=%{public}s, appParams=%{public}zu",
        session.lcid, typeStr.c_str(), handle.c_str(), appParams.size());
    if (typeStr == BIP_TYPE_IMG_PROPERTIES) {
        BipHandleGetImageProperties(session, handle);
        return;
    }
    if (typeStr == BIP_TYPE_IMG_IMG) {
        BipHandleGetImage(session, handle);
        return;
    }
    HILOGE("unsupported GET type: %{public}s", typeStr.c_str());
    BipSendStatusResponse(session, OBEX_BAD_REQUEST);
}

void BipRecvConnectionReq(uint16_t lcid, uint8_t id, const L2capConnectionInfo *info, uint16_t lpsm, void *ctx)
{
    (void)lpsm;
    (void)ctx;
    if (info == nullptr) {
        L2CIF_ConnectRsp(lcid, id, L2CAP_NO_RESOURCES_AVAILABLE, L2CAP_NO_FURTHER_INFORMATION_AVAILABLE, nullptr);
        return;
    }
    const RawAddress rawAddr = BipToRawAddress(info->addr);
    const std::string addrText = BipReadableAddrText(rawAddr);
    HILOGI("connect req, lcid=0x%{public}04X, addr=%{public}s", lcid,
        OHOS::bluetooth::GetEncryptAddr(addrText).c_str());
    {
        std::lock_guard<std::mutex> lock(g_bipLock);
        BipChannel ch;
        ch.addr = rawAddr;
        ch.addrStr = addrText;
        ch.generation = ++g_bipGeneration;
        g_bipChannels[lcid] = ch;
    }
    L2CIF_ConnectRsp(lcid, id, L2CAP_CONNECTION_SUCCESSFUL, L2CAP_NO_FURTHER_INFORMATION_AVAILABLE, nullptr);
    L2capConfigInfo cfg = BipMakeLocalConfig();
    L2CIF_ConfigReq(lcid, &cfg, nullptr);
}

void BipRecvConnectionRsp(uint16_t lcid, const L2capConnectionInfo *info, uint16_t result, uint16_t status, void *ctx)
{
    (void)lcid;
    (void)info;
    (void)result;
    (void)status;
    (void)ctx;
}

void BipRecvConfigReq(uint16_t lcid, uint8_t id, const L2capConfigInfo *cfg, void *ctx)
{
    (void)ctx;
    if (cfg == nullptr || cfg->mtu < BIP_L2CAP_MIN_PEER_MTU) {
        HILOGW("config req rejected, lcid=0x%{public}04X, invalid peerMtu=%{public}u",
            lcid, (cfg != nullptr) ? cfg->mtu : 0);
        L2capConfigInfo rsp {};
        rsp.mtu = L2CAP_DEFAULT_MTU;
        rsp.rfc.mode = L2CAP_BASIC_MODE;
        L2CIF_ConfigRsp(lcid, id, &rsp, L2CAP_UNACCEPTABLE_PARAMETERS, nullptr);
        return;
    }
    uint16_t peerMtu = cfg->mtu;
    HILOGI("config req, lcid=0x%{public}04X, peerMtu=%{public}u", lcid, peerMtu);
    {
        std::lock_guard<std::mutex> lock(g_bipLock);
        auto it = g_bipChannels.find(lcid);
        if (it != g_bipChannels.end()) {
            it->second.peerMtu = peerMtu;
        }
    }
    L2capConfigInfo rsp {};
    if (cfg != nullptr) {
        rsp = *cfg;
    }
    rsp.mtu = peerMtu;
    rsp.rfc.mode = L2CAP_BASIC_MODE;
    L2CIF_ConfigRsp(lcid, id, &rsp, L2CAP_SUCCESS, nullptr);
}

void BipRecvConfigRsp(uint16_t lcid, const L2capConfigInfo *cfg, uint16_t result, void *ctx)
{
    (void)ctx;
    HILOGI("config rsp, lcid=0x%{public}04X, result=%{public}u, mtu=%{public}u",
        lcid, result, (cfg != nullptr) ? cfg->mtu : 0);
}

void BipRecvDisconnectionReq(uint16_t lcid, uint8_t id, void *ctx)
{
    (void)ctx;
    HILOGI("disconnect req, lcid=0x%{public}04X", lcid);
    BipNotifyBipClientGone(lcid);
    L2CIF_DisconnectionRsp(lcid, id, nullptr);
    std::lock_guard<std::mutex> lock(g_bipLock);
    g_bipChannels.erase(lcid);
}

void BipRecvDisconnectionRsp(uint16_t lcid, void *ctx)
{
    (void)ctx;
    HILOGI("disconnect rsp, lcid=0x%{public}04X", lcid);
    BipNotifyBipClientGone(lcid);
    std::lock_guard<std::mutex> lock(g_bipLock);
    g_bipChannels.erase(lcid);
}

void BipDisconnectAbnormal(uint16_t lcid, uint8_t reason, void *ctx)
{
    (void)ctx;
    HILOGI("disconnect abnormal, lcid=0x%{public}04X, reason=%{public}u", lcid, reason);
    BipNotifyBipClientGone(lcid);
    std::lock_guard<std::mutex> lock(g_bipLock);
    g_bipChannels.erase(lcid);
}

void BipRecvData(uint16_t lcid, Packet *pkt, void *ctx)
{
    (void)ctx;
    if (pkt == nullptr) {
        return;
    }
    uint32_t size = PacketPayloadSize(pkt);
    std::vector<uint8_t> data(size);
    if (size > 0) {
        PacketPayloadRead(pkt, data.data(), 0, size);
    }
    if (data.size() < OBEX_PKT_MIN_LEN) {
        HILOGW("obex pkt too short: %{public}u", size);
        return;
    }
    uint8_t opcode = data[0];
    BipSession session;
    if (!BipGetSession(lcid, session)) {
        HILOGW("data on unknown channel 0x%{public}04X, drop", lcid);
        return;
    }
    uint16_t declaredLen = BipReadBE16(&data[OBEX_LEN_HI_OFFSET]);
    if (declaredLen > data.size()) {
        HILOGW("obex declared len %{public}u exceeds payload %{public}zu, lcid=0x%{public}04X",
            declaredLen, data.size(), lcid);
        BipSendStatusResponse(session, OBEX_BAD_REQUEST);
        return;
    }
    switch (opcode) {
        case OBEX_CONNECT:
            BipHandleConnect(session);
            break;
        case OBEX_DISCONNECT:
            HILOGI("obex disconnect, lcid=0x%{public}04X", lcid);
            BipNotifyBipClientGone(lcid);
            BipSendStatusResponse(session, OBEX_OK);
            break;
        case OBEX_GET:
        case OBEX_GET_FINAL:
            BipHandleGet(session, data);
            break;
        default:
            HILOGW("unsupported obex opcode 0x%{public}02X", opcode);
            BipSendStatusResponse(session, OBEX_BAD_REQUEST);
            break;
    }
}

void BipRemoteBusy(uint16_t lcid, uint8_t isBusy, void *ctx)
{
    (void)lcid;
    (void)isBusy;
    (void)ctx;
}

const L2capService G_BIP_L2C_SVR = {
    BipRecvConnectionReq,
    BipRecvConnectionRsp,
    BipRecvConfigReq,
    BipRecvConfigRsp,
    BipRecvDisconnectionReq,
    BipRecvDisconnectionRsp,
    BipDisconnectAbnormal,
    BipRecvData,
    BipRemoteBusy,
};
}  // namespace

bool BipStartupRegister(uint16_t psm, MediaInterface *mediaInterface)
{
    std::lock_guard<std::mutex> lock(g_bipLock);
    g_bipMedia = mediaInterface;
    if (g_bipL2capRegistered) {
        if (g_bipRegisteredPsm == psm) {
            HILOGI("bip l2cap service already registered on psm 0x%{public}04X", psm);
            return true;
        }
        HILOGE("bip l2cap service already registered on psm 0x%{public}04X, cannot serve 0x%{public}04X",
            g_bipRegisteredPsm, psm);
        return false;
    }
    int ret = L2CIF_RegisterService(psm, &G_BIP_L2C_SVR, nullptr, nullptr);
    if (ret != 0) {
        HILOGE("L2CIF_RegisterService failed, psm=0x%{public}04X, ret=%{public}d", psm, ret);
        return false;
    }
    g_bipL2capRegistered = true;
    g_bipRegisteredPsm = psm;
    HILOGI("bip l2cap server registered, psm=0x%{public}04X", psm);
    return true;
}

void BipShutdownUnregister()
{
    std::lock_guard<std::mutex> lock(g_bipLock);
    if (!g_bipL2capRegistered) {
        return;
    }
    L2CIF_DeregisterService(g_bipRegisteredPsm, nullptr);
    g_bipChannels.clear();
    g_bipL2capRegistered = false;
    g_bipRegisteredPsm = 0;
    HILOGI("bip l2cap server unregistered");
}
}  // namespace tg
}  // namespace avrcp
}  // namespace bluetooth
