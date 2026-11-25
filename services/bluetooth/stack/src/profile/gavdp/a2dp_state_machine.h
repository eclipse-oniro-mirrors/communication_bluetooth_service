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

#ifndef A2DP_STATE_MACHINE_H
#define A2DP_STATE_MACHINE_H

#include "base_def.h"
#include <cstdint>
#include <memory>
#include <string>

#include "a2dp_avdtp.h"
#include "a2dp_def.h"
#include "bt_def.h"
#include "btstack.h"
#include "message.h"
#include "state_machine.h"

namespace OHOS {
namespace bluetooth {
inline constexpr char A2DP_PROFILE_IDLE[] = "A2dpStateIdle";
inline constexpr char A2DP_PROFILE_CONFIG[] = "A2dpStateConfigure";
inline constexpr char A2DP_PROFILE_OPENING[] = "A2dpStateOpening";
inline constexpr char A2DP_PROFILE_OPEN[] = "A2dpStateOpen";
inline constexpr char A2DP_PROFILE_STREAMING[] = "A2dpStateStreaming";
inline constexpr char A2DP_PROFILE_CLOSING[] = "A2dpStateClosing";

class GAVDP_LOCAL A2dpStateIdle : public utility::StateMachine::State {
public:

    A2dpStateIdle(const std::string &name, utility::StateMachine &stateMachine)
        : utility::StateMachine::State(name, stateMachine)
    {
    }

    ~A2dpStateIdle() = default;

    void Entry();

    void Exit() {}

    bool Dispatch(const utility::Message &msg);

private:

    void ProcessDiscoverReq(BtAddr addr, uint8_t role, uint8_t errCode);

    void ProcessSDPFailure(BtAddr addr, uint8_t role) const;

    void ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role);

    void ProcessDisconnectReq(BtAddr addr, uint8_t role);

    void ProcessTimeout(BtAddr addr, uint8_t role);

    void ProcessSetConfigInd(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessSetConfigReq(A2dpAvdtMsgData msgData, uint8_t role);

    void SetStateName(std::string state);

    void ProcessDisconnectCfm(BtAddr addr, uint16_t handle, uint8_t role) const;
};

class GAVDP_LOCAL A2dpStateConfigure : public utility::StateMachine::State {
public:

    A2dpStateConfigure(const std::string &name, utility::StateMachine &stateMachine)
        : utility::StateMachine::State(name, stateMachine)
    {
    }

    ~A2dpStateConfigure() = default;

    void Entry() {}

    void Exit() {}

    bool Dispatch(const utility::Message &msg);

private:

    void ProcessSetConfigInd(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessDisconnectReq(BtAddr addr, uint8_t role);

    void ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role);

    void ProcessOpenInd(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessOpenCfm(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessOpenReq(BtAddr addr, uint16_t handle, uint8_t role);

    void SetStateName(std::string state);

    void ProcessDelayReportInd(A2dpAvdtMsgData msgData, uint8_t role) const;
};

class GAVDP_LOCAL A2dpStateOpening : public utility::StateMachine::State {
public:

    A2dpStateOpening(const std::string &name, utility::StateMachine &stateMachine)
        : utility::StateMachine::State(name, stateMachine)
    {
    }

    ~A2dpStateOpening() = default;

    void Entry() {}

    void Exit() {}

    bool Dispatch(const utility::Message &msg);

private:

    void ProcessDisconnectReq(BtAddr addr, uint8_t role);

    void ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role);

    void ProcessOpenCfm(A2dpAvdtMsgData msgData, uint8_t role);

    void SetStateName(std::string state);

    void ProcessDelayReportInd(A2dpAvdtMsgData msgData, uint8_t role) const;
};

class GAVDP_LOCAL A2dpStateOpen : public utility::StateMachine::State {
public:

    A2dpStateOpen(const std::string &name, utility::StateMachine &stateMachine)
        : utility::StateMachine::State(name, stateMachine)
    {
    }

    ~A2dpStateOpen() = default;

    void Entry() {}

    void Exit() {}

    bool Dispatch(const utility::Message &msg);

private:

    void ProcessTimeout(BtAddr addr, uint8_t role);

    void ProcessStartInd(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessStartCfm(BtAddr addr, uint8_t role);

    void ProcessSuspendCfm(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessSuspendReq(uint16_t handle, uint8_t role);

    void ProcessSuspendInd(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessCloseInd(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessCloseCfm(BtAddr addr, uint8_t role);

    void ProcessReconfigCfm(BtAddr addr, uint8_t role, uint16_t handle);

    void ProcessDisconnectReq(BtAddr addr, uint8_t role);

    void ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role);

    void ProcessSubOpenState(A2dpAvdtMsgData msgData, uint8_t role, int cmd);

    void SetStateName(std::string state);

    void ProcessDelayReportInd(A2dpAvdtMsgData msgData, uint8_t role) const;

    void HandleOpenCfmStart(A2dpAvdtMsgData msgData, uint8_t role);

    void HandleOpenAvdtpCmd(int cmd, A2dpAvdtMsgData msgData, uint8_t role);
};

class GAVDP_LOCAL A2dpStateStreaming : public utility::StateMachine::State {
public:

    A2dpStateStreaming(const std::string &name, utility::StateMachine &stateMachine)
        : utility::StateMachine::State(name, stateMachine)
    {
    }

    ~A2dpStateStreaming() = default;

    void Entry();

    void Exit();

    bool Dispatch(const utility::Message &msg);

private:

    void ProcessStartInd(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessStartCfm(BtAddr addr, uint8_t role);

    void ProcessSubStreamingState(A2dpAvdtMsgData msgData, uint8_t role, int cmd);

    void ProcessCloseCfm(BtAddr addr, uint8_t role);

    void ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role);

    void ProcessDisconnectReq(BtAddr addr, uint8_t role);

    void ProcessSuspendCfm(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessWriteCfm(A2dpAvdtMsgData msgData, uint8_t role);

    void ProcessSuspendReq(uint16_t handle, uint8_t role);

    void ProcessSuspendInd(A2dpAvdtMsgData msgData, uint8_t role);

    void SetStateName(std::string state);

    void ProcessDelayReportInd(A2dpAvdtMsgData msgData, uint8_t role) const;

    void HandleStreamingAvdtpCmd(int cmd, A2dpAvdtMsgData msgData, uint8_t role);
};

class GAVDP_LOCAL A2dpStateClosing : public utility::StateMachine::State {
public:

    A2dpStateClosing(const std::string &name, utility::StateMachine &stateMachine)
        : utility::StateMachine::State(name, stateMachine)
    {
    }

    ~A2dpStateClosing() = default;

    void Entry() {}

    void Exit() {}

    bool Dispatch(const utility::Message &msg);

private:

    void ProcessDisconnectInd(BtAddr addr, uint16_t handle, uint8_t role);

    void ProcessDisconnectCfm(BtAddr addr, uint16_t handle, uint8_t role);

    void ProcessCloseStreamInd(BtAddr addr, uint16_t handle, uint8_t role);

    void SetStateName(std::string state);
};

class GAVDP_LOCAL A2dpStateMachine : public utility::StateMachine {
public:

    A2dpStateMachine()
    {
        std::unique_ptr<StateMachine::State> idl = std::make_unique<A2dpStateIdle>(A2DP_PROFILE_IDLE, *this);
        std::unique_ptr<StateMachine::State> configure =
            std::make_unique<A2dpStateConfigure>(A2DP_PROFILE_CONFIG, *this);
        std::unique_ptr<StateMachine::State> opening = std::make_unique<A2dpStateOpening>(A2DP_PROFILE_OPENING, *this);
        std::unique_ptr<StateMachine::State> open = std::make_unique<A2dpStateOpen>(A2DP_PROFILE_OPEN, *this);
        std::unique_ptr<StateMachine::State> streaming =
            std::make_unique<A2dpStateStreaming>(A2DP_PROFILE_STREAMING, *this);
        std::unique_ptr<StateMachine::State> closing = std::make_unique<A2dpStateClosing>(A2DP_PROFILE_CLOSING, *this);
        Move(idl);
        Move(configure);
        Move(opening);
        Move(open);
        Move(streaming);
        Move(closing);
        InitState(A2DP_PROFILE_IDLE);
    }

    ~A2dpStateMachine() = default;

    const std::string GetStateName(void) const;
};
} // namespace bluetooth
} // namespace OHOS
#endif // A2DP_STATE_MACHINE_H
