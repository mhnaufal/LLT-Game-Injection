// RX-14: the registry, the detection rules, and the one line a refusal prints.
//
// Three adapters, one per family the tool has a tap for. Which tap binary each names is a fact read off this branch,
// not a plan: `loader/out/LltTap.Native.dll` + `LltTap.Managed.dll` (RX-5, Mono), `loader/out/LltTap.Il2Cpp.dll`
// (RX-4), `shim-unreal/out/LltUnrealShim.dll` (RX-11). The BepInEx plugin (`tap/`) and the Lua mod (`tap-ue4ss/`) are
// earlier implementations of the same two families and are not named here, because a registry entry is what a driver
// should *use*, and those two are what it has replaced.
//
// ASCII only, like the rest of `core/`: this file is compiled by a bare cl.exe and read in a PowerShell 5.1 console.
#include "TapAdapter.h"

#include <array>
#include <cctype>
#include <string_view>

namespace llt::tap
{
    namespace
    {
        // A name is compared **by segment**, ignoring case: any segment of a path may name the marker. A last-segment
        // rule would miss `Engine\\Binaries\\Win64\\`, and a substring rule would accept `notes\\Managed.txt`; both are
        // in the tests. The probe on the other side may report a top-level folder or a deeper notable path, and the
        // rule should not depend on which.
        [[nodiscard]] bool SameName(const std::string_view left, const std::string_view right) noexcept
        {
            if (left.size() != right.size())
            {
                return false;
            }
            for (std::size_t i = 0; i < left.size(); ++i)
            {
                const auto a = static_cast<unsigned char>(left[i]);
                const auto b = static_cast<unsigned char>(right[i]);
                if (std::tolower(a) != std::tolower(b))
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool HasSegment(const std::vector<std::string> &names, const std::string_view wanted) noexcept
        {
            for (const std::string &name : names)
            {
                std::string_view rest{name};
                while (!rest.empty())
                {
                    const std::size_t cut = rest.find_first_of("\\/");
                    const std::string_view segment = cut == std::string_view::npos ? rest : rest.substr(0, cut);
                    if (!segment.empty() && SameName(segment, wanted))
                    {
                        return true;
                    }
                    if (cut == std::string_view::npos)
                    {
                        break;
                    }
                    rest.remove_prefix(cut + 1);
                }
            }
            return false;
        }

        [[nodiscard]] bool EndsWithNoCase(const std::string_view text, const std::string_view suffix) noexcept
        {
            if (text.size() < suffix.size())
            {
                return false;
            }
            return SameName(text.substr(text.size() - suffix.size()), suffix);
        }

        // The major version the image states, or 0 when it states one we cannot read. `6000.0.73f1` is Unity's own
        // shape, `4.27.2` Unreal's, and neither is parsed beyond its first number on purpose: the only question the
        // gate asks is "is this the layout we proved", and a full version parser would be a second thing to be wrong.
        [[nodiscard]] std::uint32_t TopLevelMajor(const std::string_view version) noexcept
        {
            std::size_t i = 0;
            while (i < version.size() && std::isspace(static_cast<unsigned char>(version[i])))
            {
                ++i;
            }
            std::uint32_t value = 0;
            std::size_t digits = 0;
            while (i < version.size() && std::isdigit(static_cast<unsigned char>(version[i])))
            {
                if (digits < 9)
                {
                    value = value * 10 + static_cast<std::uint32_t>(version[i] - '0');
                }
                ++digits;
                ++i;
            }
            return digits == 0 ? 0 : value;
        }

        [[nodiscard]] bool ShippingLike(const std::string_view exeName) noexcept
        {
            return EndsWithNoCase(exeName, "-Shipping.exe");
        }

        // Unity Mono: the runtime folder is there, the managed assemblies are there, and GameAssembly.dll is not --
        // that last clause is what keeps a Mono game from also claiming the IL2CPP rule when some third-party folder
        // happens to carry the name.
        [[nodiscard]] bool ClaimsUnityMono(const ProcessImage &image) noexcept
        {
            return HasSegment(image.files, "MonoBleedingEdge") && HasSegment(image.files, "Managed") &&
                   !HasSegment(image.modules, "GameAssembly.dll") && !HasSegment(image.files, "GameAssembly.dll");
        }

        [[nodiscard]] bool ClaimsUnityIl2Cpp(const ProcessImage &image) noexcept
        {
            return HasSegment(image.modules, "GameAssembly.dll") || HasSegment(image.files, "GameAssembly.dll");
        }

        // Unreal: the executable is a Shipping build and there is an Engine folder beside it. Both halves, because a
        // `-Shipping.exe` on its own is a common name and an `Engine\` on its own is commoner.
        [[nodiscard]] bool ClaimsUnreal(const ProcessImage &image) noexcept
        {
            return ShippingLike(image.exeName) && HasSegment(image.files, "Engine");
        }

        constexpr AdapterSpec kUnityMono{
            "unity.mono",
            "loader/out/LltTap.Native.dll",
            "llt-inject.exe <pid> <dll>, which starts LltTap.Managed.dll inside the game's own Mono",
            "Unity Mono, verified on Rogue Trader 6000.0.64 (RX-2, RX-5)",
            "MonoBleedingEdge\\ + Managed\\, and no GameAssembly.dll",
            0, // the setters it hooks exist in every Unity, so the version is not part of the claim
            0,
        };

        constexpr AdapterSpec kUnityIl2Cpp{
            "unity.il2cpp",
            "loader/out/LltTap.Il2Cpp.dll",
            "llt-inject.exe <pid> <dll>, native setters, no managed runtime",
            "Unity IL2CPP, verified on Slime Rancher 2 (Unity 6.0.73, RX-4); its dialogue scene is uncaptured",
            "GameAssembly.dll",
            0, // the setter hooks are resolved per build at attach time, not by version
            0,
        };

        constexpr AdapterSpec kUnreal{
            "unreal",
            "shim-unreal/out/LltUnrealShim.dll",
            "shim-unreal/inject.ps1, which waits for the process and injects our own shim",
            // RX-15 closed 2026-12-08: 4.27 Shipping on Last Train Home and 5.4 Shipping on Still Wakes the Deep. The
            // adapter's gate is only "this family has a proved layout for this major"; the shim then identifies the build
            // by **structure** and refuses one it cannot prove, which is why accepting 5 here is not a guess -- the
            // refusal still happens, one layer in, with the numbers it read.
            "Unreal 4.27 and 5.4 Shipping, each proved on one title (RX-11, RX-15); the shim refuses a build it cannot match",
            "a *-Shipping.exe with an Engine\\ folder",
            4, // first proved major
            5, // last proved major
        };

        const std::array<AdapterSpec, 3> kAdapters{kUnityMono, kUnityIl2Cpp, kUnreal};

        [[nodiscard]] const AdapterSpec *SpecById(const std::string_view id) noexcept
        {
            for (const AdapterSpec &spec : kAdapters)
            {
                if (id == spec.id)
                {
                    return &spec;
                }
            }
            return nullptr;
        }

        [[nodiscard]] std::string YesNo(const bool value, const std::string_view detail = {})
        {
            std::string text = value ? "yes" : "no";
            if (value && !detail.empty())
            {
                text += " (";
                text += detail;
                text += ")";
            }
            return text;
        }

        // Every marker, in one fixed order, whether or not it decided anything. A refusal that only says "no" leaves
        // the reader guessing which of four things to check.
        void BuildEvidence(const ProcessImage &image, Match &match)
        {
            const bool monoRuntime = HasSegment(image.files, "MonoBleedingEdge");
            const bool monoAssemblies = HasSegment(image.files, "Managed");
            const bool gameAssembly = HasSegment(image.modules, "GameAssembly.dll") || HasSegment(image.files, "GameAssembly.dll");
            const bool engineFolder = HasSegment(image.files, "Engine");

            match.evidence.push_back("exe " + image.exeName);
            match.evidence.push_back("MonoBleedingEdge\\: " + YesNo(monoRuntime));
            match.evidence.push_back("Managed\\: " + YesNo(monoAssemblies));
            match.evidence.push_back("GameAssembly.dll: " + YesNo(gameAssembly));
            match.evidence.push_back("-Shipping.exe: " + YesNo(ShippingLike(image.exeName)));
            match.evidence.push_back("Engine\\: " + YesNo(engineFolder));

            if (image.engineVersion.empty())
            {
                match.evidence.push_back("engine version: not stated");
            }
            else
            {
                match.evidence.push_back("engine version: " + image.engineVersion + " (major " +
                                         std::to_string(match.engineMajor) + ")");
            }
        }

        [[nodiscard]] std::string Joined(const std::vector<std::string> &claims)
        {
            std::string text;
            for (const std::string &claim : claims)
            {
                if (!text.empty())
                {
                    text += " and ";
                }
                text += claim;
            }
            return text;
        }

        [[nodiscard]] std::string Saw(const Match &match)
        {
            std::string text = "; saw: ";
            for (std::size_t i = 0; i < match.evidence.size(); ++i)
            {
                if (i > 0)
                {
                    text += ", ";
                }
                text += match.evidence[i];
            }
            return text;
        }

        [[nodiscard]] std::string LookedFor()
        {
            std::string text;
            for (const AdapterSpec &spec : kAdapters)
            {
                if (!text.empty())
                {
                    text += ", ";
                }
                text += spec.id;
                text += " (";
                text += spec.needs;
                text += ")";
            }
            return text;
        }
    } // namespace

    std::span<const AdapterSpec> Adapters()
    {
        return kAdapters;
    }

    Match Detect(const ProcessImage &image)
    {
        Match match;
        match.engineMajor = TopLevelMajor(image.engineVersion);

        if (ClaimsUnityMono(image))
        {
            match.claims.push_back(kUnityMono.id);
        }
        if (ClaimsUnityIl2Cpp(image))
        {
            match.claims.push_back(kUnityIl2Cpp.id);
        }
        if (ClaimsUnreal(image))
        {
            match.claims.push_back(kUnreal.id);
        }

        BuildEvidence(image, match);

        if (match.claims.size() > 1)
        {
            match.outcome = Outcome::Ambiguous;
            return match;
        }
        if (match.claims.empty())
        {
            match.outcome = Outcome::NoClaim;
            return match;
        }

        const AdapterSpec *spec = SpecById(match.claims[0]);
        if (spec == nullptr)
        {
            // Unreachable while `claims` is built from the registry above, and cheaper to state than to assume.
            match.outcome = Outcome::NoClaim;
            return match;
        }

        if (spec->knownMajor != 0)
        {
            // RX-15's rule, applied to every family rather than only Unreal: a version the adapter has not been proved
            // on is a refusal with the number it read. A layout that is not known is never guessed, and "it is
            // probably the same" is exactly the guess that reads a widget vtable as a string.
            if (match.engineMajor == 0)
            {
                match.outcome = Outcome::UnknownVersion;
                return match;
            }
            if (match.engineMajor != 0 && (match.engineMajor < spec->knownMajor || match.engineMajor > spec->knownMajorLast))
            {
                match.outcome = Outcome::UnsupportedVersion;
                return match;
            }
        }

        match.outcome = Outcome::Claimed;
        match.adapter = spec;
        return match;
    }

    std::string DiagnosticLine(const Match &match, const ProcessImage &image)
    {
        const std::string exe = image.exeName.empty() ? "<no exe name>" : image.exeName;

        switch (match.outcome)
        {
        case Outcome::Claimed:
        {
            std::string line = "diag adapter: ";
            line += match.adapter->id;
            line += " claims ";
            line += exe;
            if (!image.installDir.empty())
            {
                line += " in ";
                line += image.installDir;
            }
            line += "; attach ";
            line += match.adapter->tapBinary;
            line += " (";
            line += match.adapter->attachment;
            line += "); trusts ";
            line += match.adapter->trusts;
            line += Saw(match);
            return line;
        }
        case Outcome::NoClaim:
        {
            std::string line = "diag adapter: no adapter claims ";
            line += exe;
            line += "; looked for ";
            line += LookedFor();
            line += Saw(match);
            return line;
        }
        case Outcome::Ambiguous:
        {
            std::string line = "diag adapter: ";
            line += exe;
            line += " is claimed by ";
            line += Joined(match.claims);
            line += "; refusing, because attaching for the wrong engine reads structures that are not there";
            line += Saw(match);
            return line;
        }
        case Outcome::UnknownVersion:
        {
            const AdapterSpec *spec = SpecById(match.claims[0]);
            std::string line = "diag adapter: ";
            line += exe;
            line += " looks like ";
            line += match.claims[0];
            line += ", but the image states no engine version and that adapter is proved on ";
            line += spec != nullptr ? spec->trusts : "the builds it names";
            line += "; refusing rather than assuming";
            line += Saw(match);
            return line;
        }
        case Outcome::UnsupportedVersion:
        {
            const AdapterSpec *spec = SpecById(match.claims[0]);
            std::string line = "diag adapter: ";
            line += exe;
            line += " looks like ";
            line += match.claims[0];
            line += ", but its engine major is ";
            line += std::to_string(match.engineMajor);
            line += " and that adapter is proved on ";
            line += spec != nullptr ? spec->trusts : "the builds it names";
            line += "; refusing, because an unproved layout is a guess";
            line += Saw(match);
            return line;
        }
        }
        return "diag adapter: unrecognised outcome";
    }
} // namespace llt::tap
