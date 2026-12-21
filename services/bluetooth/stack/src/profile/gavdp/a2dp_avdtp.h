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

#ifndef A2DP_AVDTP_H
#define A2DP_AVDTP_H

#include "base_def.h"
#include <cstdint>

#include "a2dp_def.h"
#include "avdtp.h"
#include "btstack.h"
#include "message.h"
#include "packet.h"

namespace OHOS {
namespace bluetooth {
class A2dpProfilePeer;
class GAVDP_LOCAL A2dpAvdtp {
public:

    explicit A2dpAvdtp(const uint8_t role);

    ~A2dpAvdtp() = default;

    static uint16_t RegisterAvdtp(AvdtRegisterParam &rcb);

    static uint16_t CreateStream(const BtAddr &addr, const uint8_t codecIndex, uint16_t &handle);

    uint16_t RegisterLocalSEP(AvdtStreamConfig cfg[], const uint8_t number) const;

    uint16_t ConnectReq(const BtAddr &addr) const;

    static uint16_t DisconnectReq(const BtAddr &addr);

    static uint16_t DiscoverReq(const BtAddr &addr, const uint8_t maxNum, uint8_t &label);

    static uint16_t GetCapabilityReq(const BtAddr &addr, const uint8_t seid, uint8_t &label);

    static uint16_t GetAllCapabilityReq(const BtAddr &addr, const uint8_t seid, uint8_t &label);

    static uint16_t SetConfigureReq(const BtAddr &addr, const uint16_t handle, const uint8_t seid,
                                    const AvdtSepConfig &cfg, uint8_t &label);

    static uint16_t OpenReq(const uint16_t handle, uint8_t &label);

    static uint16_t DelayReq(const uint16_t handle, uint8_t &label, uint16_t delayValue);

    static uint16_t CloseReq(const uint16_t handle);

    static uint16_t CloseRsp(const uint16_t handle, const uint8_t label, const uint8_t errCode);

    static uint16_t SuspendReq(const uint16_t handle, uint8_t &label);

    static uint16_t StartReq(const uint16_t handle, uint8_t &label);

    static uint16_t OpenRsp(const uint16_t handle, uint8_t label, uint8_t errCode);

    static uint16_t SuspendRsp(const uint16_t handle, const uint8_t label, const uint16_t errHandle,
                               const uint8_t errCode);

    static uint16_t StartRsp(const uint16_t handle, const uint8_t label, const uint16_t errHandle,
                             const uint8_t errCode);

    static uint16_t ReconfigureReq(const uint16_t handle, const AvdtSepConfig &cfg, uint8_t &label);

    static uint16_t AbortReq(const uint16_t handle, uint8_t &label);

    static uint16_t SetConfigureRsp(const uint16_t handle, const uint8_t label, const AvdtCategory category);

    static uint16_t ReconfigureRsp(const uint16_t handle, const uint8_t label, const AvdtCategory category);

    static uint16_t WriteStream(uint16_t handle, Packet *pkt, uint32_t timeStamp, uint8_t payloadType, uint16_t marker);

    static void ProcAvdtpEvent(uint16_t handle, const BtAddr *bdAddr, uint8_t event, const AvdtCtrlData *data,
                               uint8_t role);

    A2dpAvdtMsg *ParseAvdtpCallbackContent(const uint16_t handle, const BtAddr bdAddr, const uint8_t event,
                                           const AvdtCtrlData &data, const uint8_t role) const;

private:

    static void SwitchThreadToA2dpService(uint8_t role, BtAddr bdAddr, utility::Message msgData);

    static uint8_t ParseAvdtpDisconnectInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                           A2dpAvdtMsg &msg);

    static uint8_t ParseAvdtpConfigureInd(const uint16_t handle, const BtAddr bdAddr, const AvdtCtrlData &data,
                                          const uint8_t role, A2dpAvdtMsg &msg);

    static uint8_t ParseAvdtpReconfigureInd(const uint16_t handle, const BtAddr bdAddr, const AvdtCtrlData &data,
                                            const uint8_t role, A2dpAvdtMsg &msg);

    static bool ApplyReconfigureCodec(const std::shared_ptr<A2dpProfilePeer> &peer, const uint8_t role,
                                      const uint8_t *codecInfo, uint8_t *resultConfig);

    static uint8_t ParseAvdtpOpenInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg);

    static uint8_t ParseAvdtpCloseInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                      const AvdtCtrlData &data);

    static uint8_t ParseAvdtpCloseChannelInd(const BtAddr bdAddr, const uint16_t handle, const uint8_t role,
                                             A2dpAvdtMsg &msg);

    static uint8_t ParseAvdtpStartInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                      const AvdtCtrlData &data);

    static uint8_t ParseAvdtpSuspendInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                        A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpDelayReportInd(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                            A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpConnectCFM(const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                        const AvdtCtrlData &data);

    static uint8_t ParseAvdtpDisconnectCFM(const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg);

    static uint8_t ParseAvdtpDiscoverCFM(const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                         const AvdtCtrlData &data);

    static uint8_t ParseAvdtpGetCapabilityCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                              A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpGetALLCapCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                          A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpConfigureCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                          A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpOpenCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role, A2dpAvdtMsg &msg,
                                     const AvdtCtrlData &data);

    static uint8_t ParseAvdtpStartCFM(uint16_t handle, BtAddr bdAddr, uint8_t role, A2dpAvdtMsg &msg,
                                      const AvdtCtrlData &data);

    static uint8_t ParseAvdtpReconfigureCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                            A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpSuspendCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                        A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpStreamCloseCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                            A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpAbortCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                      const A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpAbortIND(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                      const A2dpAvdtMsg &msg, const AvdtCtrlData &data);

    static uint8_t ParseAvdtpWriteCFM(const uint16_t handle, const BtAddr bdAddr, const uint8_t role,
                                      const A2dpAvdtMsg &msg, const AvdtCtrlData &data);
    A2dpAvdtp() = delete;
    uint8_t peerRole_ = 0;
};
} // namespace bluetooth
} // namespace OHOS
#endif // A2DP_AVDTP_H
