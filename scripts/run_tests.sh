#!/usr/bin/env bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"

if [ ! -d "${BUILD_DIR}" ]; then
    echo "Build directory not found. Running build.sh first..."
    "${SCRIPT_DIR}/build.sh"
fi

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
echo " Running ULWAI AI Assistant v${VERSION} Test Suite"
echo "=================================================="

ctest --test-dir "${BUILD_DIR}" --output-on-failure
"${BUILD_DIR}/tests/ulwai_tests"
