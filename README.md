# SIL Kit ↔ CoreModel CAN Bridge

Bidirectional CAN bridge between **Vector SIL Kit** (automotive simulation bus)
and **Corellium CoreModel** (remote virtual-machine peripheral attachment).

> This is an independent integration. It is not affiliated with or endorsed by
> Vector Informatik GmbH or Corellium Inc. See [Attribution](#attribution-and-license).

```
┌──────────────────────┐         ┌────────────────────────────┐         ┌────────────────────┐
│   SIL Kit Participant│         │     CAN Bridge Process     │         │  Corellium VM      │
│   (CANoe, vECU, …)   │─── CAN ─▶  CanBridge / SilKit side   │─ TCP ─▶│  CAN peripheral    │
│                      │◀─ CAN ─│   CanBridge / CoreModel     │◀─ TCP ─│  (via CoreModel)   │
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
* The VM's **services IP** (shown in the VM's Connect tab; on Corellium cloud
  usually `10.11.1.x`) and port **1900** must be reachable from your machine,
  e.g. over the Corellium VPN
* **CAN must be enabled inside the guest OS** — until it is, the VM NAKs every
  frame the bridge sends and nothing arrives. See
  [Step 0](#step-0--enable-can-inside-the-vm)

### Software
| Dependency | Where to get it |
|------------|-----------------|
| **Linux, macOS or WSL2** | The bridge and `coremodel.c` use POSIX APIs (`pipe`, `select`, pthreads) and the CAN macros assume a 64-bit `unsigned long`, so native Windows builds (MSVC/MinGW) do not work — on Windows use [WSL2](#windows-build-and-run-inside-wsl2) |
| **CMake ≥ 3.16** | https://cmake.org |
| **C++17 compiler** | GCC 9+ or Clang 10+ |
| **Vector SIL Kit ≥ 4.0** | https://github.com/vectorgrp/sil-kit/releases |
| **Corellium CoreModel** | `git clone https://github.com/corellium/coremodel` |

Tested with: Ubuntu 26.04 on WSL2, GCC 15.2, CMake 3.31.12, SIL Kit v5.0.8
(built from source), CoreModel `34f25b1`, Corellium i.MX93 VM.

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

**macOS, or a Linux with no matching release package** (e.g. a recent Ubuntu):
SIL Kit publishes no macOS release package, so build it from source:

```bash
git clone --depth 1 --branch v5.0.8 --recurse-submodules --shallow-submodules \
    https://github.com/vectorgrp/sil-kit.git ~/silkit-src
cmake -S ~/silkit-src -B ~/silkit-src/build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=$HOME/SilKit -DSILKIT_BUILD_TESTS=OFF \
    -DSILKIT_BUILD_DEMOS=OFF -DSILKIT_BUILD_DASHBOARD=OFF -DSILKIT_BUILD_DOCS=OFF \
    -DSILKIT_BUILD_UTILITIES=ON
cmake --build ~/silkit-src/build --target install --parallel
```

`SILKIT_BUILD_UTILITIES` is what installs `bin/sil-kit-registry`, which you need
for [Running](#running). Then pass `-DSILKIT_DIR=$HOME/SilKit`. `COREMODEL_DIR`
must contain `coremodel.c`.

### Windows: build and run inside WSL2

Everything above and below runs unchanged inside WSL2 (tested: Ubuntu 26.04).
Three Windows-specific points:

* **Toolchain:** `sudo apt install build-essential cmake git`. Without root, use
  the Kitware binary tarball from https://cmake.org and put its `bin/` on `PATH`.
* **The VM must be reachable from inside WSL**, not just from Windows. Check with
  `timeout 3 bash -c 'exec 3<>/dev/tcp/<vm-services-ip>/1900' && echo reachable`.
  This was tested with the Corellium VPN running on the Windows host and WSL2 in
  *mirrored* networking mode (`networkingMode=mirrored` under `[wsl2]` in
  `%UserProfile%\.wslconfig`); the default NAT mode was not tested.
* **Line endings:** a Windows checkout with `core.autocrlf=true` gives the shell
  script CRLF endings, and `scripts/start_registry.sh` then fails with
  `set: pipefail: invalid option name`. Fix it once with
  `sed -i 's/\r$//' scripts/start_registry.sh`, or clone the repo inside WSL.

---

## Running

You need **three** terminals on your machine, plus a console on the VM.
Order: Step 0 → Terminal 1 → Terminal 2 → Terminal 3.

### Step 0 — Enable CAN inside the VM

The bridge injects frames into the VM through CoreModel, but the VM's CAN
controller only accepts them once the **guest OS has brought its CAN interface
up**. Until then every frame is NAK'd (the bridge logs
`[CoreModel] Previous RX was NAK'd by the VM.`) and nothing reaches the guest.
In the VM's console or SSH session, as root (Linux guest such as the default
i.MX93 image):

```bash
ip link set can0 up type can bitrate 500000   # same as BridgeConfig::baudRate
candump can0                                  # leave running: shows what the bridge delivers
```

For CAN FD also pass `dbitrate 2000000 fd on` (FD has not been tested against a VM).

**CoreModel bus names are not Linux interface names.** On the default i.MX93
image, Linux `can0` is reached through the CoreModel bus **`can1`**. Corellium's
`examples/can-cr3020-rtc/README.md` in the CoreModel repository notes that "CAN
bus names do not line up", and this bridge showed the same: with Linux `can0` up,
CoreModel `can1` accepted frames and CoreModel `can0` NAK'd them. Always pass the
**CoreModel** name to the bridge — `can1` to reach Linux `can0`. If every frame
is NAK'd, the interface is still down or you are on the other bus (which
presumably maps to Linux `can1`).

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
./build/silkit-coremodel-can-bridge <vm-services-ip>:1900 <coremodel-can-bus> [silkit-uri] [network]
```

| Argument | Meaning |
|----------|---------|
| `<vm-services-ip>:1900` | Corellium VM services IP + CoreModel port |
| `<coremodel-can-bus>` | CAN bus name from the CoreModel device list — **not** the Linux interface name: `can1` reaches Linux `can0` on the default i.MX93 image (see Step 0) |
| `[silkit-uri]` | SIL Kit registry URI, default `silkit://localhost:8500` |
| `[network]` | SIL Kit CAN network name, default `CAN` |

**Example with a real VM at 10.11.1.3 (Linux `can0` ↔ CoreModel `can1`):**

```bash
./build/silkit-coremodel-can-bridge 10.11.1.3:1900 can1
```

On start-up the bridge lists the devices available on the VM (shortened here;
an i.MX93 also lists its UARTs, SPI and I2C buses):

```
[SilKit] Participant and CAN controller created.
[SilKit] Communication ready — configuring CAN controller.
[SilKit] CAN controller started on network 'CAN'.
[CoreModel] Connecting to 10.11.1.3:1900 ...
[Bridge] Running — press Ctrl-C to stop.
[CoreModel] Connected.
[CoreModel] Available devices:
  [EVENT] event
  [GPIO] iomuxc
  [UART] lpuart1
  ...
  [ETH] enet-avb
  [CAN] can0  ← CAN bus
  [CAN] can1  ← CAN bus
  [GPIO] pcal6524
[CoreModel] Attached to CAN 'can1'.
```

### Terminal 3 — Send a test CAN frame

`can_sender` (`src/can_sender.cpp`) is built with the bridge:

```bash
# Send 5 frames with CAN ID 0x42 on network "CAN"
./build/can_sender silkit://localhost:8500 CAN 0x42 5
```

**SIL Kit → VM.** What you should see for each frame:

* `can_sender`: `[Sender] TX ack: status=1`
* the bridge: `[SilKit→VM] CAN ID=0x42 DLC=8 bytes=8` — and **no**
  `Previous RX was NAK'd by the VM.` lines
* the VM console running `candump can0` (Step 0):

  ```
  can0  042   [8]  00 DE AD BE EF 00 00 00
  can0  042   [8]  01 DE AD BE EF 00 00 00
  ...
  ```

**VM → SIL Kit.** Any frame the VM transmits on its CAN bus appears at the bridge
as `[VM→SilKit] CAN ID=0x... DLC=... bytes=...` and is forwarded to the other
participants on the SIL Kit network. To try it, send one from the VM console:

```bash
cansend can0 123#DEADBEEF      # bridge: [VM→SilKit] CAN ID=0x123 DLC=4 bytes=4
cansend can0 18DAF110#AABBCC   # 29-bit ID; bridge: [VM→SilKit] CAN ID=0x18daf110 DLC=3 bytes=3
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
| `<can-device-name>` | — | CoreModel CAN bus name from the device list (required) — not the Linux interface name; `can1` reaches Linux `can0` on the default i.MX93 image |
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

### CoreModel ctrl word → SIL Kit (frames the VM transmits)

This is the inverse of the table above, with one trap: the VM encodes the
remote-request flag differently for 11-bit and 29-bit frames. These are real
`ctrl[0]` words captured from an i.MX93 VM (from
`examples/can-cr3020-rtc/README.md` in the CoreModel repository):

| Frame | `ctrl[0]` | RTR is bit |
|-------|-----------|------------|
| Standard data, ID `0x003`, 6 bytes | `00000033ffff8006` | `CAN_CTRL_RTR` (35) = 0 |
| Standard RTR, ID `0x003` | `0000003bffff8000` | `CAN_CTRL_RTR` (35) = 1 |
| Extended data, ID `0x003FB873`, 2 bytes | `000000ffb8730002` | `CAN_CTRL_ERTR` (15) = 0 |
| Extended RTR, ID `0x003FB873` | `000000ffb8738000` | `CAN_CTRL_ERTR` (15) = 1 |

For extended frames bit 35 is the SRR bit, which the VM always sets, so it must
not be read as RTR. The VM → SIL Kit direction handles this. The SIL Kit → VM
direction still sets `CAN_CTRL_RTR` for extended RTR frames, which has not been
checked against a VM.

---

## Troubleshooting

| Symptom | Likely cause | Fix |
|---------|-------------|-----|
| `Connection failed` | VM unreachable | Check services IP, firewall, VPN (on Windows: from inside WSL, see [WSL2](#windows-build-and-run-inside-wsl2)) |
| `CAN device 'canX' not found` | Wrong device name | Run bridge once to see the device list |
| `[CoreModel] Previous RX was NAK'd by the VM.` for every frame | The guest's CAN interface is down, or you attached the wrong CoreModel bus | In the guest run `ip link set can0 up type can bitrate 500000`; use CoreModel bus `can1` for Linux `can0` on the default i.MX93 image ([Step 0](#step-0--enable-can-inside-the-vm)) |
| `[Bridge] Fatal error: … Failed to connect to SIL Kit Registry` (after ~5 s, exit code 2) | Registry not running, or wrong registry URI | Start Terminal 1 first and check the URI |
| SIL Kit `TX failed` | No other participant listening | Start registry and at least one other participant |
| `Error: sil-kit-registry not found` | Wrong `SILKIT_DIR`, or SIL Kit built without utilities | Point to the directory containing `bin/sil-kit-registry`; build SIL Kit with `-DSILKIT_BUILD_UTILITIES=ON` |
| `set: pipefail: invalid option name` from `start_registry.sh` | CRLF line endings from a Windows checkout | `sed -i 's/\r$//' scripts/start_registry.sh` |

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
