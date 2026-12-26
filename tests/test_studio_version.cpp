#include "../src/gui/studio_version.hpp"

#include <string>

int main() {
    const auto a = ParseStudioVersion("v0.4.7");
    const auto b = ParseStudioVersion("0.4.6");
    if (!a || !b || !(*a > *b)) return 1;
    if (ParseStudioVersion(kStudioVersion) <= a) return 4;
    if (ParseStudioVersion("v0.4.7-beta") || ParseStudioVersion("0.4") ||
        ParseStudioVersion("0.4.7junk") || ParseStudioVersion("")) return 2;
    if (ParseStudioVersion("0.10.0") <= a) return 3;
    const auto installer = StudioInstallerPath("v0.4.9");
    if (!installer || *installer != "/ValerioMassimoDeCecco/wiirecomp/releases/download/v0.4.9/WiiRecomp_Studio_Setup.exe") return 5;
    if (StudioInstallerPath("../v0.4.9") || StudioInstallerPath("v0.4.9-beta")) return 6;

    if (StudioDisplayVersion("v0.4.18") != "0.4.18" || StudioDisplayVersion("1.1.0") != "1.1.0") return 7;

    // Digest sha256: 64 cifre esadecimali, normalizzate in minuscolo.
    const auto digest = ParseSha256Digest("sha256:6E126C47A4EFD1A3497D91A3C2245447127BB9D5810D7406CDE6560C9BEA20F3");
    if (!digest || *digest != "6e126c47a4efd1a3497d91a3c2245447127bb9d5810d7406cde6560c9bea20f3") return 8;
    if (ParseSha256Digest("md5:6e126c47a4efd1a3497d91a3c2245447127bb9d5810d7406cde6560c9bea20f3") ||
        ParseSha256Digest("sha256:xyz") ||
        ParseSha256Digest("sha256:6e126c47a4efd1a3497d91a3c2245447127bb9d5810d7406cde6560c9bea20f") ||
        ParseSha256Digest("")) return 9;

    // Release completa: l'asset di setup va scelto per nome esatto, non per posizione,
    // e i metadati dell'AppImage non devono essere confusi con i suoi.
    const std::string releaseJson = R"JSON({
      "url": "https://api.github.com/repos/ValerioMassimoDeCecco/wiirecomp/releases/1",
      "tag_name": "v0.4.18",
      "name": "v0.4.18",
      "draft": false,
      "prerelease": false,
      "assets": [
        {
          "name": "WiiRecomp_Studio-x86_64.AppImage",
          "size": 36624888,
          "digest": "sha256:53e526363232b1c80eb63cfd4a93c0e20fee984b756e589d0db258eec4046a5e",
          "browser_download_url": "https://github.com/ValerioMassimoDeCecco/wiirecomp/releases/download/v0.4.18/WiiRecomp_Studio-x86_64.AppImage"
        },
        {
          "name": "WiiRecomp_Studio_Setup.exe",
          "size": 2587150,
          "digest": "sha256:6e126c47a4efd1a3497d91a3c2245447127bb9d5810d7406cde6560c9bea20f3",
          "browser_download_url": "https://github.com/ValerioMassimoDeCecco/wiirecomp/releases/download/v0.4.18/WiiRecomp_Studio_Setup.exe"
        },
        {
          "name": "WiiRecomp_Studio_Setup.exe.bak",
          "size": 1,
          "digest": "sha256:0000000000000000000000000000000000000000000000000000000000000000"
        }
      ]
    })JSON";
    const auto release = ParseStudioRelease(releaseJson);
    if (!release || release->tag != "v0.4.18" || release->assets.size() != 3) return 10;
    const auto* setup = FindStudioReleaseAsset(*release, "WiiRecomp_Studio_Setup.exe");
    if (!setup || !setup->size || *setup->size != 2587150) return 11;
    if (!setup->sha256 || *setup->sha256 != "6e126c47a4efd1a3497d91a3c2245447127bb9d5810d7406cde6560c9bea20f3") return 12;
    if (FindStudioReleaseAsset(*release, "WiiRecomp_Studio_Setup") != nullptr ||
        FindStudioReleaseAsset(*release, "WiiRecomp_Studio_Setup.EXE") != nullptr) return 13;

    // Solo AppImage: il setup non c'è e non deve essere preso un altro asset.
    const auto appOnly = ParseStudioRelease(R"({"tag_name":"v0.4.19","assets":[{"name":"WiiRecomp_Studio-x86_64.AppImage","size":10,"digest":"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}]})");
    if (!appOnly || FindStudioReleaseAsset(*appOnly, "WiiRecomp_Studio_Setup.exe") != nullptr) return 14;

    // Metadati mancanti o non validi: size/digest restano vuoti e il chiamante rifiuta l'asset.
    const auto missingDigest = ParseStudioRelease(R"({"tag_name":"v0.4.19","assets":[{"name":"WiiRecomp_Studio_Setup.exe","size":10}]})");
    const auto* noDigest = missingDigest ? FindStudioReleaseAsset(*missingDigest, "WiiRecomp_Studio_Setup.exe") : nullptr;
    if (!noDigest || noDigest->sha256 || !noDigest->size || *noDigest->size != 10) return 15;
    const auto missingSize = ParseStudioRelease(R"({"tag_name":"v0.4.19","assets":[{"name":"WiiRecomp_Studio_Setup.exe","digest":"sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"}]})");
    const auto* noSize = missingSize ? FindStudioReleaseAsset(*missingSize, "WiiRecomp_Studio_Setup.exe") : nullptr;
    if (!noSize || noSize->size || !noSize->sha256) return 16;
    const auto badMeta = ParseStudioRelease(R"({"tag_name":"v0.4.19","assets":[{"name":"WiiRecomp_Studio_Setup.exe","size":"10","digest":"sha256:xyz"},{"name":"WiiRecomp_Studio_Setup.exe","size":-5,"digest":null}]})");
    if (!badMeta) return 17;
    for (const auto& asset : badMeta->assets) {
        if (asset.size || asset.sha256) return 18;
    }

    // JSON malformato o senza tag_name: nessuna release valida.
    if (ParseStudioRelease("") || ParseStudioRelease("{") || ParseStudioRelease(R"({"tag_name":"v0.4.19",})") ||
        ParseStudioRelease(R"({"assets":[]})") || ParseStudioRelease(R"({"tag_name":19})") ||
        ParseStudioRelease(R"({"tag_name":"v0.4.19"}) trailing") ||
        ParseStudioRelease(R"({"tag_name":"v0.4.19","assets":{}})")) return 19;

    // Stringhe con escape e asset in ordine inverso.
    const auto escaped = ParseStudioRelease(R"({"tag_name":"v0.5.0","assets":[{"name":"WiiRecomp\u005fStudio\u005fSetup.exe","size":42,"digest":"sha256:CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC"}]})");
    const auto* escSetup = escaped ? FindStudioReleaseAsset(*escaped, "WiiRecomp_Studio_Setup.exe") : nullptr;
    if (!escaped || !escSetup || !escSetup->size || *escSetup->size != 42 || !escSetup->sha256 ||
        *escSetup->sha256 != "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc") return 20;

    // Formattazione di MB e tempo stimato.
    if (FormatStudioMegabytes(0) != "0,0 MB") return 21;
    if (FormatStudioMegabytes(31457280ull) != "30,0 MB") return 22;
    if (FormatStudioMegabytes(31457280ull + 419430ull) != "30,4 MB") return 23; // 30,4 MiB
    if (FormatStudioMegabytes(2587150ull) != "2,5 MB") return 24;
    if (FormatStudioEta(0, 100, 1000) != "pochi secondi rimanenti") return 25;
    if (FormatStudioEta(100, 0, 1000) != "calcolo del tempo rimanente" ||
        FormatStudioEta(100, 100, 0) != "calcolo del tempo rimanente") return 26;
    if (FormatStudioEta(18, 32, 10000) != "circa 6 s rimanenti") return 27; // 18/32*10 = 5.625 -> 6
    if (FormatStudioEta(100, 100, 2000) != "circa 2 s rimanenti") return 28;
    if (FormatStudioEta(1000, 100, 10000) != "circa 2 min rimanenti") return 29; // 100 s -> 2 min
    if (FormatStudioEta(100000, 100, 10000) != "circa 3 h rimanenti") return 30; // 10000 s -> 3 h
    if (FormatStudioEta(59, 100, 1000) != "circa 1 s rimanenti") return 31;     // 0.59 s -> 1 s
    if (FormatStudioEta(100, 100, 1000) != "circa 1 s rimanenti") return 32;
    if (FormatStudioEta(3540, 1, 1000) != "circa 59 min rimanenti") return 33; // 3540 s = 59 min
    if (FormatStudioEta(3600, 1, 1000) != "circa 1 h rimanenti") return 34;    // 3600 s = 1 h
    if (FormatStudioEta(3660, 1, 1000) != "circa 2 h rimanenti") return 35;    // 3660 s -> 2 h
    return 0;
}
