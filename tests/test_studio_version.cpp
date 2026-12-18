#include "../src/gui/studio_version.hpp"

int main() {
    const auto a = ParseStudioVersion("v0.4.7");
    const auto b = ParseStudioVersion("0.4.6");
    if (!a || !b || !(*a > *b)) return 1;
    if (ParseStudioVersion(kStudioVersion) <= a) return 4;
    if (ParseStudioVersion("v0.4.7-beta") || ParseStudioVersion("0.4") ||
        ParseStudioVersion("0.4.7junk") || ParseStudioVersion("")) return 2;
    if (ParseStudioVersion("0.10.0") <= a) return 3;
    return 0;
}
