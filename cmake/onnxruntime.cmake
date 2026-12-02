# cmake/onnxruntime.cmake
# ONNX Runtime — prebuilt shared library (CPU backend only)
#
# Download the prebuilt package and extract to 3rd/onnxruntime/:
#   wget https://github.com/microsoft/onnxruntime/releases/download/v1.26.0/onnxruntime-linux-x64-1.26.0.tgz
#   tar xzf onnxruntime-linux-x64-1.26.0.tgz
#   mv onnxruntime-linux-x64-1.26.0 3rd/onnxruntime

set(_cosmo_ort_default "${CMAKE_SOURCE_DIR}/3rd/onnxruntime-linux-x64-1.26.0")
if(EXISTS "${CMAKE_SOURCE_DIR}/3rd/onnxruntime-gpu-1.26.0/lib/libonnxruntime.so")
    set(_cosmo_ort_default "${CMAKE_SOURCE_DIR}/3rd/onnxruntime-gpu-1.26.0")
endif()

set(COSMO_ORT_ROOT_DIR "${_cosmo_ort_default}" CACHE PATH
    "ONNX Runtime package root (CPU or GPU distribution)")
set(ORT_ROOT_DIR ${COSMO_ORT_ROOT_DIR})
set(ORT_HEADERS ${ORT_ROOT_DIR}/include)
set(ORT_LIB ${ORT_ROOT_DIR}/lib/libonnxruntime.so)

add_library(onnxruntime SHARED IMPORTED)
set_target_properties(onnxruntime PROPERTIES
    IMPORTED_LOCATION ${ORT_LIB}
    INTERFACE_INCLUDE_DIRECTORIES "${ORT_HEADERS}"
)

install(DIRECTORY ${ORT_ROOT_DIR}/lib/
    DESTINATION lib
    FILES_MATCHING
        PATTERN "*so*"
)

# CUDA/cuDNN runtime libraries are only needed by the GPU distribution. Keep
# them beside libonnxruntime.so so an installed package is self-contained.
if(EXISTS "${CMAKE_SOURCE_DIR}/3rd/cuda-libs/lib")
    install(DIRECTORY "${CMAKE_SOURCE_DIR}/3rd/cuda-libs/lib/"
        DESTINATION lib
        FILES_MATCHING
            PATTERN "*so*"
    )
endif()
