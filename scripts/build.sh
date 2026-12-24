#!/usr/bin/env bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"

BUILD_TYPE="${1:-Release}"
if [ ! -f "${ROOT_DIR}/VERSION" ]; then
    echo "[ERROR] Missing ${ROOT_DIR}/VERSION file" >&2
    exit 1
fi
VERSION=$(tr -d '[:space:]' < "${ROOT_DIR}/VERSION")
if [ -z "${VERSION}" ]; then
    echo "[ERROR] ${ROOT_DIR}/VERSION file is empty" >&2
    exit 1
fi

echo "=================================================="
echo " Building ULWAI AI Assistant v${VERSION} (${BUILD_TYPE})"
echo " Root: ${ROOT_DIR}"
echo "=================================================="

cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
    -DBUILD_TESTS=ON \
    -DBUILD_GUI=ON

cmake --build "${BUILD_DIR}" --config "${BUILD_TYPE}" -j$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)

echo ""
echo ">>> Build completed successfully in ${BUILD_DIR} <<<"
