// SPDX-License-Identifier: MIT
#pragma once
// =============================================================================
// CanBridge.hpp
//
// Thread-safe bridge between Vector SIL Kit CAN and Corellium CoreModel CAN.
//
// Original work, MIT licensed (see LICENSE). Uses, but does not contain:
//   - Vector SIL Kit  (c) Vector Informatik GmbH, MIT
//   - Corellium CoreModel (c) Corellium Inc., Apache-2.0
// See THIRD_PARTY_NOTICES.md.
// =============================================================================

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

// Forward declarations to avoid pulling SIL Kit / CoreModel headers here
namespace SilKit { class IParticipant; }
namespace SilKit::Services::Can { class ICanController; }

// ---------------------------------------------------------------------------
// Bridge configuration
// ---------------------------------------------------------------------------
struct BridgeConfig {
    std::string vmTarget;          ///< CoreModel target "ip:port"
    std::string canDeviceName;     ///< CAN device name inside the VM, e.g. "can0"
    std::string registryUri;       ///< SIL Kit registry URI
    std::string networkName;       ///< SIL Kit CAN network name
    std::string participantName    = "CoreModelBridge";
    std::string controllerName     = "CAN1";
    uint32_t    baudRate           = 500'000;   ///< CAN 2.0 baud rate (bit/s)
    uint32_t    baudRateFD         = 2'000'000; ///< CAN FD data-phase baud rate
    uint32_t    baudRateXL         = 2'000'000; ///< CAN XL baud rate
};

// ---------------------------------------------------------------------------
// Wire-level CAN message passed between threads.
// CoreModel's CAN control word is two 64-bit words (ctrl[1] carries the
// CAN XL fields), so both are kept.
// ---------------------------------------------------------------------------
struct WireCanMsg {
    uint64_t             ctrl[2]{0, 0};
    std::vector<uint8_t> data;
};

// ---------------------------------------------------------------------------
// CanBridge
// ---------------------------------------------------------------------------
class CanBridge {
public:
    explicit CanBridge(const BridgeConfig& cfg);
    ~CanBridge();

    /// Block until the bridge is stopped (via requestStop() or signal).
    void run();

    /// Thread-safe shutdown request. Async-signal-safe (atomic store + write(2)).
    void requestStop();

    // Called by the CoreModel C-callback shims (must be public).
    /// VM → SIL Kit: enqueue a frame transmitted by the VM.
    void onVmTx(const uint64_t* ctrl, const uint8_t* data, uint32_t len);

    /// VM completed (or NAK'd) our last coremodel_can_rx() call.
    void onVmRxComplete(int nak);

private:
    void initSilKit();
    void teardownSilKit();
    void coreModelLoop();      ///< runs on m_cmThread
    void silKitForwardLoop();  ///< runs on m_fwdThread

    void enqueueToVM(WireCanMsg msg);
    void enqueueToSilKit(WireCanMsg msg);

    BridgeConfig m_cfg;

    std::atomic<bool> m_running{false};
    /// True once the SIL Kit CAN controller has been Start()ed.
    std::atomic<bool> m_canStarted{false};

    std::shared_ptr<SilKit::IParticipant>  m_participant;
    SilKit::Services::Can::ICanController* m_canCtrl{nullptr};

    // CoreModel instance and CAN interface handles (opaque)
    void* m_cm{nullptr};
    void* m_canHandle{nullptr};

    // Queue: SIL Kit → VM
    std::queue<WireCanMsg> m_toVM;
    std::mutex             m_toVMMtx;

    // Queue: VM → SIL Kit
    std::queue<WireCanMsg>  m_toSilKit;
    std::mutex              m_toSilKitMtx;
    std::condition_variable m_toSilKitCv;

    std::thread m_cmThread;
    std::thread m_fwdThread;
};
