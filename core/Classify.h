// RX-10: the classification ladder, with no engine, no game and no WinRT in sight.
//
// The shim (per engine) emits every visible text with its panel and widget name. Everything below decides what those
// texts mean. That split is the whole point: this code took six runs to get right inside a Lua mod, and here it is one
// implementation that can be tested against a replayed session instead of by playing a game.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace llt::tap
{
    // One text exactly as the shim read it this tick. The shim classifies nothing; see WIRE.md section 1.
    struct RawText
    {
        std::string panel;  // containing panel identity, engine-native, stable for the session
        std::string widget; // the widget's own name inside that panel
        std::string text;   // verbatim, UTF-8, no trimming

        // RX-12: the wire's `seq`, carried so a hand-labelled transcript can key on event indices. That is what keeps the
        // game's text out of git: the labels are numbers, not strings. Zero means "no seq", which is what the unit tests
        // and any caller that does not care leave it as.
        std::uint64_t seq = 0;
    };

    enum class VerdictKind
    {
        Speaker, // a name plate, standalone
        Line,    // a caption, with the panel's current speaker if one is known
        Text,    // visible text that is not a caption
        DialogueConfirmed // this panel just became a dialogue box; confidence marker, translates nothing
    };

    struct Verdict
    {
        VerdictKind kind = VerdictKind::Text;
        std::string panel;
        std::string widget;  // empty for DialogueConfirmed
        std::string speaker; // filled for Line
        std::string text;
        std::uint64_t seq = 0; // the raw event this verdict came from; 0 for DialogueConfirmed
    };

    // A short, unpunctuated string is a candidate name plate. ASCII punctuation only: a multi-byte ellipsis is not one
    // character to a byte scan, and treating it as a terminator is how the first version dropped real captions.
    [[nodiscard]] bool LooksLikeSpeaker(const std::string &text);

    // Rung 5 (RX-15 M10h): a caption that carries its own speaker, `Name:  line`. On success `speaker` is the prefix and
    // `line` is the rest, trimmed of the spaces after the colon, so a caller can emit a `LINE` with a real speaker without
    // a second widget. Deliberately strict, because the shapes it must refuse are everywhere on a HUD: `FPS : 0` writes a
    // space before its colon, `Date: 01/01/2001` has no letters after one, and `Version 1.0 B1234` a colon only on its
    // second line. Measured on Still Wakes the Deep, 2026-12-08: 33 of 33 real captions had this shape.
    [[nodiscard]] bool LooksLikeInlineCaption(const std::string &text, std::string &speaker, std::string &line);

    // True for the host tool's own debug UI, which is genuinely on screen and genuinely not the game's text.
    [[nodiscard]] bool IsHostDebugWidget(const std::string &widget);

    class Classifier
    {
    public:
        // One call per poll tick. Order within `changed` carries no meaning: a widget cache's order is not screen order,
        // and the speaker plate is routinely visited after the caption it belongs to.
        // Returns verdicts sorted by (panel, widget, kind) so a replay is reproducible.
        std::vector<Verdict> OnTick(const std::vector<RawText> &changed);

        [[nodiscard]] bool IsDialoguePanel(const std::string &panel) const;
        [[nodiscard]] std::string SpeakerOf(const std::string &panel) const;

        void Reset();

    private:
        struct PanelState
        {
            std::string speaker;
            bool dialogue = false;
            // RX-12: the widget that carried the caption when the panel proved itself a dialogue box. UI panels are
            // confirmed by accident more often than a real subtitle panel is -- 95 of 124 `LINE`s on the first Japanese
            // measurement were HUD text -- and the caption widget is the one thing that separates them without a
            // per-game constant. Empty means "no restriction": a confirmation tick with several long items names none.
            std::string captionWidget;

            // RX-15 M10h, rung 5: the last inline caption this panel produced and the widget that produced it. Two
            // differing inline captions from one widget are what confirm the panel, so a label that happens to look like
            // `Name:  line` has to survive two sightings before anything is translated.
            std::string inlineWidget;
            std::string inlineText;
        };

        std::unordered_map<std::string, PanelState> m_panels;
    };
}
