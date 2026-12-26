// Definizioni delle variabili globali del runtime necessarie ai test di
// regressione (es. test_wiimote_feedback.cpp). wii_runtime.hpp le dichiara
// solo come 'extern'; qui forniamo la definizione una volta sola, così il
// linker le risolve senza che ogni test le ridefronti (evitando ambiguità
// tra dichiarazione 'extern' e definizione su toolchain diverse).
#include "wii_runtime.hpp"

namespace WiiPort {
NativeWiiRuntime g_Memory;
PPCContext g_GameContext;
}
