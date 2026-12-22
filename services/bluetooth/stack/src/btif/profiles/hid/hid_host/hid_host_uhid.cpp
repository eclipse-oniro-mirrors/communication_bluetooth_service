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
#define LOG_TAG "bt_stack_hid_host"
#endif

#include "hid_host_uhid.h"

#include <cerrno>
#include <chrono>
#include <cstring>

#include "hid_host_device.h"
#include "hid_host_profile.h"
#include "hid_common.h"
#include "log.h"
#include "securec.h"

namespace OHOS {
namespace bluetooth {

namespace {
/* pthread_t sentinel meaning "no thread". */
constexpr pthread_t INVALID_POLL_THREAD_ID = static_cast<pthread_t>(-1);

/* The poll set holds a single fd: the uhid device. */
constexpr nfds_t POLL_FD_COUNT = 1;

/* UHID_STOP within this window after UHID_START is treated as noise. */
constexpr uint32_t UHID_EARLY_STOP_WINDOW_MS = 800;

constexpr char UHID_DEVICE_PATH[] = "/dev/uhid";

/* Bounded wait for UHID_OPEN when polling synchronously. */
constexpr int MAX_POLLING_ATTEMPTS = 10;
constexpr int POLLING_SLEEP_DURATION_US = 5000;
constexpr int US_PER_MS = 1000;
constexpr int POLL_TIMEOUT = 50;
/* Wait for UHID_START after DESTROY+CREATE (dual HID sibling registration). */
constexpr int UHID_START_WAIT_ATTEMPTS = 200;  /* 200 * 5 ms = 1 s */
/* Min gap between DESTROY+CREATE rebuilds (STOP storms / dual HID). */
constexpr uint32_t UHID_RECREATE_COOLDOWN_MS = 500;
}  // namespace

HidHostUhid::HidHostUhid(std::string address)
{
    address_ = std::move(address);
    pollThreadId_ = INVALID_POLL_THREAD_ID;
    fd_ = -1;
    keepPolling_ = false;
    readyForData_ = false;
}

HidHostUhid::~HidHostUhid()
{
    Close();
    Destroy();
}

int HidHostUhid::Open()
{
    if (fd_ >= 0 && (!pollThreadAlive_ || !keepPolling_)) {
        /* The poller exited by itself: drop the fd so a fresh UHID device is created
         * below. keepPolling_ also catches the window before pollThreadAlive_ clears. */
        HILOGW("poll thread exited, reopen uhid fd = %{public}d", fd_);
        (void)ClosePollThread();
        close(fd_);
        fd_ = -1;
    }
    if (fd_ < 0) {
        HILOGI("fd is null,creat fd");
        fd_ = open(UHID_DEVICE_PATH, O_RDWR);
        if (fd_ < 0) {
            HILOGE("open %{public}s failed", UHID_DEVICE_PATH);
            return HID_HOST_FAILURE;
        }
        HILOGI("uhid fd = %{public}d", fd_);
    } else {
        HILOGI("uhid fd is not null,fd = %{public}d", fd_);
        return HID_HOST_SUCCESS;
    }

    if (StartPollThread() != HID_HOST_SUCCESS) {
        HILOGE("create thread failed");
        /* Reset fd_, or the next Open() succeeds without a poller. */
        close(fd_);
        fd_ = -1;
        return HID_HOST_FAILURE;
    }
    return HID_HOST_SUCCESS;
}

int HidHostUhid::StartPollThread()
{
    /* Set before start: the poller clears them on self-exit. */
    pollThreadAlive_ = true;
    keepPolling_ = true;
    pthread_t threadId = CreateThread(PollEventThread, this);
    if (threadId == INVALID_POLL_THREAD_ID) {
        pollThreadAlive_ = false;
        keepPolling_ = false;
        return HID_HOST_FAILURE;
    }
    pollThreadId_ = threadId;
    return HID_HOST_SUCCESS;
}

int HidHostUhid::Close()
{
    ClosePollThread();
    return HID_HOST_SUCCESS;
}

uint32_t HidHostUhid::NowMs()
{
    using namespace std::chrono;
    return static_cast<uint32_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void HidHostUhid::WaitUntilStarted(int maxAttempts)
{
    if (maxAttempts <= 0) {
        return;
    }
    /* START/OPEN are latched by the poll thread, so wait for its notification instead
     * of polling with usleep: the old loop added up to 5 ms of latency on the fast path
     * and the caller (profile dispatcher) stays blocked until the timeout either way. */
    uint32_t timeoutMs = static_cast<uint32_t>(maxAttempts) * POLLING_SLEEP_DURATION_US / US_PER_MS;
    std::unique_lock<std::mutex> lock(waitLock_);
    (void)waitCond_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
        [this]() { return readyForData_ || deviceStarted_; });
}

void HidHostUhid::SetInjectFlags(bool started, bool ready)
{
    {
        std::lock_guard<std::mutex> lock(waitLock_);
        deviceStarted_ = started;
        readyForData_ = ready;
    }
    waitCond_.notify_all();
}

void HidHostUhid::SetReadyFlag(bool ready)
{
    {
        std::lock_guard<std::mutex> lock(waitLock_);
        readyForData_ = ready;
    }
    waitCond_.notify_all();
}

void HidHostUhid::ScheduleDeferredRecreate()
{
    std::string addr = address_;
    bool posted = HidHostProfile::GetInstance().PostTask([addr]() {
        HidHostProfile &profile = HidHostProfile::GetInstance();
        HidHostUhid *uhid = nullptr;
        HidHostDevice *device = profile.FindByAddrString(addr);
        if (device != nullptr) {
            uhid = device->GetUhid();
        } else {
            /* Also look up BLE sessions for deferred UHID rebuild. */
            HidHostBleDevice *bleDevice = profile.FindBleByAddrString(addr);
            if (bleDevice != nullptr) {
                uhid = bleDevice->GetUhid();
            }
        }
        if (uhid == nullptr) {
            return;
        }
        uhid->RecreateIfPending("deferred-after-STOP");
    });
    if (!posted) {
        /* No rebuild will run: clear it, or injections stay stuck. */
        HILOGE("post deferred recreate failed, drop pending rebuild");
        recreatePending_ = false;
    }
}

void HidHostUhid::RecreateIfPending(const char *reason)
{
    if (!recreatePending_) {
        return;
    }
    if (RecreateDevice(reason) == HID_HOST_SUCCESS) {
        WaitUntilStarted(UHID_START_WAIT_ATTEMPTS);
    }
}

int HidHostUhid::SendData(const uint8_t *pRpt, uint16_t len)
{
    /* Recreate on inject path / after STOP — never from the UHID poll thread. */
    if (fd_ >= 0 && recreatePending_) {
        (void)RecreateDevice("pending-after-STOP");
        WaitUntilStarted(UHID_START_WAIT_ATTEMPTS);
    }
    if (fd_ >= 0) {
        WaitUntilStarted(MAX_POLLING_ATTEMPTS);
    }
    /* After UHID_START keep injecting even if CLOSE briefly cleared readyForData_. */
    if (fd_ >= 0 && (readyForData_ || deviceStarted_)) {
        int ret = WritePackUhid(fd_, pRpt, len);
        if (ret == HID_HOST_SUCCESS) {
            return HID_HOST_SUCCESS;
        }
        HILOGE("UHID_INJECT fail ret=%{public}d started=%{public}d ready=%{public}d len=%{public}d",
            ret, deviceStarted_ ? 1 : 0, readyForData_ ? 1 : 0, len);
        /* Kernel often returns EIO after STOP; rebuild and retry once. */
        int retry = HID_HOST_FAILURE;
        if (RecreateAndInject(pRpt, len, "inject-fail", retry)) {
            return retry;
        }
        return ret;
    }
    int blocked = HID_HOST_FAILURE;
    if (fd_ >= 0 && RecreateAndInject(pRpt, len, "inject-blocked", blocked)) {
        return blocked;
    }
    HILOGE("UHID_INJECT blocked fd=%{public}d ready=%{public}d started=%{public}d pending=%{public}d "
              "len=%{public}d",
        fd_, readyForData_ ? 1 : 0, deviceStarted_ ? 1 : 0, recreatePending_ ? 1 : 0, len);
    return HID_HOST_FAILURE;
}

bool HidHostUhid::RecreateAndInject(const uint8_t *pRpt, uint16_t len, const char *reason, int &result)
{
    result = HID_HOST_FAILURE;
    if (RecreateDevice(reason) != HID_HOST_SUCCESS) {
        return false;
    }
    WaitUntilStarted(UHID_START_WAIT_ATTEMPTS);
    if (!readyForData_ && !deviceStarted_) {
        return false;
    }
    result = WritePackUhid(fd_, pRpt, len);
    return true;
}

int HidHostUhid::WriteCreateEvent()
{
    if (fd_ < 0 || cachedDesc_.empty()) {
        return HID_HOST_FAILURE;
    }
    struct uhid_event ev;
    if (memset_s(&ev, sizeof(ev), 0, sizeof(ev)) != EOK) {
        HILOGE("memset_s failed");
        return HID_HOST_FAILURE;
    }
    ev.type = UHID_CREATE;
    if (strncpy_s((char *)ev.u.create.name, sizeof(ev.u.create.name), cachedName_.c_str(),
        sizeof(ev.u.create.name) - 1) != EOK) {
        HILOGE("strncpy error");
    }
    int uniqLength = snprintf_s(reinterpret_cast<char *>(ev.u.create.uniq), sizeof(ev.u.create.uniq),
        address_.length(), "%s", address_.c_str());
    if (uniqLength < 0) {
        HILOGE("snprintf uniq error");
    }
    ev.u.create.rd_size = static_cast<__u16>(cachedDesc_.size());
    ev.u.create.rd_data = cachedDesc_.data();
    ev.u.create.bus = BUS_BLUETOOTH;
    ev.u.create.vendor = cachedPnp_.vendorId;
    ev.u.create.product = cachedPnp_.productId;
    ev.u.create.version = cachedPnp_.version;
    ev.u.create.country = cachedCountry_;
    return WriteUhid(fd_, &ev);
}

int HidHostUhid::RecreateDevice(const char *reason)
{
    if (fd_ < 0 || cachedDesc_.empty()) {
        recreatePending_ = false;
        return HID_HOST_FAILURE;
    }
    uint32_t now = NowMs();
    if (lastRecreateMs_ != 0 && (now - lastRecreateMs_) < UHID_RECREATE_COOLDOWN_MS) {
        HILOGW("skip recreate (cooldown) reason=%{public}s", reason != nullptr ? reason : "");
        return HID_HOST_FAILURE;
    }
    HILOGW("recreate UHID reason=%{public}s descLen=%{public}zu", reason != nullptr ? reason : "", cachedDesc_.size());
    struct uhid_event destroyEv;
    if (memset_s(&destroyEv, sizeof(destroyEv), 0, sizeof(destroyEv)) != EOK) {
        HILOGE("memset_s failed");
        return HID_HOST_FAILURE;
    }
    destroyEv.type = UHID_DESTROY;
    (void)WriteUhid(fd_, &destroyEv);
    SetInjectFlags(false, false);
    recreatePending_ = false;
    lastRecreateMs_ = now;
    int ret = WriteCreateEvent();
    if (ret != HID_HOST_SUCCESS) {
        HILOGE("CREATE after DESTROY failed ret=%{public}d", ret);
        return HID_HOST_FAILURE;
    }
    return HID_HOST_SUCCESS;
}

int HidHostUhid::SendHidInfo(const char *devName, PnpInformation &pnpInf, HidInformation &hidInf)
{
    if (fd_ < 0) {
        HILOGE("Error: fd = %{public}d, dscp_len = %{public}zu", fd_, hidInf.descInfo.size());
        return HID_HOST_FAILURE;
    }
    if (hidInf.descInfo.empty()) {
        HILOGE("missing HID descriptor");
        return HID_HOST_FAILURE;
    }

    cachedName_ = (devName != nullptr) ? devName : "";
    cachedPnp_ = pnpInf;
    cachedCountry_ = hidInf.ctryCode;
    cachedDesc_ = hidInf.descInfo;

    int ret = WriteCreateEvent();
    HILOGI("wrote descriptor to fd = %{public}d, dscp_len = %{public}zu,result = %{public}d",
        fd_, hidInf.descInfo.size(), ret);

    if (ret) {
        HILOGE("Error: failed to send DSCP, result = %{public}d", ret);
        /* Stop the poll thread before closing the fd, otherwise it spins on POLLNVAL. */
        ClosePollThread();
        close(fd_);
        fd_ = -1;
        return HID_HOST_FAILURE;
    }
    return HID_HOST_SUCCESS;
}

int HidHostUhid::Destroy()
{
    SetInjectFlags(false, false);
    if (fd_ >= 0) {
        struct uhid_event ev;
        if (memset_s(&ev, sizeof(ev), 0, sizeof(ev)) != EOK) {
            HILOGE("memset_s failed");
            return HID_HOST_FAILURE;
        }
        ev.type = UHID_DESTROY;
        WriteUhid(fd_, &ev);
        HILOGI("Closing fd=%{public}d", fd_);
        close(fd_);
        fd_ = -1;
    }
    return HID_HOST_SUCCESS;
}

int HidHostUhid::WriteUhid(int fd, const struct uhid_event *ev)
{
    ssize_t ret;
    do {
    } while ((ret = write(fd, ev, sizeof(*ev))) == -1 && errno == EINTR);
    if (ret < 0) {
        int rtn = errno;
        HILOGE("Cannot write to uhid:%{public}s", strerror(errno));
        return rtn;
    } else if (ret != static_cast<ssize_t>(sizeof(*ev))) {
        HILOGE("Wrong size written to uhid: %{public}zd != %{public}zu", ret,
            sizeof(*ev));
        return EFAULT;
    }
    return HID_HOST_SUCCESS;
}

int HidHostUhid::WritePackUhid(int fd, const uint8_t *rpt, uint16_t len)
{
    struct uhid_event ev;
    if (memset_s(&ev, sizeof(ev), 0, sizeof(ev)) != EOK) {
        HILOGE("memset_s failed");
        return HID_HOST_FAILURE;
    }
    ev.type = UHID_INPUT;
    if (len > sizeof(ev.u.input.data)) {
        HILOGE("Report size greater than allowed size");
        return HID_HOST_FAILURE;
    }
    ev.u.input.size = len;
    if (memcpy_s(ev.u.input.data, sizeof(ev.u.input.data), rpt, len) != EOK) {
        HILOGE("memcpy error");
        return HID_HOST_FAILURE;
    }
    return WriteUhid(fd, &ev);
}

int HidHostUhid::ClosePollThread()
{
    HILOGI("close uhid poll thread");
    SetReadyFlag(false);
    keepPolling_ = false;
    /* The poller may have exited by itself: join only a valid thread id. */
    if (pollThreadId_ != INVALID_POLL_THREAD_ID) {
        pthread_join(pollThreadId_, nullptr);
        pollThreadId_ = INVALID_POLL_THREAD_ID;
    }
    pollThreadAlive_ = false;
    return HID_HOST_SUCCESS;
}

pthread_t HidHostUhid::CreateThread(void *(*startRoutine)(void *), void *arg)
{
    HILOGI("create_thread: entered");
    pthread_attr_t threadAttr;
    if (pthread_attr_init(&threadAttr) != 0) {
        HILOGE("pthread_attr_init failed");
        return INVALID_POLL_THREAD_ID;
    }
    (void)pthread_attr_setdetachstate(&threadAttr, PTHREAD_CREATE_JOINABLE);
    pthread_t threadId = INVALID_POLL_THREAD_ID;
    int ret = pthread_create(&threadId, &threadAttr, startRoutine, arg);
    /* Every path must release the attribute object, including the failure one. */
    (void)pthread_attr_destroy(&threadAttr);
    if (ret != 0) {
        HILOGE("pthread_create : %{public}s", strerror(ret));
        return INVALID_POLL_THREAD_ID;
    }
    HILOGI("%{public}lu: threadcreated successfully",
        static_cast<unsigned long>(threadId));
    return threadId;
}

void *HidHostUhid::PollEventThread(void *arg)
{
    auto *uhid = static_cast<HidHostUhid *>(arg);
    if (uhid != nullptr) {
        uhid->PollEventThread_();
    } else {
        HILOGE("Thread creat fail,uhid is null");
    }
    return nullptr;
}

void HidHostUhid::PollEventThread_()
{
    HILOGI("Thread:%{public}lu, fd:%{public}d execute",
        static_cast<unsigned long>(pollThreadId_), fd_);
    struct pollfd pfds[POLL_FD_COUNT];
    keepPolling_ = true;
    pfds[0].fd = fd_;
    pfds[0].events = POLLIN;
    SetUhidNonBlocking(fd_);

    while (keepPolling_) {
        int ret;
        do {
        } while ((ret = poll(pfds, POLL_FD_COUNT, POLL_TIMEOUT)) == -1 && errno == EINTR);
        if (ret < 0) {
            HILOGE("Cannot poll for fds: %{public}s", strerror(errno));
            /* Clear keepPolling_ first, or Open() sees a live fd without a poller. */
            keepPolling_ = false;
            pollThreadAlive_ = false;
            break;
        }
        if ((pfds[0].revents & POLLERR) != 0 || (pfds[0].revents & POLLHUP) != 0 ||
            (pfds[0].revents & POLLNVAL) != 0) {
            /* The fd was closed under us: exit instead of spinning on the ready event. */
            HILOGE("uhid fd is gone, revents=0x%{public}x", static_cast<unsigned int>(pfds[0].revents));
            keepPolling_ = false;
            pollThreadAlive_ = false;
            break;
        }
        if (pfds[0].revents & POLLIN) {
            HILOGI("POLLIN");
            ret = ReadUhidEvent();
            if (ret != 0) {
                keepPolling_ = false;
                pollThreadAlive_ = false;
                break;
            }
        }
    }
    HILOGI("exit");
    /* Keep pollThreadId_ valid: ClosePollThread() must still join this exited thread.
     * pollThreadAlive_ tells Open() that the fd has no poller any more. */
    keepPolling_ = false;
    pollThreadAlive_ = false;
}

void HidHostUhid::SetUhidNonBlocking(int fd)
{
    int opts = fcntl(fd, F_GETFL);
    if (opts < 0) {
        HILOGE("Getting flags failed (%{public}s)", strerror(errno));
        return;
    }
    if (fcntl(fd, F_SETFL, opts | O_NONBLOCK) < 0) {
        HILOGE("Setting non-blocking flag failed (%{public}s)", strerror(errno));
    }
}

int HidHostUhid::ReadUhidEvent()
{
    struct uhid_event ev;
    ssize_t ret;
    if (memset_s(&ev, sizeof(ev), 0, sizeof(ev)) != EOK) {
        HILOGE("memset_s failed");
        return HID_HOST_FAILURE;
    }
    do {
    } while ((ret = read(fd_, &ev, sizeof(ev))) == -1 && errno == EINTR);

    if (ret <= 0) {
        HILOGE("read err");
        return HID_HOST_FAILURE;
    }
    HILOGI("ev.type:%{public}d", ev.type);
    HandleUhidEvent(ev);
    return HID_HOST_SUCCESS;
}

void HidHostUhid::HandleUhidEvent(const struct uhid_event &ev)
{
    switch (ev.type) {
        case UHID_START:
            HandleStartEvent();
            break;
        case UHID_STOP:
            HandleStopEvent();
            break;
        case UHID_OPEN:
            HandleOpenEvent();
            break;
        case UHID_CLOSE:
            HandleCloseEvent();
            break;
        case UHID_OUTPUT:
            ReadUhidOutPut(ev);
            break;
        case UHID_OUTPUT_EV:
            HILOGI("UHID_OUTPUT_EV from uhid-dev");
            break;
        case UHID_FEATURE:
            ReadUhidFeature(ev);
            break;
        case UHID_SET_REPORT:
            ReadUhidSetReport(ev);
            break;
        default:
            HILOGI("Invalid event from uhid-dev: %{public}u", ev.type);
            break;
    }
}

/* UHID_START: hid-generic took over the device, injection becomes possible. */
void HidHostUhid::HandleStartEvent()
{
    HILOGI("UHID_START from uhid-dev");
    SetInjectFlags(true, true);
    lastStartMs_ = NowMs();
}

/* Early STOP is noise; a later STOP keeps the inject flags and rebuilds. */
void HidHostUhid::HandleStopEvent()
{
    HILOGI("UHID_STOP from uhid-dev started=%{public}d", deviceStarted_ ? 1 : 0);
    if (lastStartMs_ != 0 && (NowMs() - lastStartMs_) < UHID_EARLY_STOP_WINDOW_MS) {
        HILOGI("ignore early STOP after START");
        return;
    }
    recreatePending_ = true;
    ScheduleDeferredRecreate();
}

void HidHostUhid::HandleOpenEvent()
{
    HILOGI("UHID_OPEN from uhid-dev");
    SetReadyFlag(true);
}

/* Keep injecting after START; the kernel still accepts INPUT while started. */
void HidHostUhid::HandleCloseEvent()
{
    bool started = false;
    {
        std::lock_guard<std::mutex> lock(waitLock_);
        started = deviceStarted_;
        if (!started) {
            readyForData_ = false;
        }
    }
    HILOGI("UHID_CLOSE from uhid-dev started=%{public}d", started ? 1 : 0);
    waitCond_.notify_all();
}

/* BLE UHID output/feature/set-report downlink is not implemented yet. */
void HidHostUhid::ReadUhidOutPut(uhid_event ev)
{
    (void)ev;
    HILOGI("UHID_OUTPUT ignored (BLE output report downlink unsupported)");
}

void HidHostUhid::ReadUhidFeature(uhid_event ev)
{
    HILOGI("UHID_FEATURE ignored (BLE feature report downlink unsupported) id=%{public}d rnum=%{public}d",
        ev.u.feature.id, ev.u.feature.rnum);
}

void HidHostUhid::ReadUhidSetReport(uhid_event ev)
{
    HILOGI("UHID_SET_REPORT ignored (BLE set-report downlink unsupported) id=%{public}d size=%{public}u",
        ev.u.set_report.id, ev.u.set_report.size);
}

}  // namespace bluetooth
}  // namespace OHOS
