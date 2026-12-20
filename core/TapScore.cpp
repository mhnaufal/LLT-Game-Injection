// RX-12: score the classifier against a hand-labelled transcript.
//
// The gate this exists for is PLAN.md Â§6's: "> 95% of dialogue lines kept, < 2% of non-dialogue lines kept" on Last Train
// Home. Three numbers come out of one capture and one labels file:
//
//   precision  of the LINE verdicts the ladder produced, how many are captions a human labelled as such
//   recall     of the captions a human labelled, how many the ladder produced as LINE
//   leakage    how many verdicts were produced for events a human did NOT label (the 2% in the gate)
//   pairing    of the LINE verdicts, how many carry a speaker
//
//   tapscore.exe <capture.jsonl> <labels.txt> [-v]
//
// **Labels are event indices, never text.** PLAN.md's Verify line says the game's text stays out of git, and a labels file
// keyed on strings would put it back. The format is one directive per line:
//
//   line 42        event seq 42 is a caption (this is what recall is measured against)
//   speaker 41     event seq 41 is a name plate
//   # comment      ignored
//
// Everything not labelled is "not dialogue" by construction, which is also how the leakage number is defined.
#include "Classify.h"
#include "WireJson.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
    using llt::tap::wire::Field;

    double Percent(const std::size_t part, const std::size_t whole)
    {
        return whole == 0 ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(whole);
    }

    bool LoadLabels(const char *path, std::set<std::uint64_t> &captions, std::set<std::uint64_t> &speakers,
        std::size_t &badLines)
    {
        std::ifstream labels(path);
        if (!labels) return false;

        std::string line;
        while (std::getline(labels, line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.erase(line.begin());
            if (line.empty() || line[0] == '#') continue;

            const auto space = line.find_first_of(" \t");
            if (space == std::string::npos)
            {
                ++badLines;
                continue;
            }

            const std::string what = line.substr(0, space);
            const std::uint64_t seq = std::strtoull(line.c_str() + space + 1, nullptr, 10);
            if (seq == 0)
            {
                ++badLines;
                continue;
            }

            if (what == "line") captions.insert(seq);
            else if (what == "speaker") speakers.insert(seq);
            else ++badLines;
        }
        return true;
    }
}

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: tapscore.exe <capture.jsonl> <labels.txt> [-v]\n");
        return 2;
    }
    const bool verbose = argc > 3 && std::strcmp(argv[3], "-v") == 0;

    std::set<std::uint64_t> captions;
    std::set<std::uint64_t> speakers;
    std::size_t badLabels = 0;
    if (!LoadLabels(argv[2], captions, speakers, badLabels))
    {
        std::fprintf(stderr, "cannot open %s\n", argv[2]);
        return 2;
    }

    std::ifstream capture(argv[1], std::ios::binary);
    if (!capture)
    {
        std::fprintf(stderr, "cannot open %s\n", argv[1]);
        return 2;
    }

    std::map<unsigned long, std::vector<llt::tap::RawText>> ticks;
    std::string line;
    std::size_t rawEvents = 0;
    std::size_t ignored = 0;
    while (std::getline(capture, line))
    {
        if (line.empty()) continue;

        std::string kind;
        if (!Field(line, "kind", kind) || kind != "raw") { ++ignored; continue; }

        std::string tickText, panel, widget, text, seqText;
        if (!Field(line, "tick", tickText, true) || !Field(line, "panel", panel) || !Field(line, "widget", widget) ||
            !Field(line, "text", text) || text.empty())
        {
            ++ignored;
            continue;
        }

        std::uint64_t seq = 0;
        if (Field(line, "seq", seqText, true)) seq = std::strtoull(seqText.c_str(), nullptr, 10);

        ticks[std::strtoul(tickText.c_str(), nullptr, 10)].push_back({panel, widget, text, seq});
        ++rawEvents;
    }

    llt::tap::Classifier classifier;
    std::size_t lineVerdicts = 0;
    std::size_t lineTruePositives = 0;
    std::size_t lineWithoutSpeaker = 0;
    std::size_t speakerVerdicts = 0;
    std::size_t speakerTruePositives = 0;
    std::size_t leaked = 0;         // verdicts produced for events nobody labelled
    std::size_t unlabelledEvents = 0;
    std::set<std::uint64_t> recalled;

    for (const auto &[tick, changed] : ticks)
    {
        for (const auto &verdict : classifier.OnTick(changed))
        {
            switch (verdict.kind)
            {
            case llt::tap::VerdictKind::Line:
                ++lineVerdicts;
                if (verdict.speaker.empty()) ++lineWithoutSpeaker;
                if (captions.count(verdict.seq) != 0)
                {
                    ++lineTruePositives;
                    recalled.insert(verdict.seq);
                }
                else
                {
                    ++leaked;
                    if (verbose) std::printf("LEAK  LINE   #%llu %s/%s\n", static_cast<unsigned long long>(verdict.seq),
                                             verdict.panel.c_str(), verdict.widget.c_str());
                }
                break;
            case llt::tap::VerdictKind::Speaker:
                ++speakerVerdicts;
                if (speakers.count(verdict.seq) != 0) ++speakerTruePositives;
                else
                {
                    ++leaked;
                    if (verbose) std::printf("LEAK  SPEAK  #%llu %s/%s\n", static_cast<unsigned long long>(verdict.seq),
                                             verdict.panel.c_str(), verdict.widget.c_str());
                }
                break;
            case llt::tap::VerdictKind::DialogueConfirmed:
            case llt::tap::VerdictKind::Text:
                break;
            }
        }
    }

    for (const auto &[tick, changed] : ticks)
    {
        for (const auto &event : changed)
        {
            if (captions.count(event.seq) == 0 && speakers.count(event.seq) == 0) ++unlabelledEvents;
        }
    }

    if (verbose)
    {
        for (const auto seq : captions)
        {
            if (recalled.count(seq) == 0) std::printf("MISS  caption #%llu was not produced as a LINE\n",
                                                      static_cast<unsigned long long>(seq));
        }
        for (const auto seq : speakers)
        {
            std::printf("label speaker #%llu\n", static_cast<unsigned long long>(seq));
        }
    }

    const std::size_t kept = recalled.size();
    std::printf("\n");
    std::printf("capture            %zu raw event(s) in %zu tick(s), %zu ignored\n", rawEvents, ticks.size(), ignored);
    std::printf("labels             %zu caption(s), %zu name plate(s), %zu unusable line(s)\n", captions.size(),
                speakers.size(), badLabels);
    std::printf("\n");
    std::printf("recall             %zu of %zu caption(s) kept          %.1f %%\n", kept, captions.size(),
                Percent(kept, captions.size()));
    std::printf("precision          %zu of %zu LINE verdict(s) correct   %.1f %%\n", lineTruePositives, lineVerdicts,
                Percent(lineTruePositives, lineVerdicts));
    std::printf("leakage            %zu verdict(s) for %zu unlabelled    %.1f %%\n", leaked, unlabelledEvents,
                Percent(leaked, unlabelledEvents));
    std::printf("pairing            %zu of %zu LINE(s) carry a speaker   %.1f %%\n", lineVerdicts - lineWithoutSpeaker,
                lineVerdicts, Percent(lineVerdicts - lineWithoutSpeaker, lineVerdicts));
    std::printf("\n");
    std::printf("gate (PLAN.md S6): recall > 95 %%, leakage < 2 %%.  %s\n",
                (Percent(kept, captions.size()) > 95.0 && Percent(leaked, unlabelledEvents) < 2.0) ? "PASSES"
                                                                                                  : "does not pass");
    return 0;
}
