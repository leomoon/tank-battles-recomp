string(JSON tb_bundle_toolchain ERROR_VARIABLE tb_no_toolchain GET "${tb_manifest}" build toolchain)
if(tb_no_toolchain)
    set(tb_bundle_toolchain "")
endif()
if(tb_bundle_toolchain AND NOT APPLE)
    # Standalone-builder bundles: built by the pinned Zig from ci/toolchain/manifest.json.
    # The consumer must use the same staged toolchain and target triple.
    string(JSON tb_bundle_target GET "${tb_manifest}" build target)
    if(NOT TB_TOOLCHAIN STREQUAL tb_bundle_toolchain OR NOT TB_ZIG_TARGET STREQUAL tb_bundle_target)
        message(FATAL_ERROR "Runtime toolchain mismatch: require ${tb_bundle_toolchain} for ${tb_bundle_target} (the staged CMake toolchain file), have '${TB_TOOLCHAIN}' for '${TB_ZIG_TARGET}'")
    endif()
endif()
string(JSON tb_compiler GET "${tb_manifest}" build compiler_id)
string(JSON tb_version GET "${tb_manifest}" build compiler_version)
if(APPLE)
    # Apple libc++/libSystem are the platform ABI; users need compatible local
    # tools, not the exact compiler revision installed on a GitHub runner.
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS "15.0")
        message(FATAL_ERROR "Apple clang 15 or newer is required. Use the builder's Install Apple Build Tools button.")
    endif()
elseif(NOT CMAKE_CXX_COMPILER_ID STREQUAL tb_compiler OR NOT CMAKE_CXX_COMPILER_VERSION VERSION_EQUAL tb_version)
    message(FATAL_ERROR "Runtime compiler ABI mismatch: require ${tb_compiler} ${tb_version}")
endif()
