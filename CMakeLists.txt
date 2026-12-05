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

# 4. Interfaccia Grafica con Console in Tempo Reale (Studio GUI)
add_executable(WiiRecomp_Studio WIN32
    src/gui/main_gui.cpp
)
target_link_libraries(WiiRecomp_Studio PRIVATE
    comctl32
    dwmapi
    shell32
)

# 5. Test di regressione del loader REL (richiede Python 3 per generare il modulo)
option(WII_BUILD_TESTS "Build REL loader regression test" ON)
if(WII_BUILD_TESTS)
    add_executable(test_rel_loader tests/test_rel_loader.cpp)
    target_include_directories(test_rel_loader PRIVATE include)
    if(MSVC)
        target_compile_options(test_rel_loader PRIVATE /MP)
    endif()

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

        enable_testing()
        add_test(NAME rel_loader COMMAND test_rel_loader "${WII_TEST_REL}")
    else()
        message(WARNING "Python 3 not found: test_rel_loader built but not registered with CTest")
    endif()
endif()
