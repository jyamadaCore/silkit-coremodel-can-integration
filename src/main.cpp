// SPDX-License-Identifier: MIT
// =============================================================================
// silkit_coremodel_can_bridge – main.cpp
//
// Original work, MIT licensed (see LICENSE). Third-party notices:
// THIRD_PARTY_NOTICES.md.
//
// Bidirectional CAN bridge between:
//   • Vector SIL Kit (simulation bus participant)
//   • Corellium CoreModel (virtual-machine peripheral attachment)
//
// Direction A  SIL Kit bus  →  frame handler  →  queue  →  coremodel_can_rx()
// Direction B  CoreModel tx callback  →  queue  →  ICanController::SendFrame()
//
// Build:  see CMakeLists.txt
// Usage:  ./silkit-coremodel-can-bridge <vm-ip:port> <can-device-name>
//                                       [silkit-uri] [network-name]
// =============================================================================

#include "CanBridge.hpp"

#include <csignal>
#include <cstring>
#include <iostream>
#include <string>

// ---------------------------------------------------------------------------
// Global bridge instance (needed by C-style signal handler)
// ---------------------------------------------------------------------------
static CanBridge* g_bridge = nullptr;

static void onSignal(int sig)
{
    (void)sig;
    // Only async-signal-safe work here (no iostream).
    if (g_bridge)
        g_bridge->requestStop();
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char** argv)
{
    if (argc < 3) {
        std::cout
            << "SIL Kit ↔ CoreModel CAN Bridge\n\n"
            << "Usage:\n"
            << "  " << argv[0]
            << " <vm-ip:port> <can-device-name> [silkit-registry-uri] [silkit-network]\n\n"
            << "Arguments:\n"
            << "  vm-ip:port          Corellium VM services address, e.g. 10.10.0.3:1900\n"
            << "  can-device-name     CAN bus name as shown by CoreModel, e.g. can0\n"
            << "  silkit-registry-uri SIL Kit registry URI (default: silkit://localhost:8500)\n"
            << "  silkit-network      SIL Kit CAN network name (default: CAN)\n\n"
            << "Example:\n"
            << "  " << argv[0]
            << " 10.10.0.3:1900 can0 silkit://localhost:8500 CAN\n";
        return 1;
    }

    BridgeConfig cfg;
    cfg.vmTarget       = argv[1];
    cfg.canDeviceName  = argv[2];
    cfg.registryUri    = (argc > 3) ? argv[3] : "silkit://localhost:8500";
    cfg.networkName    = (argc > 4) ? argv[4] : "CAN";

    std::signal(SIGINT,  onSignal);
    std::signal(SIGTERM, onSignal);

    CanBridge bridge(cfg);
    g_bridge = &bridge;

    try {
        bridge.run();          // blocks until stopped
    } catch (const std::exception& ex) {
        std::cerr << "[Bridge] Fatal error: " << ex.what() << "\n";
        return 2;
    }

    g_bridge = nullptr;
    std::cout << "[Bridge] Exited cleanly.\n";
    return 0;
}
