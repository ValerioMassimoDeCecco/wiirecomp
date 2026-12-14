cmake_minimum_required(VERSION 3.20)
project(WiiUniversalRecompiler CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(include)

# 1. Tool CLI di Ricompilazione Statica AOT (eseguibile da sviluppatore)
add_executable(wiirecomp
    src/recompiler/main.cpp
)
target_link_libraries(wiirecomp PRIVATE bcrypt)
if(MSVC)
    target_compile_options(wiirecomp PRIVATE /MP)
endif()

# 2. Libreria Runtime Nativo Windows
add_library(WiiNativeRuntime INTERFACE)
target_include_directories(WiiNativeRuntime INTERFACE include)
target_link_libraries(WiiNativeRuntime INTERFACE bcrypt)

# 3. Target del Gioco Finale Nativo (Windows Win32 / DirectX 12)
# Quando 'recompiled_game.cpp' viene generato da wiirecomp, questo target produce Game_Native.exe
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/recompiled_game.cpp")
    add_executable(Game_Native WIN32
        src/runtime/native_main.cpp
        recompiled_game.cpp
    )

    if(MSVC)
        target_compile_options(Game_Native PRIVATE /bigobj /MP)
    endif()

    target_link_libraries(Game_Native PRIVATE 
        WiiNativeRuntime 
        d3d12 
        dxgi 
        d3dcompiler 
        xaudio2 
        xinput
        bcrypt
    )
endif()

# 3b. Runtime Standalone Universale (JIT x86-64 per conversione 2-click senza compilatore)
add_executable(WiiRuntimeStub WIN32
    src/runtime/native_main.cpp
    src/runtime/standalone_entry.cpp
)
target_compile_definitions(WiiRuntimeStub PRIVATE WII_STANDALONE_RUNTIME)
if(MSVC)
    target_compile_options(WiiRuntimeStub PRIVATE /bigobj /MP)
    set_property(TARGET WiiRuntimeStub PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
target_link_libraries(WiiRuntimeStub PRIVATE
    WiiNativeRuntime
    d3d12
    dxgi
    d3dcompiler
    xaudio2
    xinput
    bcrypt
)
add_custom_command(TARGET WiiRuntimeStub POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:WiiRuntimeStub>"
        "${CMAKE_CURRENT_BINARY_DIR}/WiiRuntimeStub_embed.exe"
    COMMENT "Staging WiiRuntimeStub_embed.exe for WiiRecomp_Studio resources"
)

# 4. Interfaccia Grafica con Console in Tempo Reale (Studio GUI standalone 2-click)
set_source_files_properties(src/gui/studio.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/WiiRuntimeStub_embed.exe"
)
add_executable(WiiRecomp_Studio WIN32
    src/gui/main_gui.cpp
    src/gui/studio.rc
)
add_dependencies(WiiRecomp_Studio WiiRuntimeStub)
target_include_directories(WiiRecomp_Studio PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(MSVC)
    target_compile_options(WiiRecomp_Studio PRIVATE /MP)
    set_property(TARGET WiiRecomp_Studio PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
target_link_libraries(WiiRecomp_Studio PRIVATE
    comctl32
    dwmapi
    shell32
)

# 5. Test di regressione (REL loader, Wiimote feedback, WiiPack)
option(WII_BUILD_TESTS "Build regression tests" ON)
if(WII_BUILD_TESTS)
    enable_testing()

    add_executable(test_rel_loader tests/test_rel_loader.cpp)
    target_include_directories(test_rel_loader PRIVATE include)
    if(MSVC)
        target_compile_options(test_rel_loader PRIVATE /MP)
    endif()

    add_executable(test_wiimote_feedback tests/test_wiimote_feedback.cpp)
    target_include_directories(test_wiimote_feedback PRIVATE include)
    target_link_libraries(test_wiimote_feedback PRIVATE bcrypt xinput)
    if(MSVC)
        target_compile_options(test_wiimote_feedback PRIVATE /MP)
    endif()
    add_test(NAME wiimote_feedback COMMAND test_wiimote_feedback)

    add_executable(test_asset_formats tests/test_asset_formats.cpp)
    target_include_directories(test_asset_formats PRIVATE include)
    add_test(NAME asset_formats COMMAND test_asset_formats)

    add_executable(test_system_ios tests/test_system_ios.cpp)
    target_include_directories(test_system_ios PRIVATE include)
    target_link_libraries(test_system_ios PRIVATE bcrypt xinput)
    add_test(NAME system_ios COMMAND test_system_ios)

    add_executable(test_audio_ax tests/test_audio_ax.cpp)
    target_include_directories(test_audio_ax PRIVATE include)
    target_link_libraries(test_audio_ax PRIVATE bcrypt xinput)
    add_test(NAME audio_ax COMMAND test_audio_ax)

    add_executable(test_wiipack tests/test_wiipack.cpp)
    target_include_directories(test_wiipack PRIVATE include)
    if(MSVC)
        target_compile_options(test_wiipack PRIVATE /MP)
    endif()
    add_test(NAME wiipack COMMAND test_wiipack)

    add_executable(test_jit_gx_runtime tests/test_jit_gx_runtime.cpp)
    target_include_directories(test_jit_gx_runtime PRIVATE include)
    if(MSVC)
        target_compile_options(test_jit_gx_runtime PRIVATE /MP)
    endif()
    add_test(NAME jit_gx_runtime COMMAND test_jit_gx_runtime)

    # Compile-only check: rel_runtime.hpp must stay compatible with wii_runtime.hpp.
    add_library(rel_runtime_compile_check OBJECT tests/rel_runtime_compile.cpp)
    target_include_directories(rel_runtime_compile_check PRIVATE include)
    if(MSVC)
        target_compile_options(rel_runtime_compile_check PRIVATE /MP)
    endif()

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        set(WII_TEST_REL "${CMAKE_CURRENT_BINARY_DIR}/test_module.rel")
        add_custom_command(
            OUTPUT "${WII_TEST_REL}"
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_test_rel.py" "${WII_TEST_REL}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_test_rel.py"
            COMMENT "Generating synthetic REL for test_rel_loader"
        )
        add_custom_target(generate_test_rel DEPENDS "${WII_TEST_REL}")
        add_dependencies(test_rel_loader generate_test_rel)

        add_test(NAME rel_loader COMMAND test_rel_loader "${WII_TEST_REL}")
    else()
        message(WARNING "Python 3 not found: test_rel_loader built but not registered with CTest")
    endif()
endif()
