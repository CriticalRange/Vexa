#!/usr/bin/env bash
set -euo pipefail

# Pushes the locally built DXVK x64 DLLs into the installed Proton's dxvk directory
# over adb. Proton copies them into the prefix on the next launch. The previous
# d3d11.dll is kept next to it as d3d11.dll.before-push.
#
# Usage: ./scripts/push_dxvk.sh [BUILD_DIR]
#   BUILD_DIR defaults to third_party/dxvk/build-llvm64
# Environment overrides: PKG, PROTON (Proton directory name under files/proton)

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
VEXA_ROOT="$(cd -- "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${1:-${VEXA_ROOT}/third_party/dxvk/build-llvm64}"
PKG="${PKG:-com.critical.vexaemulator}"
PROTON="${PROTON:-GE-Proton10-34}"
DEST="files/proton/${PROTON}/files/lib/wine/dxvk/x86_64-windows"
TMP="/data/local/tmp/vexa-dxvk"

for dll in d3d11 dxgi d3d10core; do
  src="$(find "${BUILD_DIR}/src" -name "${dll}.dll" -type f | head -1)"
  [[ -n "${src}" ]] || { echo "missing ${dll}.dll in ${BUILD_DIR}" >&2; exit 1; }
  MSYS_NO_PATHCONV=1 adb push "${src}" "${TMP}-${dll}.dll" >/dev/null
  MSYS_NO_PATHCONV=1 adb shell "chmod 644 ${TMP}-${dll}.dll; run-as ${PKG} sh -c 'cd ${DEST} && cp -p ${dll}.dll ${dll}.dll.before-push && cp ${TMP}-${dll}.dll ${dll}.dll.tmp && chmod 755 ${dll}.dll.tmp && mv ${dll}.dll.tmp ${dll}.dll'; rm -f ${TMP}-${dll}.dll"
  echo "pushed ${dll}.dll"
done
