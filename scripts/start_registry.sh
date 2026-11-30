#!/usr/bin/env bash
# ─────────────────────────────────────────────────────────────────────────────
# start_registry.sh
#
# Convenience wrapper that starts the SIL Kit registry on localhost:8500.
# The registry must be running before any SIL Kit participant connects.
#
# Usage:
#   ./scripts/start_registry.sh [silkit-install-dir]
#
# If SILKIT_DIR is not given on the command line the script falls back to the
# SILKIT_DIR environment variable.
# ─────────────────────────────────────────────────────────────────────────────
set -euo pipefail

SILKIT_DIR="${1:-${SILKIT_DIR:-}}"

if [[ -z "$SILKIT_DIR" ]]; then
    echo "Error: SILKIT_DIR is not set."
    echo "Usage: $0 /path/to/SilKit"
    exit 1
fi

REGISTRY="${SILKIT_DIR}/bin/sil-kit-registry"

if [[ ! -x "$REGISTRY" ]]; then
    echo "Error: sil-kit-registry not found at $REGISTRY"
    exit 1
fi

echo "Starting SIL Kit registry on silkit://localhost:8500 ..."
exec "$REGISTRY" --listen-uri silkit://localhost:8500
