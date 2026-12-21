/*
 * Copyright (C) 2021-2022 Huawei Device Co., Ltd.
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

#ifndef STATE_MACHINE_H
#define STATE_MACHINE_H

#include <array>
#include <map>
#include <string>
#include "base_def.h"
#include "message.h"

namespace utility {
class StateMachine {
public:
    class State {
    public:

        explicit State(const std::string &name, StateMachine &statemachine)
            : name_(name), statemachine_(statemachine){};

        explicit State(const std::string &name, StateMachine &statemachine, State &parent)
            : name_(name), statemachine_(statemachine), parent_(&parent){};

        virtual ~State(){};

        const std::string &Name() const
        {
            return name_;
        };

        void Transition(const std::string &name)
        {
            statemachine_.Transition(name);
        };

    private:
        State() = delete;

        virtual void Entry() = 0;

        virtual void Exit() = 0;

        virtual bool Dispatch(const Message &msg) = 0;

        std::string name_ {""};
        StateMachine &statemachine_;
        State* parent_ {nullptr};

        friend class StateMachine;
        State(const State &) = delete;
        State &operator=(const State &) = delete;
    };

    StateMachine() {};

    virtual ~StateMachine() {};

    void Move(std::unique_ptr<State> &state);

    void InitState(const std::string &name);

    bool ProcessMessage(const Message &msg) const;

    const State *GetState() const;

private:
    const static int STACK_DEPTH = 5;
    void Transition(const std::string &name);
    inline int GetStateDepth(State &state);

    int top_ {0};
    State* current_ {nullptr};
    std::array<State*, STACK_DEPTH> stack_ {};
    std::map<std::string, std::unique_ptr<State>> states_ {};

    StateMachine(const StateMachine &) = delete;
    StateMachine &operator=(const StateMachine &) = delete;
};
}  // namespace utility

#endif // STATE_MACHINE_H
