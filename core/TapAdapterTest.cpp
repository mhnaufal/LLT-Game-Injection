// RX-14 tests: the image shapes are the four this branch has actually seen -- Rogue Trader (Unity Mono), Slime Rancher 2
// (Unity 6 IL2CPP, an Epic install read on 2026-11-19), Last Train Home (Unreal 4.27 Shipping), and a plain Windows
// process. The marker lists are copied from what `install.ps1` detects and from the unfiltered folder listings, not
// invented, because a detection rule tested against invented input proves only that the test compiles.
//
// No framework, same as `ClassifyTest.cpp`: this has to build with a bare cl.exe and no package manager.
#include "TapAdapter.h"

#include <cstdio>
#include <string>
#include <vector>

using llt::tap::AdapterSpec;
using llt::tap::Detect;
using llt::tap::DiagnosticLine;
using llt::tap::Match;
using llt::tap::Outcome;
using llt::tap::ProcessImage;

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(const bool condition, const char *expression, const char *file, const int line)
    {
        ++g_checks;
        if (!condition)
        {
            ++g_failures;
            std::printf("FAIL %s:%d  %s\n", file, line, expression);
        }
    }

#define CHECK(expr) Check((expr), #expr, __FILE__, __LINE__)

    bool Contains(const std::string &text, const std::string &wanted)
    {
        return text.find(wanted) != std::string::npos;
    }

    // The four real images, in the order the sections of README.md describe them.
    ProcessImage RogueTrader()
    {
        ProcessImage image;
        image.exeName = "WH40KRT.exe";
        image.installDir = "D:\\GAMES\\Warhammer 40,000 Rogue Trader";
        image.modules = {"mono-2.0-bdwgc.dll", "WinHTTP.dll"};
        image.files = {"MonoBleedingEdge\\", "WH40KRT_Data\\Managed\\", "WH40KRT_Data\\Plugins\\"};
        image.engineVersion = "6000.0.64";
        return image;
    }

    ProcessImage SlimeRancher()
    {
        ProcessImage image;
        image.exeName = "SlimeRancher2.exe";
        image.installDir = "D:\\GAMES\\SlimeRancher2";
        image.modules = {"UnityPlayer.dll", "GameAssembly.dll"};
        image.files = {"GameAssembly.dll", "SlimeRancher2_Data\\il2cpp_data\\", "UnrealEngine.dll"};
        image.engineVersion = "6000.0.73f1";
        return image;
    }

    ProcessImage LastTrainHome()
    {
        ProcessImage image;
        image.exeName = "Train-Win64-Shipping.exe";
        image.installDir = "D:\\SteamLibrary\\steamapps\\common\\LastTrainHome";
        image.modules = {"Train-Win64-Shipping.exe", "D3D11.dll"};
        image.files = {"Engine\\Binaries\\Win64\\", "Train\\Content\\Paks\\"};
        image.engineVersion = "4.27.2";
        return image;
    }

    ProcessImage Notepad()
    {
        ProcessImage image;
        image.exeName = "notepad.exe";
        image.installDir = "C:\\Windows\\System32";
        image.modules = {"notepad.exe", "ntdll.dll", "KERNEL32.DLL"};
        return image;
    }

    void RegistryMatchesTheWireVocabulary()
    {
        const auto adapters = llt::tap::Adapters();
        CHECK(adapters.size() == 3);

        // WIRE.md section 1 fixes these three values. A registry id that drifts from them would put an engine on the
        // wire that the core's own vocabulary does not contain.
        CHECK(adapters[0].id == std::string("unity.mono"));
        CHECK(adapters[1].id == std::string("unity.il2cpp"));
        CHECK(adapters[2].id == std::string("unreal"));

        // Named exactly as they are on disk, so a rename in `loader/` or `shim-unreal/` fails a test instead of
        // producing an attach that cannot find its binary.
        CHECK(adapters[0].tapBinary == std::string("loader/out/LltTap.Native.dll"));
        CHECK(adapters[1].tapBinary == std::string("loader/out/LltTap.Il2Cpp.dll"));
        CHECK(adapters[2].tapBinary == std::string("shim-unreal/out/LltUnrealShim.dll"));

        for (const AdapterSpec &adapter : adapters)
        {
            CHECK(adapter.attachment != nullptr && adapter.attachment[0] != '\0');
            CHECK(adapter.trusts != nullptr && adapter.trusts[0] != '\0');
            CHECK(adapter.needs != nullptr && adapter.needs[0] != '\0');
        }

        // Only Unreal is version-gated: its layout is per-build, while Unity's setter hooks are resolved at attach
        // time. RX-15 closed 2026-12-08, so the Unreal gate is a **range**: 4.27 on Last Train Home, 5.4 on Still Wakes the
        // Deep, and anything else refused with the number it read.
        CHECK(adapters[0].knownMajor == 0);
        CHECK(adapters[1].knownMajor == 0);
        CHECK(adapters[2].knownMajor == 4);
        CHECK(adapters[2].knownMajorLast == 5);
    }

    void RogueTraderIsUnityMono()
    {
        const Match match = Detect(RogueTrader());
        CHECK(match.outcome == Outcome::Claimed);
        CHECK(match.adapter != nullptr);
        CHECK(match.adapter != nullptr && match.adapter->id == std::string("unity.mono"));
        CHECK(match.claims.size() == 1);
        CHECK(match.engineMajor == 6000);
        CHECK(!match.evidence.empty());
    }

    void SlimeRancherIsUnityIl2Cpp()
    {
        // The point of this fixture: an IL2CPP game, on Unity 6, with a file called `UnrealEngine.dll` in its folder --
        // which must not make it look like Unreal.
        const Match match = Detect(SlimeRancher());
        CHECK(match.outcome == Outcome::Claimed);
        CHECK(match.adapter != nullptr && match.adapter->id == std::string("unity.il2cpp"));
        CHECK(match.engineMajor == 6000);
    }

    void LastTrainHomeIsUnrealFour()
    {
        const Match match = Detect(LastTrainHome());
        CHECK(match.outcome == Outcome::Claimed);
        CHECK(match.adapter != nullptr && match.adapter->id == std::string("unreal"));
        CHECK(match.engineMajor == 4);
    }

    void UE5IsClaimedNowThatRX15Passed()
    {
        // The gate that refused this game on 2026-12-08, before the fix: the adapter said "a UE5 build is refused until
        // RX-15", and RX-15 had already closed. The adapter now claims major 5 and lets the shim do the structural check,
        // so an unproved 5.x build is refused **with its numbers** one layer in instead of at the door.
        ProcessImage image = LastTrainHome();
        image.engineVersion = "5.4.3";
        const Match match = Detect(image);
        CHECK(match.outcome == Outcome::Claimed);
        CHECK(match.adapter != nullptr && match.adapter->id == std::string("unreal"));
        CHECK(match.engineMajor == 5);
    }

    void UnrealSixIsRefused()
    {
        ProcessImage image = LastTrainHome();
        image.engineVersion = "6.1.0";
        const Match match = Detect(image);
        CHECK(match.outcome == Outcome::UnsupportedVersion);
        CHECK(match.adapter == nullptr);
        CHECK(match.claims.size() == 1);

        const std::string line = DiagnosticLine(match, image);
        CHECK(Contains(line, "engine major is 6"));
        CHECK(Contains(line, "4.27"));
    }

    void UnrealWithNoVersionIsRefused()
    {
        ProcessImage image = LastTrainHome();
        image.engineVersion.clear();
        const Match match = Detect(image);
        CHECK(match.outcome == Outcome::UnknownVersion);
        CHECK(match.adapter == nullptr);
        CHECK(Contains(DiagnosticLine(match, image), "states no engine version"));
    }

    void NotepadIsNotAGame()
    {
        const ProcessImage image = Notepad();
        const Match match = Detect(image);
        CHECK(match.outcome == Outcome::NoClaim);
        CHECK(match.adapter == nullptr);
        CHECK(match.claims.empty());

        // One line, and it names all three rules and every marker that came back empty. That is the acceptance: a
        // refusal nobody can act on is a refusal that gets reported as a crash.
        const std::string line = DiagnosticLine(match, image);
        CHECK(Contains(line, "no adapter claims notepad.exe"));
        CHECK(Contains(line, "unity.mono"));
        CHECK(Contains(line, "unity.il2cpp"));
        CHECK(Contains(line, "unreal"));
        CHECK(Contains(line, "MonoBleedingEdge"));
        CHECK(Contains(line, "GameAssembly.dll"));
        CHECK(Contains(line, "Shipping.exe"));
        CHECK(line.find('\n') == std::string::npos);
    }

    void TwoFamiliesClaimingIsAmbiguous()
    {
        // The Unity rules cannot both fire -- Mono requires the **absence** of GameAssembly.dll -- so the overlap that
        // is left today is a Unity build named like an Unreal one: `-Shipping.exe` with an `Engine\` folder beside it.
        // Contrived, and still worth a refusal, because the registry grows (RX-15 adds a UE5 entry, RX-16 may add a
        // custom one) and "first match wins" is how a growing table starts reading the wrong engine.
        ProcessImage image = SlimeRancher();
        image.exeName = "Slime-Win64-Shipping.exe";
        image.files.push_back("Engine\\");
        const Match match = Detect(image);
        CHECK(match.outcome == Outcome::Ambiguous);
        CHECK(match.adapter == nullptr);
        CHECK(match.claims.size() == 2);
        CHECK(Contains(DiagnosticLine(match, image), "refusing"));
    }

    void NamesCompareCaseInsensitively()
    {
        ProcessImage image;
        image.exeName = "SlimeRancher2.EXE";
        image.files = {"SLIMERANCHER2_DATA\\IL2CPP_DATA\\"};
        image.modules = {"GAMEASSEMBLY.DLL"};
        CHECK(Detect(image).adapter != nullptr);
        CHECK(Detect(image).outcome == Outcome::Claimed);
    }

    void ManagedWithoutTheRuntimeIsNotMono()
    {
        ProcessImage image;
        image.exeName = "tool.exe";
        image.files = {"tool_Data\\Managed\\"};
        CHECK(Detect(image).outcome == Outcome::NoClaim);
    }

    void AShippingExeWithoutEngineIsNotUnreal()
    {
        ProcessImage image;
        image.exeName = "Update-Win64-Shipping.exe";
        image.files = {"Content\\"};
        CHECK(Detect(image).outcome == Outcome::NoClaim);
    }

    void LastSegmentDoesNotMatchAFileName()
    {
        // `Managed.txt` is not the `Managed` folder. This is the shape a substring search would get wrong.
        ProcessImage image;
        image.exeName = "tool.exe";
        image.files = {"notes\\Managed.txt", "MonoBleedingEdge.txt"};
        CHECK(Detect(image).outcome == Outcome::NoClaim);
    }

    void EngineMajorIsReadForEveryShape()
    {
        struct Case
        {
            const char *version;
            std::uint32_t major;
        };
        const Case cases[] = {{"6000.0.73f1", 6000}, {"4.27.2", 4}, {" 5.3", 5}, {"", 0}, {"abc", 0}, {"12", 12}};
        for (const Case &one : cases)
        {
            ProcessImage image = Notepad();
            image.engineVersion = one.version;
            CHECK(Detect(image).engineMajor == one.major);
        }
    }

    void ClaimedLineNamesTheBinaryAndTheTrust()
    {
        const ProcessImage image = LastTrainHome();
        const Match match = Detect(image);
        const std::string line = DiagnosticLine(match, image);
        CHECK(Contains(line, "LltUnrealShim.dll"));
        CHECK(Contains(line, "4.27"));
        CHECK(Contains(line, "Train-Win64-Shipping.exe"));
        CHECK(Contains(line, "LastTrainHome"));
        CHECK(line.find('\n') == std::string::npos);
    }

    void DetectIsDeterministic()
    {
        const Match first = Detect(SlimeRancher());
        const Match second = Detect(SlimeRancher());
        CHECK(first.outcome == second.outcome);
        CHECK(first.adapter == second.adapter);
        CHECK(first.claims == second.claims);
        CHECK(first.evidence == second.evidence);
    }

    void EveryOutcomeProducesOneLine()
    {
        std::vector<ProcessImage> images{RogueTrader(), SlimeRancher(), LastTrainHome(), Notepad()};
        ProcessImage ue5 = LastTrainHome();
        // RX-15 closed, so engine major 5 is a claim now. The unproved-version refusal this fixture needs is a major nobody
        // has measured, which is 6.
        ue5.engineVersion = "6.1.0";
        images.push_back(ue5);
        ProcessImage ambiguous = SlimeRancher();
        ambiguous.exeName = "Slime-Win64-Shipping.exe";
        ambiguous.files.push_back("Engine\\");
        images.push_back(ambiguous);
        ProcessImage noVersion = LastTrainHome();
        noVersion.engineVersion.clear();
        images.push_back(noVersion);

        int outcomes = 0;
        for (const ProcessImage &image : images)
        {
            const Match match = Detect(image);
            const std::string line = DiagnosticLine(match, image);
            CHECK(!line.empty());
            CHECK(line.rfind("diag adapter: ", 0) == 0);
            CHECK(Contains(line, image.exeName));
            if (match.outcome == Outcome::Claimed)
            {
                ++outcomes;
            }
        }
        // Three of the seven are claims; the other four are the three refusals, each with its own wording.
        CHECK(outcomes == 3);
    }
} // namespace

int main()
{
    RegistryMatchesTheWireVocabulary();
    RogueTraderIsUnityMono();
    SlimeRancherIsUnityIl2Cpp();
    LastTrainHomeIsUnrealFour();
    UE5IsClaimedNowThatRX15Passed();
    UnrealSixIsRefused();
    UnrealWithNoVersionIsRefused();
    NotepadIsNotAGame();
    TwoFamiliesClaimingIsAmbiguous();
    NamesCompareCaseInsensitively();
    ManagedWithoutTheRuntimeIsNotMono();
    AShippingExeWithoutEngineIsNotUnreal();
    LastSegmentDoesNotMatchAFileName();
    EngineMajorIsReadForEveryShape();
    ClaimedLineNamesTheBinaryAndTheTrust();
    DetectIsDeterministic();
    EveryOutcomeProducesOneLine();

    std::printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
