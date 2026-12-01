# SIL Kit ↔ CoreModel CAN Bridge

Bidirectional CAN bridge between **Vector SIL Kit** (automotive simulation bus)
and **Corellium CoreModel** (remote virtual-machine peripheral attachment).

> This is an independent integration. It is not affiliated with or endorsed by
> Vector Informatik GmbH or Corellium Inc. See [Attribution](#attribution-and-license).

```
┌──────────────────────┐         ┌────────────────────────────┐         ┌────────────────────┐
│   SIL Kit Participant│         │     CAN Bridge Process     │         │  Corellium VM      │
│   (CANoe, vECU, …)  │─── CAN ─▶  CanBridge / SilKit side  │─ TCP ──▶│  CAN peripheral    │
│                      │◀─── CAN ─│   CanBridge / CoreModel   │◀── TCP ─│  (via CoreModel)   │
└──────────────────────┘         └────────────────────────────┘         └────────────────────┘
                        SIL Kit bus                              IP:1900
```

## Features

| Direction | Path |
|-----------|------|
| SIL Kit → VM | `ICanController::AddFrameHandler` → queue → `coremodel_can_rx()` |
| VM → SIL Kit | `coremodel_can_func_t::tx` callback → queue → `ICanController::SendFrame()` |

* Supports **CAN 2.0** (11-bit and 29-bit ID), **CAN FD**, and **CAN XL**
* Full flag mapping: IDE, RTR, FDF/EDL, BRS, ESI, XLF
* Thread-safe: SIL Kit callbacks and CoreModel mainloop run independently
* Configurable baud rates (CAN 2.0, FD data-phase, XL)

---

## Prerequisites

### Hardware / Accounts
* A **Corellium** account with a running VM that supports CoreModel CAN
  (I.MX93, I.MX8, or S32K3 machine type)
* The VM's **services IP** and port **1900** must be reachable from your machine

### Software
| Dependency | Where to get it |
|------------|-----------------|
| **CMake ≥ 3.16** | https://cmake.org |
| **C++17 compiler** | GCC 9+, Clang 10+, or MSVC 2019+ |
| **Vector SIL Kit ≥ 4.0** | https://github.com/vectorgrp/sil-kit/releases |
| **Corellium CoreModel** | `git clone https://github.com/corellium/coremodel` |

---

## Building

### 1 — Clone dependencies

```bash
# SIL Kit: download the pre-built package for your OS from GitHub releases
# and unzip it, e.g.:
unzip SilKit-5.0.2-ubuntu-18.04-x86_64-gcc.zip -d ~/SilKit

# CoreModel: clone the repository
git clone https://github.com/corellium/coremodel ~/coremodel
```

### 2 — Clone and build the bridge

```bash
git clone <this-repo> ~/silkit-coremodel-can-bridge
cd ~/silkit-coremodel-can-bridge

mkdir build && cd build
cmake .. \
    -DSILKIT_DIR=~/SilKit \
    -DCOREMODEL_DIR=~/coremodel \
    -DCMAKE_BUILD_TYPE=Release

cmake --build . --parallel
```

The binaries are placed at `build/silkit-coremodel-can-bridge` and `build/can_sender`.

**macOS:** SIL Kit publishes no macOS release package, so build it from source:

```bash
git clone --depth 1 --branch v5.0.8 --recurse-submodules --shallow-submodules \
    https://github.com/vectorgrp/sil-kit.git ~/silkit-src
cmake -S ~/silkit-src -B ~/silkit-src/build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=$HOME/SilKit -DSILKIT_BUILD_TESTS=OFF \
    -DSILKIT_BUILD_DEMOS=OFF -DSILKIT_BUILD_DASHBOARD=OFF -DSILKIT_BUILD_DOCS=OFF
cmake --build ~/silkit-src/build --target install --parallel
```

Then pass `-DSILKIT_DIR=$HOME/SilKit`. `COREMODEL_DIR` must contain `coremodel.c`.

---

## Running

You need **three** terminals.

### Terminal 1 — SIL Kit Registry

The registry is the discovery/routing server that all SIL Kit participants
connect to.

```bash
# Using the helper script:
SILKIT_DIR=~/SilKit ./scripts/start_registry.sh

# Or directly:
~/SilKit/bin/sil-kit-registry --listen-uri silkit://localhost:8500
```

### Terminal 2 — Bridge

```bash
./build/silkit-coremodel-can-bridge \
    <vm-services-ip>:1900 \   # Corellium VM services IP + port
    can0                   \  # CAN device name shown in CoreModel device list
    silkit://localhost:8500 \ # SIL Kit registry URI
    CAN                       # SIL Kit CAN network name
```

**Example with a real VM at 10.10.0.3:**

```bash
./build/silkit-coremodel-can-bridge 10.10.0.3:1900 can0
```

On start-up the bridge will print all bus devices available on the VM:

```
[CoreModel] Connected.
[CoreModel] Available devices:
  [UART] uart0
  [GPIO] gpio0
  [CAN]  can0  ← CAN bus
[CoreModel] Attached to CAN 'can0'.
[SilKit] Communication ready — configuring CAN controller.
[SilKit] CAN controller started on network 'CAN'.
[Bridge] Running — press Ctrl-C to stop.
```

### Terminal 3 — Send a test CAN frame

`can_sender` (`src/can_sender.cpp`) is built with the bridge:

```bash
# Send 5 frames with CAN ID 0x42 on network "CAN"
./build/can_sender silkit://localhost:8500 CAN 0x42 5
```

Expected bridge output for each frame:

```
[SilKit→VM] CAN ID=0x42 DLC=8 bytes=8
```

And in reverse — any frame the VM transmits on its CAN bus will appear as:

```
[VM→SilKit] CAN ID=0x... DLC=... bytes=...
```

---

## Architecture

```
┌──────────────────────────────────────────────────────────────────┐
│                       Bridge Process                              │
│                                                                   │
│  ┌─────────────────────────────┐  ┌──────────────────────────┐   │
│  │        SIL Kit thread       │  │    CoreModel thread       │   │
│  │  (driven by SIL Kit runtime)│  │  (coremodel_mainloop())  │   │
│  │                             │  │                          │   │
│  │  AddFrameHandler callback   │  │  coremodel_can_rx()      │   │
│  │         │                   │  │       ▲                  │   │
│  │         ▼                   │  │       │                  │   │
│  │   enqueueToVM()────────────────────────┘ (mutex queue)   │   │
│  │                             │  │                          │   │
│  │   SendFrame() ◀─────────────────────── onVmTx() callback │   │
│  │         ▲ (fwd thread)      │  │  (mutex queue)          │   │
│  └─────────────────────────────┘  └──────────────────────────┘   │
└──────────────────────────────────────────────────────────────────┘
```

Three threads are involved:
1. **SIL Kit internal thread** – calls frame handlers when frames arrive on the bus
2. **CoreModel thread** – own `select()` loop (CoreModel fds + a wake-up pipe); sends queued SIL Kit→VM frames one at a time, as CoreModel allows a single frame in flight
3. **Forwarder thread** – wakes on VM→SIL Kit events and calls `SendFrame()`

All cross-thread communication uses mutex-protected `std::queue` + `std::condition_variable`.

---

## Configuration Reference

| CMake Variable | Description |
|----------------|-------------|
| `SILKIT_DIR` | Path to extracted SIL Kit installation |
| `COREMODEL_DIR` | Path to cloned `corellium/coremodel` |
| `CMAKE_BUILD_TYPE` | `Release` (recommended) or `Debug` |

| CLI Argument | Default | Description |
|-------------|---------|-------------|
| `<vm-ip:port>` | — | Corellium VM services IP and port (required) |
| `<can-device-name>` | — | CAN bus name on the VM (required) |
| `[silkit-uri]` | `silkit://localhost:8500` | SIL Kit registry URI |
| `[network]` | `CAN` | SIL Kit CAN network name |

Baud rates are currently set in `BridgeConfig` (see `src/CanBridge.hpp`; these are not yet CLI options):

```cpp
cfg.baudRate   = 500'000;    // CAN 2.0
cfg.baudRateFD = 2'000'000;  // CAN FD data-phase
cfg.baudRateXL = 2'000'000;  // CAN XL
```

---

## CAN Frame Mapping

### SIL Kit flags → CoreModel ctrl word

| SIL Kit `CanFrameFlag` | CoreModel ctrl bit | Notes |
|------------------------|--------------------|-------|
| `Ide` | `CAN_CTRL_IDE` (bit 34) | Extended 29-bit ID |
| `Rtr` | `CAN_CTRL_RTR` (bit 35) | Remote frame |
| `Fdf` | `CAN_CTRL_FDF` (bit 48) + `CAN_CTRL_EDL` (bit 14) | CAN FD frame |
| `Brs` | `CAN_CTRL_BRS` (bit 12) | FD bit-rate switch |
| `Esi` | `CAN_CTRL_ESI` (bit 11) | Error state indicator |
| `Xlf` | `CAN_CTRL_XLF` (bit 49) | CAN XL frame |

For extended IDs the 29-bit identifier is split as:
* **SID** (bits 28:18, 11 bits) → `CAN_CTRL_ID` field (bits 46:36)
* **EID** (bits 17:0, 18 bits) → `CAN_CTRL_EID` field (bits 33:16)

The DLC field of the CoreModel ctrl word is interpreted by `coremodel.c` as a
DLC **code** for values below 16 (0-8, 12, 16, 20, 24, 32, 48, 64 bytes) and as
`length - 1` for values of 16 and above. The bridge encodes and decodes this.
FD payloads whose length has no exact DLC code are zero-padded up to the next
valid length.

CAN XL mapping (`ctrl[1]`: SEC/SDT/VCID/priority/AF) is implemented from the
header definitions but has not been tested against a VM.

---

## Troubleshooting

| Symptom | Likely cause | Fix |
|---------|-------------|-----|
| `Connection failed` | VM unreachable | Check services IP, firewall, VPN |
| `CAN device 'canX' not found` | Wrong device name | Run bridge once to see the device list |
| `coremodel_can_rx returned 1` | VM CAN bus busy | Transient — retransmit or reduce rate |
| SIL Kit `TX failed` | No other participant listening | Start registry and at least one other participant |
| `Error: sil-kit-registry not found` | Wrong `SILKIT_DIR` | Point to the directory containing `bin/sil-kit-registry` |

---

## Attribution and License

**This project** (the bridge in `src/`, the test sender, the build files and
this documentation) is original work released under the **MIT License**. See
[`LICENSE`](LICENSE).

**It builds on two upstream projects, which are not included in this repository:**

| Project | Owner | License | Role |
|---------|-------|---------|------|
| [Vector SIL Kit](https://github.com/vectorgrp/sil-kit) | Vector Informatik GmbH | MIT | Simulation bus, CAN controller API, registry. Linked as a shared library. |
| [CoreModel](https://github.com/corellium/coremodel) | Corellium Inc. | Apache-2.0 | Peripheral attachment to Corellium VMs. `coremodel.c` is compiled into the bridge. |

The CAN control-word layout and DLC table come from CoreModel; the CAN
controller, lifecycle and frame types come from SIL Kit. Details, the
distribution obligations for binaries, and the trademark notice are in
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). Full upstream license
texts are in [`licenses/`](licenses/).
