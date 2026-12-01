# Include after project(... LANGUAGES C CXX), with TB_RUNTIME_ROOT set.
if(NOT DEFINED TB_RUNTIME_ROOT)
    message(FATAL_ERROR "Set TB_RUNTIME_ROOT to the verified extracted bundle")
endif()
find_package(Python3 3.11 COMPONENTS Interpreter REQUIRED)
if(NOT DEFINED TB_RUNTIME_EXPECTED_SOURCE)
    message(FATAL_ERROR "Set TB_RUNTIME_EXPECTED_SOURCE to the selected source commit")
endif()
execute_process(COMMAND "${Python3_EXECUTABLE}" "${TB_RUNTIME_ROOT}/tools/runtime_bundle.py" verify
    "${TB_RUNTIME_ROOT}" --source "${TB_RUNTIME_EXPECTED_SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
file(READ "${TB_RUNTIME_ROOT}/manifest.json" tb_manifest)
string(JSON tb_system GET "${tb_manifest}" build system)
if(NOT CMAKE_SYSTEM_NAME STREQUAL tb_system)
    message(FATAL_ERROR "Runtime OS mismatch: bundle is for ${tb_system}, this build targets ${CMAKE_SYSTEM_NAME}")
endif()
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
elseif(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR (tb_arch MATCHES "^(AMD64|x86_64|amd64)$" XOR CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64|amd64)$"))
    message(FATAL_ERROR "Runtime architecture mismatch: bundle is ${tb_arch}, consumer targets ${CMAKE_SYSTEM_PROCESSOR}")
endif()
string(JSON tb_host GET "${tb_manifest}" host_library)
if(TB_RUNTIME_CPU_SMOKE)
    string(JSON tb_boot GET "${tb_manifest}" cpu_boot_library)
else()
    string(JSON tb_boot GET "${tb_manifest}" boot_library)
endif()
string(JSON tb_runtime GET "${tb_manifest}" runtime_library)
string(JSON tb_abi GET "${tb_manifest}" abi_sha256)
file(SHA256 "${TB_RUNTIME_ROOT}/include/ppu_recomp.h" tb_actual_abi)
if(NOT tb_abi STREQUAL tb_actual_abi)
    message(FATAL_ERROR "Runtime ABI header mismatch")
endif()
string(JSON tb_bundle_toolchain ERROR_VARIABLE tb_no_toolchain GET "${tb_manifest}" build toolchain)
if(tb_no_toolchain)
    set(tb_bundle_toolchain "")
endif()
if(tb_bundle_toolchain)
    # Standalone-builder bundles: built by the pinned Zig from ci/toolchain/manifest.json.
    # The consumer must use the same staged toolchain and target triple.
    string(JSON tb_bundle_target GET "${tb_manifest}" build target)
    if(NOT TB_TOOLCHAIN STREQUAL tb_bundle_toolchain OR NOT TB_ZIG_TARGET STREQUAL tb_bundle_target)
        message(FATAL_ERROR "Runtime toolchain mismatch: require ${tb_bundle_toolchain} for ${tb_bundle_target} (the staged CMake toolchain file), have '${TB_TOOLCHAIN}' for '${TB_ZIG_TARGET}'")
    endif()
endif()
string(JSON tb_compiler GET "${tb_manifest}" build compiler_id)
string(JSON tb_version GET "${tb_manifest}" build compiler_version)
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL tb_compiler OR NOT CMAKE_CXX_COMPILER_VERSION VERSION_EQUAL tb_version)
    message(FATAL_ERROR "Runtime compiler ABI mismatch: require ${tb_compiler} ${tb_version}")
endif()
add_library(TankBattlesRuntime INTERFACE)
target_include_directories(TankBattlesRuntime INTERFACE
    "${TB_RUNTIME_ROOT}/include" "${TB_RUNTIME_ROOT}/sdk/include"
    "${TB_RUNTIME_ROOT}/sdk/runtime/spu" "${TB_RUNTIME_ROOT}/sdk/runtime/platform"
    "${TB_RUNTIME_ROOT}/sdk/runtime/memory" "${TB_RUNTIME_ROOT}/sdk/libs/video")
if(tb_bundle_toolchain AND NOT APPLE)
    # Every dependency comes from the bundle's own static, relocatable CMake packages.
    set(tb_deps "${TB_RUNTIME_ROOT}/deps")
    list(PREPEND CMAKE_FIND_ROOT_PATH "${tb_deps}")
    list(PREPEND CMAKE_PREFIX_PATH "${tb_deps}")
    set(OPENSSL_ROOT_DIR "${tb_deps}")
    set(OPENSSL_USE_STATIC_LIBS ON)
    # pkg-config would describe the build machine's libraries (its openssl.pc
    # asks for zlib), never the bundle's; resolve only the bundle's packages.
    set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig TRUE)
    find_package(OpenSSL CONFIG REQUIRED NO_DEFAULT_PATH PATHS "${tb_deps}")
    find_package(SDL2 CONFIG REQUIRED NO_DEFAULT_PATH PATHS "${tb_deps}")
    find_package(glslang CONFIG REQUIRED NO_DEFAULT_PATH PATHS "${tb_deps}")
    find_package(CURL CONFIG REQUIRED NO_DEFAULT_PATH PATHS "${tb_deps}")
    find_package(Threads REQUIRED)
    set(tb_link "${TB_RUNTIME_ROOT}/lib/${tb_boot}")
    if(WIN32)
        list(APPEND tb_link "-Wl,--whole-archive" "${TB_RUNTIME_ROOT}/lib/${tb_host}" "-Wl,--no-whole-archive")
    else()
        list(APPEND tb_link "-Wl,--whole-archive" "${TB_RUNTIME_ROOT}/lib/${tb_host}" "-Wl,--no-whole-archive")
    endif()
    target_link_libraries(TankBattlesRuntime INTERFACE ${tb_link} "${TB_RUNTIME_ROOT}/lib/${tb_runtime}"
        glslang::glslang glslang::SPIRV SDL2::SDL2-static CURL::libcurl_static Threads::Threads)
    if(TARGET glslang::glslang-default-resource-limits)
        target_link_libraries(TankBattlesRuntime INTERFACE glslang::glslang-default-resource-limits)
    endif()
    if(WIN32)
        target_link_libraries(TankBattlesRuntime INTERFACE "${tb_deps}/lib/libiconv.a"
            ws2_32 iphlpapi ole32 bcrypt crypt32 dbghelp user32 gdi32 winmm imm32 oleaut32 version setupapi
            shell32 advapi32 uuid d3d12 dxgi dxguid d3dcompiler_47 cfgmgr32 hid)
        target_compile_definitions(TankBattlesRuntime INTERFACE NOMINMAX _CRT_SECURE_NO_WARNINGS)
    else()
        target_link_libraries(TankBattlesRuntime INTERFACE ${CMAKE_DL_LIBS} m)
    endif()
elseif(APPLE)
    cmake_minimum_required(VERSION 3.24)   # $<LINK_LIBRARY:WHOLE_ARCHIVE,...> quotes paths with spaces
    set(tb_deps "${TB_RUNTIME_ROOT}/deps")
    # Link every bundled static archive and dynamic library except the ones loaded by
    # name at run time (the Vulkan loader, MoltenVK, SDL3 behind sdl2-compat).
    file(GLOB tb_static_libraries "${tb_deps}/lib/*.a")
    file(GLOB tb_dynamic_libraries "${tb_deps}/lib/*.dylib")
    list(FILTER tb_dynamic_libraries EXCLUDE REGEX "/(libvulkan[^/]*|libMoltenVK|libSDL3[^/]*|libSDL2[^/]*)[.]dylib$")
    file(GLOB tb_sdl2_dylib "${tb_deps}/lib/libSDL2-2.0*.dylib")
    list(GET tb_sdl2_dylib 0 tb_sdl2_dylib)
    if(NOT tb_sdl2_dylib OR NOT tb_static_libraries)
        message(FATAL_ERROR "Runtime dependencies are missing from the bundle (SDL2 and the shader libraries)")
    endif()
    if(NOT EXISTS "${tb_deps}/lib/libMoltenVK.dylib" AND NOT EXISTS "${tb_deps}/lib/libvulkan.1.dylib")
        message(FATAL_ERROR "The bundle carries neither MoltenVK nor a Vulkan loader")
    endif()
    find_package(Threads REQUIRED)
    find_package(Iconv REQUIRED)
    find_package(CURL 7.77 REQUIRED)    # the system's libcurl: public RPCN trust uses the macOS keychain
    # SDL2 comes from the bundle, never from the build machine's prefixes.
    add_library(SDL2::SDL2 SHARED IMPORTED GLOBAL)
    get_filename_component(tb_sdl2_name "${tb_sdl2_dylib}" NAME)
    set_target_properties(SDL2::SDL2 PROPERTIES IMPORTED_LOCATION "${tb_sdl2_dylib}"
        IMPORTED_SONAME "@rpath/${tb_sdl2_name}" INTERFACE_INCLUDE_DIRECTORIES "${tb_deps}/include/SDL2;${tb_deps}/include")
    target_include_directories(TankBattlesRuntime INTERFACE "${tb_deps}/include/SDL2" "${tb_deps}/include")
    target_link_libraries(TankBattlesRuntime INTERFACE "${TB_RUNTIME_ROOT}/lib/${tb_boot}"
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,${TB_RUNTIME_ROOT}/lib/${tb_host}>" "${TB_RUNTIME_ROOT}/lib/${tb_runtime}"
        ${tb_static_libraries} ${tb_dynamic_libraries} SDL2::SDL2
        "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework AppKit"
        "-framework ApplicationServices" "-framework Security" "-framework CoreFoundation"
        Threads::Threads CURL::libcurl Iconv::Iconv ${CMAKE_DL_LIBS} m
        "-Wl,-rpath,@executable_path/../Frameworks" "-Wl,-rpath,@executable_path/../../Frameworks" "-Wl,-rpath,@executable_path/Frameworks")
    # Copies the bundle's libraries and MoltenVK driver description beside a built
    # executable (Frameworks/ and Resources/ next to its folder), where the
    # player finds them without any Homebrew path.
    function(tb_stage_runtime_libraries target)
        # Static archives are link-time only; only dynamic libraries are staged beside the player.
        set(tb_staged_archives "")
        foreach(archive IN LISTS tb_static_libraries)
            get_filename_component(archive_name "${archive}" NAME)
            list(APPEND tb_staged_archives "$<TARGET_FILE_DIR:${target}>/../Frameworks/${archive_name}")
        endforeach()
        set(frameworks "$<TARGET_FILE_DIR:${target}>/../Frameworks")
        set(icd "$<TARGET_FILE_DIR:${target}>/../Resources/vulkan/icd.d")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${frameworks}" "${icd}"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "${tb_deps}/lib" "${frameworks}"
            COMMAND "${CMAKE_COMMAND}" -E rm -f ${tb_staged_archives}
            COMMAND "${CMAKE_COMMAND}" -E echo "{\"file_format_version\":\"1.0.0\",\"ICD\":{\"library_path\":\"../../../Frameworks/libMoltenVK.dylib\",\"api_version\":\"1.4.0\"}}" > "${icd}/MoltenVK_icd.json"
            VERBATIM)
    endfunction()
elseif(WIN32)
    string(JSON tb_msvc GET "${tb_manifest}" build msvc_version)
    string(JSON tb_frontend GET "${tb_manifest}" build compiler_frontend)
    if(NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL tb_frontend OR NOT MSVC_VERSION STREQUAL tb_msvc)
        message(FATAL_ERROR "Runtime Microsoft toolchain ABI mismatch")
    endif()
    if(NOT CMAKE_MSVC_RUNTIME_LIBRARY STREQUAL "MultiThreaded")
        message(FATAL_ERROR "Runtime requires the Release static CRT: MultiThreaded")
    endif()
    file(GLOB tb_dependency_libraries "${TB_RUNTIME_ROOT}/deps/lib/*.lib")
    if(NOT tb_dependency_libraries)
        message(FATAL_ERROR "Runtime dependency libraries are missing")
    endif()
    target_link_options(TankBattlesRuntime INTERFACE "/WHOLEARCHIVE:${TB_RUNTIME_ROOT}/lib/${tb_host}")
    target_link_libraries(TankBattlesRuntime INTERFACE "${TB_RUNTIME_ROOT}/lib/${tb_boot}" "${TB_RUNTIME_ROOT}/lib/${tb_host}" "${TB_RUNTIME_ROOT}/lib/${tb_runtime}"
        ${tb_dependency_libraries} ws2_32 iphlpapi ole32 bcrypt crypt32 dbghelp user32 gdi32 winmm imm32 oleaut32 version setupapi shell32 advapi32 uuid d3d12 dxgi dxguid cfgmgr32 hid)
    target_compile_definitions(TankBattlesRuntime INTERFACE NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
    find_package(SDL2 CONFIG REQUIRED)
    find_package(glslang CONFIG REQUIRED)
    find_package(Threads REQUIRED)
    find_package(CURL 7.77 REQUIRED)
    target_link_libraries(TankBattlesRuntime INTERFACE "${TB_RUNTIME_ROOT}/lib/${tb_boot}" "-Wl,--whole-archive" "${TB_RUNTIME_ROOT}/lib/${tb_host}" "-Wl,--no-whole-archive"
        "${TB_RUNTIME_ROOT}/lib/${tb_runtime}" glslang::glslang glslang::SPIRV SDL2::SDL2 Threads::Threads CURL::libcurl ${CMAKE_DL_LIBS} m)
    if(TARGET glslang::glslang-default-resource-limits)
        target_link_libraries(TankBattlesRuntime INTERFACE glslang::glslang-default-resource-limits)
    endif()
endif()
