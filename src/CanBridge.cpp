// SPDX-License-Identifier: MIT
// =============================================================================
// CanBridge.cpp
//
// Original work, MIT licensed (see LICENSE). Calls the Vector SIL Kit API
// (c) Vector Informatik GmbH, MIT, and the Corellium CoreModel API
// (c) Corellium Inc., Apache-2.0. See THIRD_PARTY_NOTICES.md.
// =============================================================================

#include "CanBridge.hpp"

// SIL Kit headers
#include "silkit/SilKit.hpp"
#include "silkit/services/all.hpp"
#include "silkit/services/can/all.hpp"
#include "silkit/services/orchestration/all.hpp"
#include "silkit/services/orchestration/string_utils.hpp"

// CoreModel header (C library)
extern "C" {
#include "coremodel.h"
}

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <iostream>
#include <stdexcept>
#include <sys/select.h>
#include <unistd.h>

using namespace SilKit::Services::Can;
using namespace SilKit::Services::Orchestration;
using namespace std::chrono_literals;

namespace {

/// Upper bound for each cross-thread queue; frames beyond this are dropped.
constexpr std::size_t kMaxQueuedFrames = 4096;

/// Largest data field CoreModel's CAN interface accepts (see coremodel.c).
constexpr std::size_t kMaxDataLen = 2048;

/// Write end of the wake-up pipe for the CoreModel loop (-1 = none).
/// A plain int so requestStop() stays async-signal-safe.
volatile int g_wakeFd = -1;

// =============================================================================
// DLC handling
//
// CoreModel interprets the DLC field of the control word like this
// (see coremodel.c, coremodel_advance_if_can / coremodel_can_rx):
//
//     dlc <  16 : classic / FD DLC code  → 0..8, 12, 16, 20, 24, 32, 48, 64
//     dlc >= 16 : CAN XL style           → length = dlc + 1
//
// It is NOT a raw byte count.
// =============================================================================

// Mirrors coremodel_can_datalen[] in Corellium's coremodel.c (Apache-2.0) so
// that lengths are encoded exactly as CoreModel decodes them. The values are
// the standard CAN FD DLC table.
constexpr uint8_t kDlcToLen[16] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64
};

/// Number of data bytes described by the DLC field of a CoreModel ctrl word.
std::size_t ctrlDataLen(uint64_t ctrl0)
{
    const uint64_t dlc = (ctrl0 & CAN_CTRL_DLC_MASK) >> CAN_CTRL_DLC_SHIFT;
    return (dlc < 16) ? kDlcToLen[dlc] : static_cast<std::size_t>(dlc) + 1;
}

/// Pick the CoreModel DLC field for `len` bytes. Lengths without an exact
/// DLC code (e.g. 10 bytes) are rounded up and `padded` is set accordingly.
bool encodeLen(std::size_t len, uint64_t& dlcField, std::size_t& padded)
{
    if (len > kMaxDataLen) return false;
    if (len <= 64) {
        for (uint8_t code = 0; code < 16; ++code) {
            if (kDlcToLen[code] >= len) {
                dlcField = code;
                padded   = kDlcToLen[code];
                return true;
            }
        }
    }
    dlcField = len - 1;
    padded   = len;
    return true;
}

bool hasFlag(CanFrameFlagMask flags, CanFrameFlag f)
{
    return (flags & static_cast<CanFrameFlagMask>(f)) != 0;
}

// =============================================================================
// Frame conversion: SIL Kit CanFrame  ↔  CoreModel ctrl words
//
// The control-word layout below is defined by Corellium's coremodel.h
// (CAN_CTRL_* / CAN_CTRL1_*, Apache-2.0); this code only uses those macros.
//
//  ctrl[0]:  bit 49 XLF | bit 48 FDF | 46:36 ID | 35 RTR | 34 IDE |
//            33:16 EID | 14 EDL | 12 BRS | 11 ESI | 10:0 DLC
//  ctrl[1]:  bit 59 SEC | 58:51 SDT | 50:43 VCID | 42:32 PRIO | 31:0 AF
//            (CAN XL only; XL support is untested)
// =============================================================================

/// Build a WireCanMsg from a SIL Kit CanFrame. Returns false if unsupported.
bool silKitFrameToWire(const CanFrame& frame, WireCanMsg& out)
{
    const bool rtr = hasFlag(frame.flags, CanFrameFlag::Rtr);

    uint64_t    dlcField = 0;
    std::size_t padded   = 0;
    std::size_t len      = rtr ? kDlcToLen[frame.dlc & 0xF] : frame.dataField.size();
    if (!encodeLen(len, dlcField, padded)) return false;

    uint64_t ctrl = dlcField << CAN_CTRL_DLC_SHIFT;

    if (hasFlag(frame.flags, CanFrameFlag::Ide)) {
        // 29-bit ID: bits 28:18 → ID field, bits 17:0 → EID field
        const uint32_t id29 = frame.canId & 0x1FFF'FFFFu;
        ctrl |= CAN_CTRL_IDE;
        ctrl |= static_cast<uint64_t>(id29 >> 18) << CAN_CTRL_ID_SHIFT;
        ctrl |= static_cast<uint64_t>(id29 & 0x3'FFFFu) << CAN_CTRL_EID_SHIFT;
    } else {
        ctrl |= static_cast<uint64_t>(frame.canId & 0x7FFu) << CAN_CTRL_ID_SHIFT;
    }

    if (rtr) ctrl |= CAN_CTRL_RTR;
    if (hasFlag(frame.flags, CanFrameFlag::Fdf)) ctrl |= CAN_CTRL_FDF | CAN_CTRL_EDL;
    if (hasFlag(frame.flags, CanFrameFlag::Brs)) ctrl |= CAN_CTRL_BRS;
    if (hasFlag(frame.flags, CanFrameFlag::Esi)) ctrl |= CAN_CTRL_ESI;

    uint64_t ctrl1 = 0;
    if (hasFlag(frame.flags, CanFrameFlag::Xlf)) {
        ctrl |= CAN_CTRL_XLF;
        if (hasFlag(frame.flags, CanFrameFlag::Sec)) ctrl1 |= CAN_CTRL1_SEC;
        ctrl1 |= static_cast<uint64_t>(frame.sdt)  << CAN_CTRL1_SDT_SHIFT;
        ctrl1 |= static_cast<uint64_t>(frame.vcid) << CAN_CTRL1_VCID_SHIFT;
        ctrl1 |= static_cast<uint64_t>(frame.canId & 0x7FFu) << CAN_CTRL1_PRIO_SHIFT;
        ctrl1 |= static_cast<uint64_t>(frame.af)   << CAN_CTRL1_AF_SHIFT;
    }

    out.ctrl[0] = ctrl;
    out.ctrl[1] = ctrl1;
    out.data.assign(padded, 0);
    if (!rtr)
        std::copy(frame.dataField.begin(), frame.dataField.end(), out.data.begin());
    return true;
}

/// Build a SIL Kit CanFrame from a wire message. The frame's dataField points
/// into `msg.data`, so `msg` must outlive the returned frame.
CanFrame wireToSilKitFrame(const WireCanMsg& msg)
{
    const uint64_t c0 = msg.ctrl[0];
    const uint64_t c1 = msg.ctrl[1];

    CanFrame frame{};
    CanFrameFlagMask flags = 0;

    const std::size_t len = ctrlDataLen(c0);
    const bool xl  = (c0 & CAN_CTRL_XLF) != 0;
    const bool rtr = ((c0 & CAN_CTRL_IDE) ? (c0 & CAN_CTRL_ERTR) : (c0 & CAN_CTRL_RTR)) != 0;  // IDE frames carry RTR in ERTR (bit 15); bit 35 is SRR there (always recessive)

    if (c0 & CAN_CTRL_IDE) {
        flags |= static_cast<CanFrameFlagMask>(CanFrameFlag::Ide);
        const uint32_t sid = static_cast<uint32_t>((c0 & CAN_CTRL_ID_MASK) >> CAN_CTRL_ID_SHIFT);
        const uint32_t eid = static_cast<uint32_t>((c0 & CAN_CTRL_EID_MASK) >> CAN_CTRL_EID_SHIFT);
        frame.canId = (sid << 18) | eid;
    } else {
        frame.canId = static_cast<uint32_t>((c0 & CAN_CTRL_ID_MASK) >> CAN_CTRL_ID_SHIFT);
    }

    if (rtr)                 flags |= static_cast<CanFrameFlagMask>(CanFrameFlag::Rtr);
    if (c0 & CAN_CTRL_FDF)   flags |= static_cast<CanFrameFlagMask>(CanFrameFlag::Fdf);
    if (c0 & CAN_CTRL_BRS)   flags |= static_cast<CanFrameFlagMask>(CanFrameFlag::Brs);
    if (c0 & CAN_CTRL_ESI)   flags |= static_cast<CanFrameFlagMask>(CanFrameFlag::Esi);

    if (xl) {
        flags |= static_cast<CanFrameFlagMask>(CanFrameFlag::Xlf);
        if (c1 & CAN_CTRL1_SEC) flags |= static_cast<CanFrameFlagMask>(CanFrameFlag::Sec);
        frame.sdt  = static_cast<uint8_t>((c1 & CAN_CTRL1_SDT_MASK)  >> CAN_CTRL1_SDT_SHIFT);
        frame.vcid = static_cast<uint8_t>((c1 & CAN_CTRL1_VCID_MASK) >> CAN_CTRL1_VCID_SHIFT);
        frame.af   = static_cast<uint32_t>((c1 & CAN_CTRL1_AF_MASK)  >> CAN_CTRL1_AF_SHIFT);
        frame.dlc  = static_cast<uint16_t>(len ? len - 1 : 0);   // XL DLC = length - 1
    } else {
        frame.dlc  = static_cast<uint16_t>((c0 & CAN_CTRL_DLC_MASK) >> CAN_CTRL_DLC_SHIFT);
    }

    frame.flags = flags;
    if (!rtr && len > 0 && msg.data.size() >= len)
        frame.dataField = SilKit::Util::Span<const uint8_t>(msg.data.data(), len);
    return frame;
}

void wakeCoreModelLoop()
{
    const int fd = g_wakeFd;
    if (fd >= 0) {
        const char b = 1;
        // Non-blocking pipe; if it is full a wake-up is already pending.
        ssize_t r = ::write(fd, &b, 1);
        (void)r;
    }
}

} // anonymous namespace

// =============================================================================
// CoreModel C-callback shims
// =============================================================================

static int cm_can_tx(void* priv, uint64_t* ctrl, uint8_t* data)
{
    static_cast<CanBridge*>(priv)->onVmTx(
        ctrl, data, static_cast<uint32_t>(ctrlDataLen(ctrl[0])));
    return CAN_ACK;
}

static void cm_can_rxcomplete(void* priv, int nak)
{
    static_cast<CanBridge*>(priv)->onVmRxComplete(nak);
}

static const coremodel_can_func_t k_canFuncs = { cm_can_tx, cm_can_rxcomplete };

// =============================================================================
// CanBridge
// =============================================================================

CanBridge::CanBridge(const BridgeConfig& cfg)
    : m_cfg(cfg)
{}

CanBridge::~CanBridge()
{
    requestStop();
    if (m_fwdThread.joinable()) m_fwdThread.join();
    if (m_cmThread.joinable())  m_cmThread.join();
    g_wakeFd = -1;
}

void CanBridge::requestStop()
{
    // Only touches an atomic and write(2): safe from a signal handler.
    m_running = false;
    wakeCoreModelLoop();
}

void CanBridge::run()
{
    m_running = true;

    initSilKit();

    auto* lifecycle = m_participant->CreateLifecycleService(
        {OperationMode::Autonomous});

    lifecycle->SetCommunicationReadyHandler([this]() {
        std::cout << "[SilKit] Communication ready — configuring CAN controller.\n";
        m_canCtrl->SetBaudRate(m_cfg.baudRate, m_cfg.baudRateFD, m_cfg.baudRateXL);
        m_canCtrl->Start();
        m_canStarted = true;
        std::cout << "[SilKit] CAN controller started on network '"
                  << m_cfg.networkName << "'.\n";
    });

    lifecycle->SetStopHandler([this]() {
        std::cout << "[SilKit] Lifecycle stop triggered.\n";
        requestStop();
    });

    lifecycle->SetShutdownHandler([]() {
        std::cout << "[SilKit] Lifecycle shutdown.\n";
    });

    auto finalStateFuture = lifecycle->StartLifecycle();

    m_cmThread  = std::thread(&CanBridge::coreModelLoop, this);
    m_fwdThread = std::thread(&CanBridge::silKitForwardLoop, this);

    std::cout << "[Bridge] Running — press Ctrl-C to stop.\n";

    while (m_running)
        std::this_thread::sleep_for(100ms);

    lifecycle->Stop("Bridge shutting down");
    const auto finalState = finalStateFuture.get();
    std::cout << "[SilKit] Final state: " << to_string(finalState) << "\n";

    if (m_fwdThread.joinable()) m_fwdThread.join();
    if (m_cmThread.joinable())  m_cmThread.join();

    teardownSilKit();
}

// ---------------------------------------------------------------------------
void CanBridge::initSilKit()
{
    const std::string configYaml = R"(
Description: CoreModel CAN Bridge participant
Logging:
  Sinks:
    - Type: Stdout
      Level: Info
)";

    auto config = SilKit::Config::ParticipantConfigurationFromString(configYaml);

    std::cout << "[SilKit] Creating participant '" << m_cfg.participantName
              << "' at " << m_cfg.registryUri << " ...\n";

    m_participant = SilKit::CreateParticipant(
        config, m_cfg.participantName, m_cfg.registryUri);

    m_canCtrl = m_participant->CreateCanController(
        m_cfg.controllerName, m_cfg.networkName);

    // SIL Kit bus → VM. RX only: frames sent by other participants.
    m_canCtrl->AddFrameHandler(
        [this](ICanController*, const CanFrameEvent& event)
        {
            WireCanMsg msg;
            if (!silKitFrameToWire(event.frame, msg)) {
                std::cerr << "[SilKit→VM] Dropping frame ID=0x" << std::hex
                          << event.frame.canId << std::dec
                          << ": data field too large.\n";
                return;
            }

            std::cout << "[SilKit→VM] CAN ID=0x" << std::hex << event.frame.canId
                      << std::dec << " DLC=" << event.frame.dlc
                      << " bytes=" << event.frame.dataField.size() << "\n";

            enqueueToVM(std::move(msg));
        },
        static_cast<SilKit::Services::DirectionMask>(
            SilKit::Services::TransmitDirection::RX));

    m_canCtrl->AddFrameTransmitHandler(
        [](ICanController*, const CanFrameTransmitEvent& event)
        {
            if (event.status != CanTransmitStatus::Transmitted) {
                std::cerr << "[SilKit] TX failed — status="
                          << static_cast<int>(event.status) << "\n";
            }
        });

    std::cout << "[SilKit] Participant and CAN controller created.\n";
}

void CanBridge::teardownSilKit()
{
    m_canCtrl = nullptr;
    m_participant.reset();
}

// ---------------------------------------------------------------------------
// CoreModel thread
//
// Owns every coremodel_* call. Instead of coremodel_mainloop() (which sleeps
// for its whole timeout) it runs its own select() loop that also watches a
// wake-up pipe, so queued SIL Kit frames and stop requests are handled
// immediately.
// ---------------------------------------------------------------------------
void CanBridge::coreModelLoop()
{
    int wakePipe[2] = {-1, -1};
    if (::pipe(wakePipe) != 0) {
        std::cerr << "[CoreModel] pipe() failed.\n";
        requestStop();
        return;
    }
    for (int fd : wakePipe) {
        const int fl = ::fcntl(fd, F_GETFL, 0);
        ::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    }
    g_wakeFd = wakePipe[1];

    auto cleanupPipe = [&]() {
        g_wakeFd = -1;
        ::close(wakePipe[0]);
        ::close(wakePipe[1]);
    };

    std::cout << "[CoreModel] Connecting to " << m_cfg.vmTarget << " ...\n";

    if (coremodel_connect(&m_cm, m_cfg.vmTarget.c_str()) != 0 || !m_cm) {
        std::cerr << "[CoreModel] Connection failed — check VM address and port.\n";
        m_cm = nullptr;
        cleanupPipe();
        requestStop();
        return;
    }
    std::cout << "[CoreModel] Connected.\n";

    // ── Enumerate devices ──────────────────────────────────────────────────
    coremodel_device_list_t* devList = coremodel_list(m_cm);
    bool found = false;

    std::cout << "[CoreModel] Available devices:\n";
    if (devList) {
        for (coremodel_device_list_t* d = devList; d->type != COREMODEL_INVALID; ++d) {
            const char* typeName = "UNKNOWN";
            switch (d->type) {
                case COREMODEL_UART:  typeName = "UART";  break;
                case COREMODEL_I2C:   typeName = "I2C";   break;
                case COREMODEL_SPI:   typeName = "SPI";   break;
                case COREMODEL_GPIO:  typeName = "GPIO";  break;
                case COREMODEL_USBH:  typeName = "USBH";  break;
                case COREMODEL_CAN:   typeName = "CAN";   break;
                case COREMODEL_ETH:   typeName = "ETH";   break;
                case COREMODEL_EVENT: typeName = "EVENT"; break;
                default: break;
            }
            std::cout << "  [" << typeName << "] " << d->name;
            if (d->type == COREMODEL_CAN)
                std::cout << "  ← CAN bus";
            std::cout << "\n";

            if (d->type == COREMODEL_CAN && m_cfg.canDeviceName == d->name)
                found = true;
        }
        coremodel_free_list(devList);
    }

    if (!found) {
        std::cerr << "[CoreModel] CAN device '" << m_cfg.canDeviceName
                  << "' not found on this VM.\n";
        coremodel_disconnect(m_cm);
        m_cm = nullptr;
        cleanupPipe();
        requestStop();
        return;
    }

    m_canHandle = coremodel_attach_can(
        m_cm, m_cfg.canDeviceName.c_str(), &k_canFuncs, this);

    if (!m_canHandle) {
        std::cerr << "[CoreModel] Failed to attach to CAN '"
                  << m_cfg.canDeviceName << "'.\n";
        coremodel_disconnect(m_cm);
        m_cm = nullptr;
        cleanupPipe();
        requestStop();
        return;
    }
    std::cout << "[CoreModel] Attached to CAN '" << m_cfg.canDeviceName << "'.\n";

    // Push queued SIL Kit frames into the VM. CoreModel accepts one frame at a
    // time (busy until the VM acks), so a frame stays at the head of the queue
    // until coremodel_can_rx() accepts it.
    auto pumpToVm = [this]() {
        while (!coremodel_can_rx_busy(m_canHandle)) {
            WireCanMsg msg;
            {
                std::lock_guard<std::mutex> lock(m_toVMMtx);
                if (m_toVM.empty()) return;
                msg = m_toVM.front();
            }
            uint8_t* dataPtr = msg.data.empty() ? nullptr : msg.data.data();
            if (coremodel_can_rx(m_canHandle, msg.ctrl, dataPtr) != 0)
                return;   // busy; retried after the VM's rxcomplete
            std::lock_guard<std::mutex> lock(m_toVMMtx);
            m_toVM.pop();
        }
    };

    // ── Event loop ─────────────────────────────────────────────────────────
    while (m_running) {
        pumpToVm();

        fd_set rfds, wfds;
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);
        int nfds = coremodel_preparefds(m_cm, 0, &rfds, &wfds);
        if (nfds < 0) {
            std::cerr << "[CoreModel] Connection lost.\n";
            break;
        }
        FD_SET(wakePipe[0], &rfds);
        nfds = std::max(nfds, wakePipe[0] + 1);

        timeval tv{0, 100'000};   // 100 ms upper bound
        const int sel = ::select(nfds, &rfds, &wfds, nullptr, &tv);
        if (sel < 0) {
            if (errno == EINTR) continue;
            std::cerr << "[CoreModel] select() failed.\n";
            break;
        }

        if (FD_ISSET(wakePipe[0], &rfds)) {
            char buf[64];
            while (::read(wakePipe[0], buf, sizeof buf) > 0) {}
        }

        if (coremodel_processfds(m_cm, &rfds, &wfds) != 0) {
            std::cerr << "[CoreModel] Connection lost.\n";
            break;
        }
    }

    coremodel_detach(m_canHandle);
    m_canHandle = nullptr;
    coremodel_disconnect(m_cm);
    m_cm = nullptr;
    cleanupPipe();
    std::cout << "[CoreModel] Disconnected.\n";

    // If we got here because the VM went away, stop the whole bridge.
    requestStop();
}

// ---------------------------------------------------------------------------
// VM → SIL Kit forwarder thread
// ---------------------------------------------------------------------------
void CanBridge::silKitForwardLoop()
{
    while (m_running) {
        std::unique_lock<std::mutex> lock(m_toSilKitMtx);
        m_toSilKitCv.wait_for(lock, 10ms, [this] {
            return (!m_toSilKit.empty() && m_canStarted) || !m_running;
        });

        // Hold frames until the SIL Kit controller is started.
        while (m_running && m_canStarted && !m_toSilKit.empty()) {
            WireCanMsg msg = std::move(m_toSilKit.front());
            m_toSilKit.pop();
            lock.unlock();

            const CanFrame frame = wireToSilKitFrame(msg);

            std::cout << "[VM→SilKit] CAN ID=0x" << std::hex << frame.canId
                      << std::dec << " DLC=" << frame.dlc
                      << " bytes=" << frame.dataField.size() << "\n";

            try {
                m_canCtrl->SendFrame(frame);
            } catch (const std::exception& ex) {
                std::cerr << "[VM→SilKit] SendFrame failed: " << ex.what() << "\n";
            }

            lock.lock();
        }
    }
}

// ---------------------------------------------------------------------------
// Queue helpers
// ---------------------------------------------------------------------------
void CanBridge::enqueueToVM(WireCanMsg msg)
{
    {
        std::lock_guard<std::mutex> lock(m_toVMMtx);
        if (m_toVM.size() >= kMaxQueuedFrames) {
            std::cerr << "[SilKit→VM] Queue full, dropping frame.\n";
            return;
        }
        m_toVM.push(std::move(msg));
    }
    wakeCoreModelLoop();
}

void CanBridge::enqueueToSilKit(WireCanMsg msg)
{
    {
        std::lock_guard<std::mutex> lock(m_toSilKitMtx);
        if (m_toSilKit.size() >= kMaxQueuedFrames) {
            std::cerr << "[VM→SilKit] Queue full, dropping frame.\n";
            return;
        }
        m_toSilKit.push(std::move(msg));
    }
    m_toSilKitCv.notify_one();
}

// ---------------------------------------------------------------------------
// CoreModel callbacks (called from the CoreModel thread)
// ---------------------------------------------------------------------------
void CanBridge::onVmTx(const uint64_t* ctrl, const uint8_t* data, uint32_t len)
{
    WireCanMsg msg;
    msg.ctrl[0] = ctrl[0];
    msg.ctrl[1] = ctrl[1];
    if (data && len > 0)
        msg.data.assign(data, data + len);
    enqueueToSilKit(std::move(msg));
}

void CanBridge::onVmRxComplete(int nak)
{
    if (nak)
        std::cerr << "[CoreModel] Previous RX was NAK'd by the VM.\n";
}
