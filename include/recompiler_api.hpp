#pragma once

// Entry point of the static (AOT) PowerPC -> C++ recompiler.
// Shared by the wiirecomp CLI and by WiiRecomp Studio, which embeds it.
int RunWiiRecompiler(int argc, char* argv[]);
