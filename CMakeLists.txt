cmake_minimum_required(VERSION 3.20)
project(WiiUniversalRecompiler CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(WII_VERBOSE_BUILD_LOG "Show compiler and linker diagnostics" OFF)
if(WII_VERBOSE_BUILD_LOG)
    if(MSVC)
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/showIncludes>)
        add_link_options($<$<LINK_LANGUAGE:CXX>:/VERBOSE>)
    else()
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-v> $<$<COMPILE_LANGUAGE:CXX>:-ftime-report>)
        add_link_options($<$<LINK_LANGUAGE:CXX>:LINKER:--verbose>)
    endif()
endif()

# Single-config generators (Ninja/MinGW) have no per-config subdirectory; keep the
# documented build/Release layout used by the GUI, the README and CI.
if(NOT MSVC)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Release")
endif()

include_directories(include)

# Commit incorporato nei tre eseguibili: la release CI verifica che i binari
# pubblicati contengano esattamente lo SHA del tag.
set(WII_BUILD_COMMIT "unknown")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE _wii_git_commit
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _wii_git_rc)
    if(_wii_git_rc EQUAL 0 AND NOT _wii_git_commit STREQUAL "")
        set(WII_BUILD_COMMIT "${_wii_git_commit}")
    endif()
endif()
if(DEFINED ENV{GITHUB_SHA} AND NOT "$ENV{GITHUB_SHA}" STREQUAL "")
    set(WII_BUILD_COMMIT "$ENV{GITHUB_SHA}")
endif()
message(STATUS "WiiRecomp build commit: ${WII_BUILD_COMMIT}")
add_compile_definitions(WII_BUILD_COMMIT=${WII_BUILD_COMMIT})

if(WIN32)
    if(MINGW)
        # Static runtime so the built .exe files do not need MinGW DLLs on the user machine.
        add_link_options(-static -static-libgcc -static-libstdc++)
        set(WII_XINPUT xinput1_4)
        set(WII_XAUDIO2 xaudio2_8)
    else()
        set(WII_XINPUT xinput)
        set(WII_XAUDIO2 xaudio2)
    endif()
    set(WII_CRYPTO bcrypt)
else()
    find_package(OpenSSL REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
    find_package(Threads REQUIRED)
    set(WII_CRYPTO OpenSSL::Crypto)
endif()

# 1. Tool CLI di Ricompilazione Statica AOT (eseguibile da sviluppatore)
add_executable(wiirecomp
    src/recompiler/main.cpp
    src/recompiler/cli_main.cpp
)
if(WIN32)
    target_link_libraries(wiirecomp PRIVATE bcrypt)
else()
    target_link_libraries(wiirecomp PRIVATE ${WII_CRYPTO} Threads::Threads)
endif()
if(MSVC)
    target_compile_options(wiirecomp PRIVATE /MP)
endif()

# 2. Libreria Runtime Nativo (Windows Win32/D3D12, Linux SDL2)
add_library(WiiNativeRuntime INTERFACE)
target_include_directories(WiiNativeRuntime INTERFACE include)
if(WIN32)
    target_link_libraries(WiiNativeRuntime INTERFACE bcrypt)
else()
    target_link_libraries(WiiNativeRuntime INTERFACE ${WII_CRYPTO} PkgConfig::SDL2 Threads::Threads)
endif()

# 3. Target del Gioco Finale Nativo (Windows Win32 / DirectX 12)
# Quando 'recompiled_game.cpp' viene generato da wiirecomp, questo target produce Game_Native.exe
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/recompiled_game.cpp")
    # Il ricompilatore puo' suddividere il codice generato in piu' TU
    # (recompiled_game_1.cpp, ...) compilabili in parallelo su tutti i core.
    file(GLOB RECOMPILED_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/recompiled_game*.cpp")
    if(WIN32)
        add_executable(Game_Native WIN32
            src/runtime/native_main.cpp
            ${RECOMPILED_SOURCES}
        )
    else()
        add_executable(Game_Native
            src/runtime/native_main_linux.cpp
            ${RECOMPILED_SOURCES}
        )
    endif()
    if(NOT MSVC)
        # -O2 sull'intero target: il codice generato compila molto piu' in fretta
        # di -O3 a runtime equivalente (e i flag restano coerenti con la PCH).
        target_compile_options(Game_Native PRIVATE -O2)
    endif()
    # PCH sugli header runtime pesanti: senza, ogni TU parte li riparsa e li
    # riottimizza, annullando il guadagno dello split parallelo su tutti i core.
    # L'header condiviso generato (solo con --split > 1) fa parte della PCH.
    file(GLOB WII_GAME_SHARED_HEADER CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/recompiled_game_shared.hpp")
    target_compile_definitions(Game_Native PRIVATE NOMINMAX)
    target_precompile_headers(Game_Native PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include/wii_runtime.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/include/ppc_bitops.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/include/mod_engine.hpp
        ${CMAKE_CURRENT_SOURCE_DIR}/include/rel_runtime.hpp
        ${WII_GAME_SHARED_HEADER}
    )

    if(MSVC)
        target_compile_options(Game_Native PRIVATE /bigobj /MP)
    endif()

    target_link_libraries(Game_Native PRIVATE WiiNativeRuntime)
    if(WIN32)
        target_link_libraries(Game_Native PRIVATE
            d3d12
            dxgi
            d3dcompiler
            ${WII_XAUDIO2}
            ${WII_XINPUT}
            bcrypt
            winmm
        )
    endif()
    if(MSVC AND WII_GAME_MAP)
        target_link_options(Game_Native PRIVATE /MAP)
    endif()
endif()

# 4. Interfaccia Grafica della Ricompilazione Statica (Studio)
# Include lo stesso motore del CLI: un solo eseguibile fa da GUI e da ricompilatore.
if(WIN32)
    add_executable(WiiRecomp_Studio WIN32
        src/gui/main_gui.cpp
        src/recompiler/main.cpp
    )
    if(MSVC)
        target_compile_options(WiiRecomp_Studio PRIVATE /MP /bigobj)
        set_property(TARGET WiiRecomp_Studio PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
    # Incorpora i sorgenti del runtime nativo come risorse RCDATA numeriche (gli ID
    # stringa vengono uniti da windres): la risorsa 1 e' un manifesto con i percorsi
    # relativi, la 1001+i contiene l'i-esimo file. Senza la cartella del repo, la
    # GUI li estrae nel workspace utente e compila li'.
    file(GLOB WII_RUNTIME_HEADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp")
    list(APPEND WII_RUNTIME_HEADERS "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/native_main.cpp")
    set(_wii_rc "${CMAKE_CURRENT_BINARY_DIR}/embedded_runtime.rc")
    set(_wii_manifest "${CMAKE_CURRENT_BINARY_DIR}/embedded_runtime_manifest.txt")
    set(_wii_rc_lines "1 RCDATA \"${_wii_manifest}\"\n")
    set(_wii_manifest_lines "")
    set(_wii_id 1001)
    foreach(_h ${WII_RUNTIME_HEADERS})
        file(RELATIVE_PATH _rel "${CMAKE_CURRENT_SOURCE_DIR}" "${_h}")
        string(REPLACE "\\" "/" _rel "${_rel}")
        string(APPEND _wii_manifest_lines "${_rel}\n")
        string(APPEND _wii_rc_lines "${_wii_id} RCDATA \"${_h}\"\n")
        math(EXPR _wii_id "${_wii_id} + 1")
    endforeach()
    file(WRITE "${_wii_manifest}" "${_wii_manifest_lines}")
    file(WRITE "${_wii_rc}" "${_wii_rc_lines}")
    # windres non traccia i payload RCDATA: senza OBJECT_DEPENDS l'exe Studio resta
    # con le sorgenti runtime incorporate vecchie quando un header cambia.
    set_source_files_properties("${_wii_rc}" PROPERTIES OBJECT_DEPENDS "${WII_RUNTIME_HEADERS}")
    target_sources(WiiRecomp_Studio PRIVATE "${_wii_rc}")

    # Icona dell'eseguibile (logo), usata anche dall'installer Inno.
    set(_wii_studio_icon "${CMAKE_CURRENT_SOURCE_DIR}/installer/studio.ico")
    set(_wii_studio_icon_rc "${CMAKE_CURRENT_BINARY_DIR}/studio_icon.rc")
    file(WRITE "${_wii_studio_icon_rc}" "1 ICON \"${_wii_studio_icon}\"\n")
    target_sources(WiiRecomp_Studio PRIVATE "${_wii_studio_icon_rc}")

    # MinGW ignora il #pragma comment(linker, "/manifestdependency:...") in
    # main_gui.cpp: senza un manifesto risorsa comctl32 resta alla v5, che non
    # esporta TaskDialogIndirect, e l'exe non parte ("punto di ingresso mancante").
    if(NOT MSVC)
        set(_wii_studio_manifest "${CMAKE_CURRENT_BINARY_DIR}/WiiRecomp_Studio.manifest")
        file(WRITE "${_wii_studio_manifest}" "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
            "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\n"
            "  <dependency>\n"
            "    <dependentAssembly>\n"
            "      <assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\" processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\" />\n"
            "    </dependentAssembly>\n"
            "  </dependency>\n"
            "</assembly>\n")
        set(_wii_studio_manifest_rc "${CMAKE_CURRENT_BINARY_DIR}/studio_manifest.rc")
        file(WRITE "${_wii_studio_manifest_rc}" "1 24 \"${_wii_studio_manifest}\"\n")
        target_sources(WiiRecomp_Studio PRIVATE "${_wii_studio_manifest_rc}")
    endif()

    target_link_libraries(WiiRecomp_Studio PRIVATE
        bcrypt
        comctl32
        comdlg32
        dwmapi
        shell32
        winhttp
    )
else()
    find_package(Qt6 REQUIRED COMPONENTS Widgets Network)
    file(GLOB WII_RUNTIME_HEADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/include/*.hpp")
    add_executable(WiiRecomp_Studio
        src/gui/main_gui_qt.cpp
        src/recompiler/main.cpp
    )
    # Incorpora i sorgenti del runtime nel binario come risorse Qt: senza la
    # cartella del repo la GUI li estrae nel workspace utente e compila li'.
    qt_add_resources(WiiRecomp_Studio "embedded_runtime"
        PREFIX "/"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}"
        FILES ${WII_RUNTIME_HEADERS} "${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/native_main_linux.cpp"
    )
    target_link_libraries(WiiRecomp_Studio PRIVATE
        Qt6::Widgets
        Qt6::Network
        ${WII_CRYPTO}
        Threads::Threads
    )
endif()

# 5. Test di regressione (REL loader, Wiimote feedback, asset, IOS, audio AX)
option(WII_BUILD_TESTS "Build regression tests" ON)
if(WII_BUILD_TESTS)
    enable_testing()

    add_executable(test_build_log tests/test_build_log.cpp)
    add_test(NAME build_log COMMAND test_build_log)
    add_executable(test_studio_version tests/test_studio_version.cpp)
    add_test(NAME studio_version COMMAND test_studio_version)

    add_executable(test_rel_loader tests/test_rel_loader.cpp)
    target_include_directories(test_rel_loader PRIVATE include)
    if(MSVC)
        target_compile_options(test_rel_loader PRIVATE /MP)
    endif()

    add_executable(test_wiimote_feedback tests/test_wiimote_feedback.cpp tests/dummy_memory.cpp)
    target_include_directories(test_wiimote_feedback PRIVATE include)
    if(WIN32)
        target_link_libraries(test_wiimote_feedback PRIVATE bcrypt ${WII_XINPUT})
    else()
        target_link_libraries(test_wiimote_feedback PRIVATE ${WII_CRYPTO} Threads::Threads)
    endif()
    if(MSVC)
        target_compile_options(test_wiimote_feedback PRIVATE /MP)
    endif()
    add_test(NAME wiimote_feedback COMMAND test_wiimote_feedback)

    add_executable(test_asset_formats tests/test_asset_formats.cpp)
    target_include_directories(test_asset_formats PRIVATE include)
    add_test(NAME asset_formats COMMAND test_asset_formats)

    add_executable(test_system_ios tests/test_system_ios.cpp)
    target_include_directories(test_system_ios PRIVATE include)
    if(WIN32)
        target_link_libraries(test_system_ios PRIVATE bcrypt ${WII_XINPUT})
    else()
        target_link_libraries(test_system_ios PRIVATE ${WII_CRYPTO} Threads::Threads)
    endif()
    add_test(NAME system_ios COMMAND test_system_ios)

    add_executable(test_input_script tests/test_input_script.cpp)
    target_include_directories(test_input_script PRIVATE include)
    add_test(NAME input_script COMMAND test_input_script)

    add_executable(test_audio_ax tests/test_audio_ax.cpp)
    target_include_directories(test_audio_ax PRIVATE include)
    if(WIN32)
        target_link_libraries(test_audio_ax PRIVATE bcrypt ${WII_XINPUT})
    else()
        target_link_libraries(test_audio_ax PRIVATE ${WII_CRYPTO} Threads::Threads)
    endif()
    add_test(NAME audio_ax COMMAND test_audio_ax)

    # Fedelta' visiva GX: dithering RGBA6 e filtro texture bilineare.
    add_executable(test_gx_visual tests/test_gx_visual.cpp)
    target_include_directories(test_gx_visual PRIVATE include)
    add_test(NAME gx_visual COMMAND test_gx_visual)

    # Runtime GX: vertex/normali/luci, TEV, nebbia, texturing indiretto, copie EFB, SSAA.
    add_executable(test_gx_runtime tests/test_gx_runtime.cpp)
    target_include_directories(test_gx_runtime PRIVATE include)
    add_test(NAME gx_runtime COMMAND test_gx_runtime)

    # Backend GX DirectX 12 (solo Windows): mapping stato e codegen HLSL TEV.
    if(WIN32)
        add_executable(test_gx_d3d12 tests/test_gx_d3d12.cpp)
        target_include_directories(test_gx_d3d12 PRIVATE include)
        target_link_libraries(test_gx_d3d12 PRIVATE d3d12 dxgi d3dcompiler)
        add_test(NAME gx_d3d12 COMMAND test_gx_d3d12)
        # Backend su device reale (hardware o WARP): quad sintetico alpha/blend.
        add_executable(test_gx_d3d12_gpu tests/test_gx_d3d12_gpu.cpp)
        target_include_directories(test_gx_d3d12_gpu PRIVATE include)
        target_link_libraries(test_gx_d3d12_gpu PRIVATE d3d12 dxgi d3dcompiler)
        add_test(NAME gx_d3d12_gpu COMMAND test_gx_d3d12_gpu)
    endif()

    # Coerenza degli hook libc risolti per firma (cluster heap tutto HLE o tutto guest).
    add_executable(test_libogc_resolver tests/test_libogc_resolver.cpp)
    target_include_directories(test_libogc_resolver PRIVATE include)
    add_test(NAME libogc_resolver COMMAND test_libogc_resolver)
    add_executable(test_ppc_compat tests/test_ppc_compat.cpp)
    target_include_directories(test_ppc_compat PRIVATE include)
    add_test(NAME ppc_compat COMMAND test_ppc_compat)

    # Diagnostica del lifter: opcode/NO-OP non supportati devono essere contati.
    add_executable(test_lifter_diagnostics tests/test_lifter_diagnostics.cpp)
    target_include_directories(test_lifter_diagnostics PRIVATE include)
    add_test(NAME lifter_diagnostics COMMAND test_lifter_diagnostics)

    add_executable(test_disc_reader tests/test_disc_reader.cpp)
    target_include_directories(test_disc_reader PRIVATE include)
    if(WIN32)
        target_link_libraries(test_disc_reader PRIVATE bcrypt)
    else()
        target_link_libraries(test_disc_reader PRIVATE ${WII_CRYPTO})
    endif()
    add_test(NAME disc_reader COMMAND test_disc_reader)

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

        # Codegen end-to-end: DOL sintetico con due funzioni (--split 1 vs --split 2 + header condiviso)
        # e DOL grande per lo split automatico oltre la soglia di dimensione TU.
        set(WII_TEST_DOL "${CMAKE_CURRENT_BINARY_DIR}/test_codegen.dol")
        set(WII_TEST_LARGE_DOL "${CMAKE_CURRENT_BINARY_DIR}/test_codegen_large.dol")
        add_custom_command(
            OUTPUT "${WII_TEST_DOL}" "${WII_TEST_LARGE_DOL}"
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_test_dol.py" --multi "${WII_TEST_DOL}"
            COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_test_dol.py" --pad 30000 "${WII_TEST_LARGE_DOL}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_test_dol.py"
            COMMENT "Generating synthetic DOLs for test_codegen_split"
        )
        add_custom_target(generate_test_dol DEPENDS "${WII_TEST_DOL}" "${WII_TEST_LARGE_DOL}")
        add_executable(test_codegen_split tests/test_codegen_split.cpp src/recompiler/main.cpp)
        target_include_directories(test_codegen_split PRIVATE include)
        if(WIN32)
            target_link_libraries(test_codegen_split PRIVATE bcrypt)
        else()
            target_link_libraries(test_codegen_split PRIVATE ${WII_CRYPTO} Threads::Threads)
        endif()
        if(MSVC)
            target_compile_options(test_codegen_split PRIVATE /MP /bigobj)
        endif()
        add_dependencies(test_codegen_split generate_test_dol)
        add_test(NAME codegen_split COMMAND test_codegen_split "${WII_TEST_DOL}" "${CMAKE_CURRENT_BINARY_DIR}/codegen_split_out" "${WII_TEST_LARGE_DOL}")
    else()
        message(WARNING "Python 3 not found: test_rel_loader built but not registered with CTest")
    endif()

    # Umbrella target for CI: build every regression test without building Studio.
    add_custom_target(WiiRecomp_Tests DEPENDS
        test_build_log test_studio_version test_rel_loader test_wiimote_feedback
        test_asset_formats test_system_ios test_input_script test_audio_ax test_gx_visual test_gx_runtime
        test_libogc_resolver test_ppc_compat test_lifter_diagnostics test_disc_reader
        rel_runtime_compile_check test_codegen_split
    )
    if(WIN32)
        add_dependencies(WiiRecomp_Tests test_gx_d3d12 test_gx_d3d12_gpu)
    endif()
endif()
