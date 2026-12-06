// Compile-time check for include/rel_runtime.hpp.
//
// This translation unit is built as an OBJECT library only: it makes sure the
// REL runtime integration keeps compiling together with wii_runtime.hpp. It is
// not linked or executed, so the two globals are just definitions for the
// extern declarations in wii_runtime.hpp.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "rel_runtime.hpp"

namespace WiiPort {
NativeWiiRuntime g_Memory;
PPCContext g_GameContext;
} // namespace WiiPort
