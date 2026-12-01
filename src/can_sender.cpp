// SPDX-License-Identifier: MIT
// =============================================================================
// can_sender.cpp  –  Minimal SIL Kit CAN sender
//
// Original work, MIT licensed (see LICENSE). Uses the public Vector SIL Kit
// API (c) Vector Informatik GmbH, MIT. See THIRD_PARTY_NOTICES.md.
//
// Sends a configurable number of CAN frames on a SIL Kit CAN network so you
// can verify the bridge delivers them to the Corellium VM.
//
// Usage:
//   can_sender [registry-uri] [network] [can-id] [count]
//
// Default:
//   can_sender silkit://localhost:8500 CAN 0x123 10
// =============================================================================

#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "silkit/SilKit.hpp"
#include "silkit/services/all.hpp"
#include "silkit/services/can/all.hpp"
#include "silkit/services/orchestration/all.hpp"
#include "silkit/services/orchestration/string_utils.hpp"

using namespace SilKit::Services::Can;
using namespace SilKit::Services::Orchestration;
using namespace std::chrono_literals;

int main(int argc, char** argv)
{
    const std::string registryUri = (argc > 1) ? argv[1] : "silkit://localhost:8500";
    const std::string network     = (argc > 2) ? argv[2] : "CAN";
    const uint32_t    canId       = (argc > 3)
        ? static_cast<uint32_t>(std::stoul(argv[3], nullptr, 0)) : 0x123u;
    const int         count       = (argc > 4) ? std::stoi(argv[4]) : 10;

    std::cout << "CAN Sender: registry=" << registryUri
              << " network=" << network
              << " canId=0x" << std::hex << canId
              << " count=" << std::dec << count << "\n";

    auto config = SilKit::Config::ParticipantConfigurationFromString(R"(
Description: CAN Sender
Logging:
  Sinks:
    - Type: Stdout
      Level: Warn
)");

    auto participant = SilKit::CreateParticipant(config, "CanSender", registryUri);
    auto* ctrl = participant->CreateCanController("SenderCtrl", network);

    ctrl->AddFrameTransmitHandler(
        [](ICanController*, const CanFrameTransmitEvent& ev) {
            std::cout << "[Sender] TX ack: status="
                      << static_cast<int>(ev.status) << "\n";
        });

    auto* lifecycle = participant->CreateLifecycleService({OperationMode::Autonomous});

    std::promise<void> ready;
    std::atomic<bool> readySet{false};
    lifecycle->SetCommunicationReadyHandler([&]() {
        ctrl->SetBaudRate(500000, 2000000, 2000000);
        ctrl->Start();
        if (!readySet.exchange(true))
            ready.set_value();
    });

    auto finalState = lifecycle->StartLifecycle();

    // Give the bridge time to see us before sending.
    ready.get_future().wait();
    std::this_thread::sleep_for(500ms);

    int sent = 0;
    for (int i = 0; i < count; ++i) {
        // dataField is a non-owning span: keep the bytes alive across SendFrame.
        const std::vector<uint8_t> payload = {
            static_cast<uint8_t>(i), 0xDE, 0xAD, 0xBE, 0xEF,
            static_cast<uint8_t>(i >> 8),
            static_cast<uint8_t>(i >> 16),
            static_cast<uint8_t>(i >> 24)
        };

        CanFrame frame{};
        frame.canId     = canId;
        frame.flags     = 0;   // CAN 2.0; add CanFrameFlag::Ide for 29-bit IDs
        frame.dlc       = static_cast<uint16_t>(payload.size());
        frame.dataField = SilKit::Util::Span<const uint8_t>(payload.data(), payload.size());

        std::cout << "[Sender] Sending frame #" << i
                  << " canId=0x" << std::hex << frame.canId << std::dec << "\n";
        ctrl->SendFrame(frame);
        ++sent;
        std::this_thread::sleep_for(50ms);
    }

    std::cout << "[Sender] Sent " << sent << " frame(s). Stopping.\n";
    std::this_thread::sleep_for(200ms);   // let acks arrive

    lifecycle->Stop("Done");
    std::cout << "[Sender] Lifecycle ended: " << to_string(finalState.get()) << "\n";
    return 0;
}
