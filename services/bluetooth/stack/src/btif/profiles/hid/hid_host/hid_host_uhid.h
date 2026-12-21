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

#ifndef STACK_PROFILE_HID_HOST_UHID_H
#define STACK_PROFILE_HID_HOST_UHID_H

#include <fcntl.h>
#include <pthread.h>
#include <poll.h>
#include <unistd.h>
#include <atomic>
#include <cstdint>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <linux/uhid.h>

namespace OHOS {
namespace bluetooth {
/* PnP identity reported to the input stack (from the SDP PnP record). */
struct PnpInformation {
    uint16_t vendorId;
    uint16_t productId;
    uint16_t version;
};

/* HID information handed to UHID_CREATE. */
struct HidInformation {
    uint16_t attrMask;
    uint16_t supTimeout;
    uint16_t ssrMaxLatency;
    uint16_t ssrMinTout;
    uint16_t relNum;
    uint8_t ctryCode;
    uint8_t subClass;
    uint16_t hparsVer;
    std::string serviceName;
    std::string serviceDescription;
    std::string providerName;
    std::vector<uint8_t> descInfo;
};

/**
 * @brief Userspace HID (/dev/uhid) bridge for the BR HID Host input path.
 *
 * The poll thread only reads events and sets flags; DESTROY+CREATE always runs on
 * the profile dispatcher. deviceStarted_ (UHID_START) keeps input flowing after a
 * transient UHID_CLOSE, e.g. when a sibling HID device is registered.
 *
 * BLE HOGP supports UHID input reports only; OUTPUT/FEATURE/SET_REPORT
 * downlink is not implemented in this release.
 */
class HidHostUhid {
public:
    explicit HidHostUhid(std::string address);
    ~HidHostUhid();

    int Destroy();
    int SendHidInfo(const char *devName, PnpInformation &pnpInf, HidInformation &hidInf);
    int SendData(const uint8_t *pRpt, uint16_t len);
    int Close();
    int Open();
    /* Called from HID profile dispatcher after sibling UHID_STOP (not poll thread). */
    void RecreateIfPending(const char *reason);

    static void *PollEventThread(void *arg);
    void PollEventThread_();

private:
    int WriteUhid(int fd, const struct uhid_event *ev);
    int WritePackUhid(int fd, const uint8_t *rpt, uint16_t len);
    int ClosePollThread();
    /* Start (or restart) the poller on the open fd; false when the thread cannot be created. */
    int StartPollThread();
    pthread_t CreateThread(void *(*startRoutine)(void *), void *arg);
    void SetUhidNonBlocking(int fd);
    int ReadUhidEvent();
    /* Dispatch a decoded event; the handlers below only touch flags. */
    void HandleUhidEvent(const struct uhid_event &ev);
    void HandleStartEvent();
    void HandleStopEvent();
    void HandleOpenEvent();
    void HandleCloseEvent();
    void ReadUhidOutPut(uhid_event ev);
    void ReadUhidFeature(uhid_event ev);
    void ReadUhidSetReport(uhid_event ev);
    int RecreateDevice(const char *reason);
    /* Rebuild and inject once; false means the device did not come back. */
    bool RecreateAndInject(const uint8_t *pRpt, uint16_t len, const char *reason, int &result);
    int WriteCreateEvent();
    /* Blocks the caller (profile dispatcher) until START/OPEN arrives or the timeout
     * expires; the flags are latched by the poll thread under waitLock_. */
    void WaitUntilStarted(int maxAttempts);
    /* Inject flags are written by the poll thread and read by WaitUntilStarted. */
    void SetInjectFlags(bool started, bool ready);
    void SetReadyFlag(bool ready);
    void ScheduleDeferredRecreate();
    static uint32_t NowMs();

    pthread_t pollThreadId_ = static_cast<pthread_t>(-1);
    int fd_ = -1;
    /* Two threads touch these flags: keep them atomic. waitLock_ only backs waitCond_. */
    std::atomic<bool> keepPolling_ {false};
    /* Cleared by the poller when it exits by itself, so Open() can restart it. */
    std::atomic<bool> pollThreadAlive_ {false};
    std::mutex waitLock_;
    std::condition_variable waitCond_;
    std::atomic<bool> readyForData_ {false};
    /* UHID_CLOSE after START must be ignored, a sibling HID device causes it. */
    std::atomic<bool> deviceStarted_ {false};
    /* Set on STOP; deferred PostTask / SendData rebuilds (never on poll thread). */
    std::atomic<bool> recreatePending_ {false};
    uint32_t lastRecreateMs_ = 0;
    uint32_t lastStartMs_ = 0;
    std::string address_;
    std::string cachedName_;
    PnpInformation cachedPnp_ {};
    uint8_t cachedCountry_ {0};
    std::vector<uint8_t> cachedDesc_;

    HidHostUhid(const HidHostUhid &) = delete;
    HidHostUhid &operator=(const HidHostUhid &) = delete;
};

}  // namespace bluetooth
}  // namespace OHOS

#endif  // STACK_PROFILE_HID_HOST_UHID_H
