# The bundle names its machine architecture; compare it with the consumer's.
string(JSON tb_arch GET "${tb_manifest}" build architecture)
if(APPLE)
    # Native Apple Silicon only: one arm64 slice, never universal or Rosetta.
    if(NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR NOT tb_arch MATCHES "^(arm64|aarch64)$")
        message(FATAL_ERROR "Runtime architecture mismatch: bundle is ${tb_arch}, consumer builds '${CMAKE_OSX_ARCHITECTURES}'. Configure the consumer with -DCMAKE_OSX_ARCHITECTURES=arm64.")
    endif()
    string(JSON tb_deployment GET "${tb_manifest}" build deployment_target)
    if(NOT CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS tb_deployment)
        message(FATAL_ERROR "Runtime deployment target mismatch: consumer needs CMAKE_OSX_DEPLOYMENT_TARGET >= ${tb_deployment}")
    endif()
    string(JSON tb_minimum GET "${tb_manifest}" build minimum_macos)
    message(STATUS "Runtime: arm64 macOS, built for ${tb_deployment}, requires macOS ${tb_minimum} to run")
elseif(NOT CMAKE_SIZEOF_VOID_P EQUAL 8
       OR NOT tb_arch MATCHES "^(AMD64|x86_64|amd64)$"
       OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|amd64)$")
    message(FATAL_ERROR "Runtime architecture mismatch: bundle is ${tb_arch}, consumer targets ${CMAKE_SYSTEM_PROCESSOR}")
endif()
