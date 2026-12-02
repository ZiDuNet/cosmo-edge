# cmake/openvino.cmake
# OpenVINO runtime (CPU / Intel GPU / Intel NPU).
#
# Extract an official OpenVINO Runtime archive so that the layout is:
#   3rd/openvino/runtime/include/openvino/...
#   3rd/openvino/runtime/lib/intel64/libopenvino.so

set(COSMO_OPENVINO_ROOT_DIR "${CMAKE_SOURCE_DIR}/3rd/openvino" CACHE PATH
    "OpenVINO runtime package root")

set(OV_ROOT_DIR ${COSMO_OPENVINO_ROOT_DIR})
set(OV_INCLUDE_DIR ${OV_ROOT_DIR}/runtime/include)
set(OV_LIB_DIR ${OV_ROOT_DIR}/runtime/lib/intel64)

if(NOT EXISTS "${OV_LIB_DIR}/libopenvino.so")
    message(FATAL_ERROR
        "OpenVINO backend requested but ${OV_LIB_DIR}/libopenvino.so is missing. "
        "Extract the OpenVINO Runtime archive to ${OV_ROOT_DIR}.")
endif()

add_library(openvino SHARED IMPORTED)
set_target_properties(openvino PROPERTIES
    IMPORTED_LOCATION ${OV_LIB_DIR}/libopenvino.so
    INTERFACE_INCLUDE_DIRECTORIES "${OV_INCLUDE_DIR}"
)

# OpenVINO ships several runtime components. The core library holds the
# ov::Core / ov::Any / FrontEndManager symbols, while the ONNX and IR
# frontends are separate DSOs loaded lazily. Link the frontends explicitly so
# that both link-time and runtime resolution are deterministic, and expose the
# full set as a plain list: cosmo_nn is an OBJECT library, so its PRIVATE link
# libraries do not propagate to the final executable.
set(OV_ONNX_FRONTEND "${OV_LIB_DIR}/libopenvino_onnx_frontend.so")
if(EXISTS "${OV_ONNX_FRONTEND}")
    add_library(openvino_onnx_frontend SHARED IMPORTED)
    set_target_properties(openvino_onnx_frontend PROPERTIES
        IMPORTED_LOCATION "${OV_ONNX_FRONTEND}")
    list(APPEND COSMO_OPENVINO_LINK_LIBS openvino_onnx_frontend)
endif()

set(COSMO_OPENVINO_LINK_LIBS openvino ${COSMO_OPENVINO_LINK_LIBS} dl)
set(COSMO_OPENVINO_LINK_LIBS "${COSMO_OPENVINO_LINK_LIBS}" CACHE INTERNAL
    "Libraries required to link the OpenVINO backend")

install(DIRECTORY ${OV_LIB_DIR}/
    DESTINATION lib
    FILES_MATCHING
        PATTERN "*so*"
)
