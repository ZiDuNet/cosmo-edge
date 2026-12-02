#!/bin/bash
set -e
# CPU-backend build script — native x86_64 compilation with ONNX Runtime.
# Uses a separate build directory (build_cpu/) to avoid conflicts with aarch64 builds.
export LC_ALL=C.UTF-8

# ── Parse options ──
RESOURCE_DIR=""
DEV_MODE=OFF
while getopts "m:t" opt; do
    case $opt in
        m) RESOURCE_DIR="$OPTARG" ;;
        t) DEV_MODE=ON ;;
        *) echo "Usage: $0 [-m <resource_repo_path>] [-t (enable dev mode)]"; exit 1 ;;
    esac
done

if [ -z "${PROJECT_ROOT_PATH:-}" ]
then
    PROJECT_ROOT_PATH=$(cd `dirname $0`; pwd)/..
fi

if [ -z "${RESOURCE_DIR}" ]; then
    RESOURCE_DIR="${PROJECT_ROOT_PATH}/data/resource/aiboxresource_x86"
elif [ "${RESOURCE_DIR#/}" = "${RESOURCE_DIR}" ]; then
    RESOURCE_DIR="${PROJECT_ROOT_PATH}/${RESOURCE_DIR}"
fi

if [ ! -d "${RESOURCE_DIR}" ]; then
    echo "ERROR: Resource directory not found: ${RESOURCE_DIR}" >&2
    exit 1
fi

BUILD_DIR="${COSMO_BUILD_DIR:-${PROJECT_ROOT_PATH}/build_cpu}"
INSTALL_DIR=${BUILD_DIR}/install
BUILD_JOBS="${COSMO_BUILD_JOBS:-$(nproc)}"

if [[ ! "${BUILD_JOBS}" =~ ^[1-9][0-9]*$ ]]; then
    echo "ERROR: COSMO_BUILD_JOBS must be a positive integer; got '${BUILD_JOBS}'" >&2
    exit 1
fi

clean_external_project() {
    local name="$1"
    rm -rf "${BUILD_DIR}/${name}-prefix"
    rm -rf "${BUILD_DIR}/CMakeFiles/${name}.dir"
}

clean_external_project openssl_external





if [ -d ${INSTALL_DIR} ]
then
    rm -rf ${INSTALL_DIR}
fi

mkdir -p ${BUILD_DIR}

OPENSSL_SSL_LIB="${BUILD_DIR}/thirdparty_install/openssl/lib/libssl.so"
if [ -f "${OPENSSL_SSL_LIB}" ] && ! file "${OPENSSL_SSL_LIB}" | grep -q "x86-64"; then
    echo "Removing non-x86_64 OpenSSL from CPU build cache: ${OPENSSL_SSL_LIB}"
    rm -rf "${BUILD_DIR}/thirdparty_install/openssl"
    clean_external_project openssl_external
    clean_external_project curl_external
    clean_external_project event_external
fi

if [ -d "${BUILD_DIR}/tokenizers_source" ] &&
   [ ! -f "${BUILD_DIR}/thirdparty_install/tokenizers/lib/libtokenizers_c.a" ]; then
    echo "Removing stale tokenizers build cache from CPU build directory"
    clean_external_project tokenizers_external
fi

cd ${BUILD_DIR}

echo "Dev mode: ${DEV_MODE}"
ORT_ROOT="${PROJECT_ROOT_PATH}/3rd/onnxruntime-linux-x64-1.26.0"
ORT_BACKEND_FLAGS=()
if [ -f "${PROJECT_ROOT_PATH}/3rd/onnxruntime-gpu-1.26.0/lib/libonnxruntime.so" ]; then
    ORT_ROOT="${PROJECT_ROOT_PATH}/3rd/onnxruntime-gpu-1.26.0"
    ORT_BACKEND_FLAGS+=("-DCOSMO_NN_USE_CUDA_BACKEND=ON")
fi
if [ -f "${PROJECT_ROOT_PATH}/3rd/openvino/runtime/lib/intel64/libopenvino.so" ]; then
    ORT_BACKEND_FLAGS+=("-DCOSMO_NN_USE_OPENVINO_BACKEND=ON")
fi
echo "Backend: CPU/host ONNX Runtime (${ORT_ROOT}) ${ORT_BACKEND_FLAGS[*]}"
echo "Resource dir: ${RESOURCE_DIR}"
echo "Parallel build jobs: ${BUILD_JOBS}"
echo "Requires: pkg-config and openh264 development package (for x86 realtime OSD H264 encoding)"
echo "Configuring..."
cmake   -DCMAKE_BUILD_TYPE=Release \
        -U CMAKE_TOOLCHAIN_FILE \
        -DCMAKE_INSTALL_PREFIX=${INSTALL_DIR} \
        -DCOSMO_TARGET_ARCH=x86_64 \
        -DCOSMO_NN_USE_SOPHON_BACKEND=OFF \
        -DCOSMO_NN_USE_CPU_BACKEND=ON \
        -DCOSMO_ORT_ROOT_DIR="${ORT_ROOT}" \
        "${ORT_BACKEND_FLAGS[@]}" \
        -DCOSMO_MEDIA_USE_SOPHON_BACKEND=OFF \
        -DCOSMO_MEDIA_USE_CPU_BACKEND=ON \
        -DBUILD_TESTS=OFF \
        -DCOSMO_DEV_MODE=${DEV_MODE} \
        -DRESOURCE_DIR="${RESOURCE_DIR}" \
        "${PROJECT_ROOT_PATH}"



# Symlink compile_commands.json to project root for IDE and static analysis tools
ln -sf "${BUILD_DIR}/compile_commands.json" "${PROJECT_ROOT_PATH}/compile_commands.json" 2>/dev/null || true

echo "Building Cosmo (CPU/host backend with optional CUDA/OpenVINO) ..."
cmake --build . --target install -j"${BUILD_JOBS}"

echo "Packaging..."
cmake --build . --target package_all
