cmake_minimum_required(VERSION 3.20)
project(TankBattlesRecomp LANGUAGES C CXX)
set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

foreach(required TB_PORT_ROOT TB_RUNTIME_ROOT TB_RUNTIME_EXPECTED_SOURCE RECOMP_DIR PS3RECOMP_DIR PORT_SPU_INPUTS)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "Set ${required}")
    endif()
endforeach()
foreach(path_variable TB_PORT_ROOT TB_RUNTIME_ROOT RECOMP_DIR PS3RECOMP_DIR PORT_SPU_INPUTS)
    file(TO_CMAKE_PATH "${${path_variable}}" ${path_variable})
endforeach()

include("${TB_RUNTIME_ROOT}/cmake/RuntimeConsumer.cmake")
find_package(Python3 3.11 COMPONENTS Interpreter REQUIRED)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TB_PORT_ROOT}/scripts/patch_online_pacing.py" "${TB_PORT_ROOT}/scripts/patch_campaign_trace.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TB_PORT_ROOT}/scripts/patch_campaign_input.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TB_PORT_ROOT}/scripts/patch_campaign_ui.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TB_PORT_ROOT}/scripts/patch_network_events.py" "${TB_PORT_ROOT}/scripts/patch_battle_pause.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TB_PORT_ROOT}/scripts/patch_flamethrower_diagnostic.py")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${TB_PORT_ROOT}/scripts/patch_network_events.py"
    "${RECOMP_DIR}" COMMAND_ERROR_IS_FATAL ANY)
include("${PS3RECOMP_DIR}/cmake/PS3RecompSPU.cmake")
ps3recomp_generate_spu("${CMAKE_CURRENT_BINARY_DIR}/generated_spu" "${PORT_SPU_INPUTS}")
file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS "${RECOMP_DIR}/*.c" "${RECOMP_DIR}/*.cpp")
if(NOT EXISTS "${RECOMP_DIR}/ppu_recomp.h" OR NOT RECOMP_SOURCES)
    message(FATAL_ERROR "Missing complete locally translated PPU sources in ${RECOMP_DIR}")
endif()

include("${TB_PORT_ROOT}/cmake/TitleCompileFlags.cmake")
tb_title_sources(RECOMP_SOURCES ${RECOMP_SOURCES})
add_executable(TankBattlesRecomp
    "${TB_PORT_ROOT}/battle_pause_native.cpp"
    "${TB_PORT_ROOT}/flamethrower_diagnostic.cpp"
    "${TB_PORT_ROOT}/campaign_ui_native.cpp" "${TB_PORT_ROOT}/campaign_native_input.cpp" "${TB_PORT_ROOT}/campaign_trace.cpp" "${TB_PORT_ROOT}/runtime_entry.cpp" "${TB_PORT_ROOT}/online_pacing.cpp" ${RECOMP_SOURCES} ${SPU_GENERATED_SOURCES})
target_include_directories(TankBattlesRecomp BEFORE PRIVATE
    "${RECOMP_DIR}" "${TB_PORT_ROOT}" "${PS3RECOMP_DIR}/runtime/ppu")
target_link_libraries(TankBattlesRecomp PRIVATE TankBattlesRuntime)
tb_title_compile_flags(TankBattlesRecomp)
set_target_properties(TankBattlesRecomp PROPERTIES LINKER_LANGUAGE CXX)
set_source_files_properties(${SPU_GENERATED_SOURCES} PROPERTIES
    INCLUDE_DIRECTORIES "${TB_RUNTIME_ROOT}/sdk/runtime/spu"
    COMPILE_DEFINITIONS SPU_USE_DISPATCH_MT)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(TankBattlesRecomp PRIVATE "$<$<CONFIG:Release>:-O2>")
    set_source_files_properties(${SPU_GENERATED_SOURCES} PROPERTIES COMPILE_OPTIONS "-O2")
    if(MSVC)
        target_compile_options(TankBattlesRecomp PRIVATE /MP4)
        # Optional link map for scripts/sample_windows_cpu.py (profiling only;
        # it names the translated game's functions, so keep it local).
        option(TB_LINK_MAP "Write TankBattlesRecomp.map next to the player for CPU sampling" OFF)
        if(TB_LINK_MAP)
            target_link_options(TankBattlesRecomp PRIVATE "/lldmap:$<TARGET_FILE_DIR:TankBattlesRecomp>/TankBattlesRecomp.map")
        endif()
        tb_title_warning_flags(tb_title_warnings)
        set_source_files_properties(${RECOMP_SOURCES} PROPERTIES COMPILE_OPTIONS "${tb_title_warnings}")
    else()
        # Lifted code trips thousands of style warnings; keep setup logs readable.
        tb_title_warning_flags(tb_title_warnings)
        set_source_files_properties(${RECOMP_SOURCES} PROPERTIES COMPILE_OPTIONS "${tb_title_warnings}")
    endif()
endif()
if(WIN32 AND EXISTS "${TB_PORT_ROOT}/app.rc")
    target_sources(TankBattlesRecomp PRIVATE "${TB_PORT_ROOT}/app.rc")
endif()
include("${TB_PORT_ROOT}/cmake/PlayerLauncher.cmake")
if(APPLE)
    # Frameworks/ and Resources/ beside the player folder carry the bundled
    # libraries and the MoltenVK driver description.
    tb_stage_runtime_libraries(TankBattlesRecomp)
    tb_stage_runtime_libraries(PlayTankBattles)
endif()
