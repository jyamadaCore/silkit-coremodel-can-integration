# SPDX-License-Identifier: MIT
# Original work, see LICENSE. Builds against Vector SIL Kit (MIT) and compiles
# Corellium CoreModel (Apache-2.0) from COREMODEL_DIR; neither is part of this
# repository. See THIRD_PARTY_NOTICES.md.
cmake_minimum_required(VERSION 3.16)
project(silkit-coremodel-can-bridge VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ─────────────────────────────────────────────────────────────────────────────
# User-configurable paths
#
#   -DSILKIT_DIR=/path/to/SilKit
#       Root of an installed SIL Kit distribution, i.e. the directory that
#       contains lib/cmake/SilKit (release zips) or the install prefix of a
#       source build.
#
#   -DCOREMODEL_DIR=/path/to/coremodel
#       Root of the corellium/coremodel checkout (coremodel.c + coremodel.h).
# ─────────────────────────────────────────────────────────────────────────────
set(SILKIT_DIR    "" CACHE PATH "Root directory of Vector SIL Kit installation")
set(COREMODEL_DIR "" CACHE PATH "Root directory of corellium/coremodel repository")

if(NOT SILKIT_DIR)
    message(FATAL_ERROR "Set SILKIT_DIR: cmake -DSILKIT_DIR=/path/to/SilKit ...")
endif()
if(NOT EXISTS "${COREMODEL_DIR}/coremodel.c")
    message(FATAL_ERROR
        "COREMODEL_DIR must point at a coremodel checkout containing coremodel.c "
        "(got '${COREMODEL_DIR}').")
endif()

find_package(Threads REQUIRED)

# ─────────────────────────────────────────────────────────────────────────────
# Vector SIL Kit
# ─────────────────────────────────────────────────────────────────────────────
find_package(SilKit REQUIRED CONFIG
    PATHS "${SILKIT_DIR}" "${SILKIT_DIR}/lib/cmake/SilKit"
    NO_DEFAULT_PATH)
message(STATUS "Found SIL Kit: ${SilKit_VERSION}")

# ─────────────────────────────────────────────────────────────────────────────
# Corellium CoreModel (single C file, POSIX sockets + pthreads)
# ─────────────────────────────────────────────────────────────────────────────
add_library(coremodel STATIC "${COREMODEL_DIR}/coremodel.c")
target_include_directories(coremodel PUBLIC "${COREMODEL_DIR}")
target_link_libraries(coremodel PUBLIC Threads::Threads)
set_property(TARGET coremodel PROPERTY C_STANDARD 11)
set_property(TARGET coremodel PROPERTY POSITION_INDEPENDENT_CODE ON)

# ─────────────────────────────────────────────────────────────────────────────
# Bridge executable
# ─────────────────────────────────────────────────────────────────────────────
add_executable(silkit-coremodel-can-bridge
    src/main.cpp
    src/CanBridge.cpp
)
target_include_directories(silkit-coremodel-can-bridge PRIVATE src)
target_link_libraries(silkit-coremodel-can-bridge PRIVATE
    SilKit::SilKit
    coremodel
    Threads::Threads
)

# ─────────────────────────────────────────────────────────────────────────────
# Test sender
# ─────────────────────────────────────────────────────────────────────────────
add_executable(can_sender src/can_sender.cpp)
target_link_libraries(can_sender PRIVATE SilKit::SilKit Threads::Threads)

# ─────────────────────────────────────────────────────────────────────────────
# Install
# ─────────────────────────────────────────────────────────────────────────────
install(TARGETS silkit-coremodel-can-bridge can_sender RUNTIME DESTINATION bin)
install(FILES config/bridge.silkit.yaml
        DESTINATION etc/silkit-coremodel-can-bridge)
# Licenses must accompany installed binaries (see THIRD_PARTY_NOTICES.md).
install(FILES LICENSE THIRD_PARTY_NOTICES.md
        DESTINATION share/doc/silkit-coremodel-can-bridge)
install(DIRECTORY licenses/
        DESTINATION share/doc/silkit-coremodel-can-bridge/licenses)
