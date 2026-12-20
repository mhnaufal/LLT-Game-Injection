// RX-11 M8: replay a captured wire file through the RX-10 classifier.
//
// The shim writes WIRE.md section 1 and nothing else. This program is the other half of that contract: it groups the raw
// events back into ticks, feeds them to the same Classifier the Lua tap was validated against, and prints the verdicts in
// the tap's own log shape so two sessions can be compared line by line instead of by impression.
//
//   wirereplay.exe "%USERPROFILE%\Documents\llt-unreal-shim.jsonl"
//
// Deliberately a separate program from the shim: the shim must stay free of classification (WIRE.md section 1), and this
// way the classification can be re-run over yesterday's capture without a game.

#include "Classify.h"
#include "WireJson.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace
{
    using llt::tap::wire::Field;

    const char *KindName(llt::tap::VerdictKind kind)
    {
        switch (kind)
        {
        case llt::tap::VerdictKind::Speaker: return "SPEAKER";
        case llt::tap::VerdictKind::Line: return "LINE";
        case llt::tap::VerdictKind::DialogueConfirmed: return "DIALOGUE";
        case llt::tap::VerdictKind::Text: break;
        }
        return "TEXT";
    }
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: wirereplay.exe <capture.jsonl>\n");
        return 2;
    }

    std::ifstream capture(argv[1], std::ios::binary);
    if (!capture)
    {
        std::fprintf(stderr, "cannot open %s\n", argv[1]);
        return 2;
    }

    // Events arrive grouped by tick already, because the shim emits a whole scan at once; grouping explicitly anyway means
    // a future shim that interleaves two panels still gets one tick per observation.
    std::map<unsigned long, std::vector<llt::tap::RawText>> ticks;

    std::string line;
    std::size_t readLines = 0;
    std::size_t rawEvents = 0;
    std::size_t ignored = 0;
    while (std::getline(capture, line))
    {
        ++readLines;
        if (line.empty()) continue;

        std::string kind;
        if (!Field(line, "kind", kind)) { ++ignored; continue; }
        // WIRE.md: anything that is not "raw" is ignored, not guessed at.
        if (kind != "raw") { ++ignored; continue; }

        std::string tickText, panel, widget, text, seqText;
        if (!Field(line, "tick", tickText, true) || !Field(line, "panel", panel) || !Field(line, "widget", widget) ||
            !Field(line, "text", text) || text.empty())
        {
            ++ignored;
            continue;
        }

        // RX-12: the seq is what a hand-labelled transcript keys on, so it travels with the event.
        std::uint64_t seq = 0;
        if (Field(line, "seq", seqText, true))
        {
            seq = std::strtoull(seqText.c_str(), nullptr, 10);
        }

        ticks[std::strtoul(tickText.c_str(), nullptr, 10)].push_back({panel, widget, text, seq});
        ++rawEvents;
    }

    llt::tap::Classifier classifier;
    std::size_t lines = 0;
    for (const auto &[tick, changed] : ticks)
    {
        for (const auto &verdict : classifier.OnTick(changed))
        {
            if (verdict.kind == llt::tap::VerdictKind::Line) ++lines;
            std::printf("%s #%llu %s/%s %s\n",
                        KindName(verdict.kind),
                        static_cast<unsigned long long>(verdict.seq),
                        verdict.panel.empty() ? "-" : verdict.panel.c_str(),
                        verdict.widget.empty() ? "-" : verdict.widget.c_str(),
                        verdict.text.c_str());
        }
    }

    std::fprintf(stderr,
                 "replayed %zu line(s): %zu raw event(s) in %zu tick(s), %zu ignored, %zu LINE verdict(s)\n",
                 readLines,
                 rawEvents,
                 ticks.size(),
                 ignored,
                 lines);
    return 0;
}
