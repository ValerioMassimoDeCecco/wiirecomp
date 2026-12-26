#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include "../include/input_manager.hpp"

using namespace WiiPort;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s (line %d)\n", msg, __LINE__); ++failures; } else { std::printf("ok: %s\n", msg); } } while (0)

int main() {
    // --- ApplyInputMask ---
    VirtualWiimoteState s;

    // Maschera zero: tutto falso
    InputManager::ApplyInputMask(s, 0u);
    CHECK(!s.btnA && !s.btnB && !s.btn1 && !s.btn2 && !s.dpadUp, "mask 0: tutto falso");
    CHECK(s.nunchukStickX == 0.0f && s.nunchukStickY == 0.0f, "mask 0: stick azzerati");

    // Maschera con solo A
    InputManager::ApplyInputMask(s, 1u << 0);
    CHECK(s.btnA && !s.btnB && !s.btn1, "mask bit0: solo A");

    // Maschera con B + Home
    InputManager::ApplyInputMask(s, (1u << 1) | (1u << 6));
    CHECK(!s.btnA && s.btnB && !s.btn1 && s.btnHome, "mask bit1+6: B e Home");

    // D-pad
    InputManager::ApplyInputMask(s, (1u << 7) | (1u << 8) | (1u << 9) | (1u << 10));
    CHECK(s.dpadUp && s.dpadDown && s.dpadLeft && s.dpadRight, "mask bit7-10: D-pad tutto");

    // Nunchuk / Classic
    InputManager::ApplyInputMask(s, (1u << 11) | (1u << 12) | (1u << 13) | (1u << 14));
    CHECK(s.btnC && s.btnZ && s.btnZL && s.btnZR, "mask bit11-14: C, Z, ZL, ZR");

    // Classic X/Y/L/R
    InputManager::ApplyInputMask(s, (1u << 15) | (1u << 16) | (1u << 17) | (1u << 18));
    CHECK(s.btnX && s.btnY && s.btnL && s.btnR, "mask bit15-18: X, Y, L, R");

    // ResetSlotInputs chiamato da ApplyInputMask: bit precedenti devono sparire
    InputManager::ApplyInputMask(s, 1u << 0); // solo A
    CHECK(s.btnA && !s.btnB, "ApplyInputMask resetta bit precedenti");

    // --- LoadInputScript ---
    std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "wiirecomp_input_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);
    std::string scriptPath = (tmpDir / "script.txt").string();

    // File vuoto: non attivo
    {
        std::ofstream f(scriptPath);
        f << "\n# commento\n   \n";
        f.close();
        InputManager::s_InputScript.clear();
        InputManager::s_InputScriptIdx = 0;
        InputManager::s_InputScriptActive = false;
        bool ok = InputManager::LoadInputScript(scriptPath);
        CHECK(!ok, "file vuoto: script non attivo");
        CHECK(InputManager::s_InputScript.empty(), "file vuoto: nessun frame");
    }

    // File con maschere
    {
        std::ofstream f(scriptPath);
        f << "# commento iniziale\n";
        f << "00000001\n";   // frame 0: A
        f << "   \n";          // linea vuota ignorata
        f << "00000003\n";   // frame 1: A+B
        f << "# commento a fine\n";
        f << "FF\n";          // frame 2: tutti i bit bassi
        f.close();
        InputManager::s_InputScript.clear();
        InputManager::s_InputScriptIdx = 0;
        InputManager::s_InputScriptActive = false;
        bool ok = InputManager::LoadInputScript(scriptPath);
        CHECK(ok, "file con maschere: caricato");
        CHECK(InputManager::s_InputScript.size() == 3, "file con maschere: 3 frame");
        CHECK(InputManager::s_InputScript[0] == 1u, "frame 0: mask=1");
        CHECK(InputManager::s_InputScript[1] == 3u, "frame 1: mask=3");
        CHECK(InputManager::s_InputScript[2] == 0xFFu, "frame 2: mask=0xFF");

        // NextInputMask avanza
        uint32_t mask = 0;
        CHECK(InputManager::NextInputMask(mask) && mask == 1u, "NextInputMask frame 0");
        CHECK(InputManager::NextInputMask(mask) && mask == 3u, "NextInputMask frame 1");
        CHECK(InputManager::NextInputMask(mask) && mask == 0xFFu, "NextInputMask frame 2");
        CHECK(!InputManager::NextInputMask(mask), "NextInputMask oltre fine: falso");

        // Applica le maschere dallo script
        InputManager::s_InputScriptIdx = 0;
        InputManager::NextInputMask(mask);
        InputManager::ApplyInputMask(s, mask);
        CHECK(s.btnA && !s.btnB, "script frame 0: A premuto");

        InputManager::NextInputMask(mask);
        InputManager::ApplyInputMask(s, mask);
        CHECK(s.btnA && s.btnB, "script frame 1: A+B premuti");

        InputManager::NextInputMask(mask);
        InputManager::ApplyInputMask(s, mask);
        CHECK(s.btnA && s.btnB && s.btn1 && s.btn2 && s.btnPlus && s.btnMinus && s.btnHome,
              "script frame 2: bit bassi premuti");

        // Script esaurito: lo slot 0 resta neutro e non ricade su tastiera/mouse.
        CHECK(InputManager::IsInputScriptActive(), "script ancora attivo dopo l'ultimo frame");
        CHECK(InputManager::NextScriptFrame() == 0u, "frame oltre fine script: maschera neutra");
        uint32_t beyondMask = 0xFFFFFFFFu;
        CHECK(!InputManager::NextInputMask(beyondMask), "NextInputMask oltre fine: falso (bis)");

        // File inesistente: disattiva anche l'eventuale script precedente.
        {
            bool ok = InputManager::LoadInputScript("percorso/inesistente.txt");
            CHECK(!ok, "file inesistente: non caricato");
            CHECK(!InputManager::IsInputScriptActive(), "file inesistente: script disattivato");
        }
    }

    // File inesistente
    {
        InputManager::s_InputScript.clear();
        InputManager::s_InputScriptIdx = 0;
        InputManager::s_InputScriptActive = false;
        bool ok = InputManager::LoadInputScript("percorso/inesistente.txt");
        CHECK(!ok, "file inesistente: non caricato");
    }

    std::filesystem::remove_all(tmpDir, ec);

    if (failures == 0) {
        std::printf("ALL INPUT SCRIPT TESTS PASSED\n");
        return 0;
    }
    std::printf("%d INPUT SCRIPT TEST(S) FAILED\n", failures);
    return 1;
}
