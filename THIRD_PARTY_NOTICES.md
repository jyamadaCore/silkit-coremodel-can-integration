# Third-Party Notices

This project is an integration layer. It **uses** the two projects below but
does **not** include their source code in this repository. You obtain them
separately (see the README build steps), and each remains under its own license
and copyright.

| Component | Owner | License | How this project uses it |
|-----------|-------|---------|--------------------------|
| [Vector SIL Kit](https://github.com/vectorgrp/sil-kit) | Copyright (c) 2022 Vector Informatik GmbH | MIT | Linked as a shared library (`libSilKit`). Its public C++ headers are included. |
| [CoreModel](https://github.com/corellium/coremodel) | Copyright (c) 2022-2026 Corellium Inc. | Apache-2.0 | `coremodel.c` is compiled into a static library and linked into the bridge. `coremodel.h` is included. |

Full license texts are in [`licenses/`](licenses/):

* `licenses/SIL-Kit-MIT.txt`
* `licenses/SIL-Kit-ThirdParty-LICENSES.rst` (components bundled inside SIL Kit:
  asio, fmt, spdlog, rapidyaml and others)
* `licenses/CoreModel-Apache-2.0.txt`

## What is original to this project

* `src/main.cpp`, `src/CanBridge.hpp`, `src/CanBridge.cpp`: the bridge itself,
  including the threading and queueing design, device discovery and the
  conversion between SIL Kit `CanFrame` and CoreModel control words.
* `src/can_sender.cpp`: a test sender written against the public SIL Kit API.
* `CMakeLists.txt`, `config/`, `scripts/`, `README.md`.

Licensed under the MIT License (see `LICENSE`).

## What comes from upstream

* **SIL Kit (Vector):** the `ICanController`, `CanFrame`, `CanFrameFlag`,
  participant and lifecycle APIs, and the registry (`sil-kit-registry`). The
  bridge only calls these APIs.
* **CoreModel (Corellium):** the CAN control-word bit layout (`CAN_CTRL_*`,
  `CAN_CTRL1_*` macros), the `coremodel_*` API, and the DLC code table, which
  `src/CanBridge.cpp` reproduces from `coremodel.c` so that frame lengths are
  encoded the way CoreModel decodes them.

## Obligations when you distribute binaries

If you distribute a built `silkit-coremodel-can-bridge`, `can_sender`, or
`libSilKit`, include:

1. This file and `LICENSE`.
2. `licenses/CoreModel-Apache-2.0.txt`. The bridge contains compiled CoreModel
   code, and Apache-2.0 section 4 requires passing on a copy of the license and
   any copyright notices. CoreModel currently ships no `NOTICE` file. If a
   later version adds one, include its contents too.
3. `licenses/SIL-Kit-MIT.txt` and `licenses/SIL-Kit-ThirdParty-LICENSES.rst`
   when you ship `libSilKit`, since MIT requires the notice to accompany copies.

Distributing only this source repository requires none of the above beyond
keeping `LICENSE` and this file.

## Trademarks and affiliation

"Vector", "SIL Kit" and "CANoe" are marks of Vector Informatik GmbH.
"Corellium" and "CoreModel" are marks of Corellium Inc. This project is an
independent integration. It is not affiliated with, endorsed by, or supported
by either company.
