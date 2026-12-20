#include "Classify.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <tuple>

namespace llt::tap
{
    namespace
    {
        constexpr std::size_t kSpeakerMaxBytes = 40;
        constexpr std::size_t kSpeakerMaxWords = 4;
        // A CJK name plate is a few characters, not a few words: `アンナ` is one "word" and three characters, and a
        // caption of thirteen characters is already a sentence. Measured on Last Train Home, 2026-11-20: every caption
        // the Japanese intro produced ended in 。, ？ or …, and every name plate was eight characters or fewer.
        constexpr std::size_t kSpeakerMaxCjkCharacters = 12;

        // Rung 5's floor for the speech after the colon. Six bytes is `no way` -- short enough for a clipped caption,
        // long enough that `FPS : 0` and a bare number cannot reach it.
        constexpr std::size_t kInlineMinBytes = 6;

        // One UTF-8 sequence. A stray continuation byte is returned as itself and never stops the scan: this runs on text
        // the wire promised is UTF-8, and a refusal to read it would turn a bad byte into a lost caption.
        std::uint32_t NextCodepoint(const std::string &text, std::size_t &index)
        {
            const auto first = static_cast<unsigned char>(text[index]);
            if (first < 0x80)
            {
                ++index;
                return first;
            }

            int extra = 0;
            std::uint32_t value = 0;
            if ((first & 0xE0) == 0xC0)
            {
                extra = 1;
                value = first & 0x1Fu;
            }
            else if ((first & 0xF0) == 0xE0)
            {
                extra = 2;
                value = first & 0x0Fu;
            }
            else if ((first & 0xF8) == 0xF0)
            {
                extra = 3;
                value = first & 0x07u;
            }
            else
            {
                ++index;
                return first;
            }

            ++index;
            for (int taken = 0; taken < extra && index < text.size(); ++taken, ++index)
            {
                const auto next = static_cast<unsigned char>(text[index]);
                if ((next & 0xC0) != 0x80)
                {
                    break;
                }
                value = (value << 6) | (next & 0x3Fu);
            }
            return value;
        }

        bool IsCjk(const std::uint32_t codepoint)
        {
            return (codepoint >= 0x3000 && codepoint <= 0x303F) || // CJK punctuation
                   (codepoint >= 0x3040 && codepoint <= 0x30FF) || // kana
                   (codepoint >= 0x4E00 && codepoint <= 0x9FFF) || // Han
                   (codepoint >= 0xAC00 && codepoint <= 0xD7AF) || // Hangul
                   (codepoint >= 0xF900 && codepoint <= 0xFAFF) || // compatibility ideographs
                   (codepoint >= 0xFF00 && codepoint <= 0xFFEF);   // fullwidth forms
        }

        // A caption in these scripts ends with one of these; a name plate does not contain one at all. The old test only
        // looked for `.`, `!` and `?`, which is why `少佐は戦死しました。` was a name plate and `将軍モロゾフ…` was another
        // -- two of the six captions the first Japanese measurement lost (RX-12).
        bool IsCjkTerminator(const std::uint32_t codepoint)
        {
            switch (codepoint)
            {
            case 0x3002: // 。
            case 0x3001: // 、
            case 0xFF01: // ！
            case 0xFF1F: // ？
            case 0xFF1A: // ：
            case 0xFF1B: // ；
            case 0x2026: // …
                return true;
            default:
                return false;
            }
        }
    } // namespace

    bool LooksLikeSpeaker(const std::string &text)
    {
        if (text.empty() || text.size() > kSpeakerMaxBytes)
        {
            return false;
        }

        const char last = text.back();
        if (last == '.' || last == '!' || last == '?')
        {
            return false;
        }

        std::size_t words = 0;
        std::size_t cjk = 0;
        bool inWord = false;
        std::size_t index = 0;
        while (index < text.size())
        {
            const std::uint32_t codepoint = NextCodepoint(text, index);
            if (IsCjkTerminator(codepoint))
            {
                return false;
            }
            if (IsCjk(codepoint))
            {
                ++cjk;
                continue;
            }

            // Newlines count as separators: credit name lists and multi-line captions are laid out with them, and a
            // list of six people on three lines is not a name plate (caught by the RX-10 test on the first run).
            const bool isSpace = codepoint == ' ' || codepoint == '\t' || codepoint == '\n' || codepoint == '\r';
            if (!isSpace && !inWord)
            {
                ++words;
                inWord = true;
            }
            else if (isSpace)
            {
                inWord = false;
            }
        }

        if (cjk > 0)
        {
            return cjk <= kSpeakerMaxCjkCharacters && words <= kSpeakerMaxWords;
        }
        return words <= kSpeakerMaxWords;
    }

    bool LooksLikeInlineCaption(const std::string &text, std::string &speaker, std::string &line)
    {
        speaker.clear();
        line.clear();

        const std::size_t colon = text.find(':');
        if (colon == std::string::npos || colon == 0)
        {
            return false;
        }

        // The colon has to sit on the first line. A caption wraps and may use a colon three lines down; a two-line header
        // with a `Date:` on its second line is not a speaker, and that is exactly the shape the debug information panel
        // has (`Version 1.0 B1234` / `Date: 01/01/2001`).
        for (std::size_t index = 0; index < colon; ++index)
        {
            if (text[index] == '\n' || text[index] == '\r')
            {
                return false;
            }
        }

        const std::string candidate = text.substr(0, colon);

        // `FPS : 0` writes the space before the colon. A name plate does not, and this one character is what keeps a
        // changed counter from looking like a speaker.
        const char last = candidate.back();
        if (last == ' ' || last == '\t')
        {
            return false;
        }

        // A digit in the prefix is a label or a counter, never a name: `Scene 01:`, `Version 1.0:`.
        for (const char character : candidate)
        {
            if (character >= '0' && character <= '9')
            {
                return false;
            }
        }

        // The prefix has to pass the same test a standalone name plate does, so a long sentence with a colon in it stays
        // a caption rather than becoming its own speaker.
        if (!LooksLikeSpeaker(candidate))
        {
            return false;
        }

        std::size_t at = colon + 1;
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t'))
        {
            ++at;
        }
        if (text.size() - at < kInlineMinBytes)
        {
            return false;
        }

        // The rest has to read like speech on its **first line**: at least one letter. A timestamp is what this is for --
        // `Date: 01/01/2001\r\nTime: 00:00:00.0000` has letters on its second line and none on the first, and a caption
        // that wraps merely has to start with words.
        bool hasLetter = false;
        std::size_t index = at;
        while (index < text.size())
        {
            const std::uint32_t codepoint = NextCodepoint(text, index);
            if (codepoint == '\n' || codepoint == '\r')
            {
                break;
            }
            if ((codepoint >= 'A' && codepoint <= 'Z') || (codepoint >= 'a' && codepoint <= 'z') || IsCjk(codepoint))
            {
                hasLetter = true;
                break;
            }
        }
        if (!hasLetter)
        {
            return false;
        }

        speaker = candidate;
        line = text.substr(at);
        return true;
    }

    bool IsHostDebugWidget(const std::string &widget)
    {        // The host tool (UE4SS today, ours later) draws real UMG widgets on screen. They are visible, they have text, and
        // they must never reach a translator.
        static constexpr std::array<const char *, 4> kNames{"Debug", "TxtText", "UObjectName", "FunctionName"};
        for (const char *name : kNames)
        {
            if (widget.find(name) != std::string::npos)
            {
                return true;
            }
        }
        return false;
    }

    std::vector<Verdict> Classifier::OnTick(const std::vector<RawText> &changed)
    {
        std::vector<Verdict> out;

        std::unordered_map<std::string, std::vector<const RawText *>> byPanel;
        for (const auto &entry : changed)
        {
            if (entry.text.empty() || IsHostDebugWidget(entry.widget))
            {
                continue;
            }
            byPanel[entry.panel].push_back(&entry);
        }

        for (const auto &[panel, items] : byPanel)
        {
            std::size_t shortIndex = 0; // 0 = none, otherwise 1-based into items
            std::size_t shortCount = 0;
            std::size_t longCount = 0;
            for (std::size_t i = 0; i < items.size(); ++i)
            {
                if (LooksLikeSpeaker(items[i]->text))
                {
                    ++shortCount;
                    if (shortIndex == 0)
                    {
                        shortIndex = i + 1;
                    }
                }
                else
                {
                    ++longCount;
                }
            }

            // Rung 3: a name plate and a caption, and only those two, changed together in this panel.
            const bool isPair = items.size() == 2 && shortCount == 1 && longCount == 1;

            PanelState &state = m_panels[panel];

            // A plate that repeats the panel's current speaker carries no new information, but some games re-set it with
            // every caption -- measured on Last Train Home, 2026-11-20, where every caption arrived beside the same name.
            // Read as a pair, the panel never confirmed and no caption was ever a `LINE`: that was 51 points of recall.
            // Read as a repeat, the caption under an unchanged speaker is rung 4's own signal.
            const bool repeatsPlate =
                isPair && !state.speaker.empty() && items[shortIndex - 1]->text == state.speaker;
            if (isPair && !repeatsPlate)
            {
                state.speaker = items[shortIndex - 1]->text;
            }

            // Rung 4: a second caption under an unchanged speaker is what makes a panel a dialogue box. A credit row and
            // a save row have the shape of rung 3 but never speak twice, and this is the only thing that separates them.
            const bool onlyCaptions = repeatsPlate ? (longCount == items.size() - 1) : (longCount == items.size());
            if (!state.speaker.empty() && onlyCaptions && !state.dialogue)
            {
                state.dialogue = true;
                // Remember which widget spoke: the one long item of this tick, or nothing when there were several. The
                // line loop below then only lets that widget produce `LINE`s.
                if (longCount == 1)
                {
                    for (const RawText *item : items)
                    {
                        if (!LooksLikeSpeaker(item->text))
                        {
                            state.captionWidget = item->widget;
                            break;
                        }
                    }
                }
                out.push_back(Verdict{VerdictKind::DialogueConfirmed, panel, {}, {}, {}, 0});
            }

            // Rung 5 (RX-15 M10h): a caption that carries its own speaker. Still Wakes the Deep writes `Trots:  ...` into
            // a single TextBlock, so rung 3 has no plate to pair with: 33 real captions, zero `LINE`s, measured 2026-12-08.
            // The panel confirms on the **second differing inline caption from the same widget**, which is rung 4's rule
            // applied to one string instead of two -- a static label never speaks twice, so `Objective: ...` printed once
            // and left alone stays `TEXT`.
            std::string inlineSpeaker;
            const RawText *inlineItem = nullptr;
            std::size_t inlineCount = 0;
            for (const RawText *item : items)
            {
                std::string prefix;
                std::string rest;
                if (!LooksLikeInlineCaption(item->text, prefix, rest))
                {
                    continue;
                }
                ++inlineCount;
                if (inlineItem == nullptr)
                {
                    inlineItem = item;
                    inlineSpeaker = prefix;
                }
            }

            if (!state.dialogue && inlineCount == 1 && inlineItem != nullptr)
            {
                if (state.inlineWidget == inlineItem->widget && state.inlineText != inlineItem->text)
                {
                    state.dialogue = true;
                    state.captionWidget = inlineItem->widget;
                    state.speaker = inlineSpeaker;
                    out.push_back(Verdict{VerdictKind::DialogueConfirmed, panel, {}, {}, {}, 0});
                }
                else
                {
                    state.inlineWidget = inlineItem->widget;
                    state.inlineText = inlineItem->text;
                }
            }

            std::string inlinePrefix;
            std::string inlineRest;
            for (std::size_t i = 0; i < items.size(); ++i)
            {
                const RawText &entry = *items[i];
                const bool captionWidget = state.captionWidget.empty() || entry.widget == state.captionWidget;
                if (isPair && !repeatsPlate && i + 1 == shortIndex)
                {
                    out.push_back(Verdict{VerdictKind::Speaker, panel, entry.widget, {}, entry.text, entry.seq});
                }
                else if (state.dialogue && captionWidget && LooksLikeInlineCaption(entry.text, inlinePrefix, inlineRest))
                {
                    // The speaker arrives with the caption, so it is fresher than the panel's remembered one: a change of
                    // voice needs no second widget and no extra tick.
                    out.push_back(Verdict{VerdictKind::Line, panel, entry.widget, inlinePrefix, inlineRest, entry.seq});
                }
                else if (state.dialogue && !state.speaker.empty() && captionWidget && !LooksLikeSpeaker(entry.text) &&
                         entry.text != state.speaker)
                {
                    out.push_back(Verdict{VerdictKind::Line, panel, entry.widget, state.speaker, entry.text, entry.seq});
                }
                else
                {
                    out.push_back(Verdict{VerdictKind::Text, panel, entry.widget, {}, entry.text, entry.seq});
                }
            }
        }

        // RX-12, the Unity half: some taps report a panel so small that a plate and its caption never share one -- Rogue
        // Trader puts the cue under `CuePlace` and the speaker name under `LeftSide`, and no ancestor rule tested here
        // joined them. When the whole tick is exactly one short and one long text, the pair is unambiguous whatever
        // panels they sit in, so the long text's panel learns the speaker and rung 4 can confirm it on the next caption.
        // Applied after the panel loop, so nothing is confirmed on a single sighting.
        std::size_t kept = 0;
        const RawText *shortItem = nullptr;
        const RawText *longItem = nullptr;
        for (const auto &[panel, items] : byPanel)
        {
            for (const RawText *item : items)
            {
                ++kept;
                if (LooksLikeSpeaker(item->text))
                {
                    shortItem = item;
                }
                else
                {
                    longItem = item;
                }
            }
        }
        if (kept == 2 && shortItem != nullptr && longItem != nullptr && shortItem->panel != longItem->panel)
        {
            m_panels[longItem->panel].speaker = shortItem->text;
        }

        // Deterministic output: the panels live in an unordered_map, and a replay has to be comparable run to run.
        std::sort(out.begin(), out.end(), [](const Verdict &lhs, const Verdict &rhs) {
            return std::tie(lhs.panel, lhs.widget, lhs.kind, lhs.text) <
                   std::tie(rhs.panel, rhs.widget, rhs.kind, rhs.text);
        });
        return out;
    }

    bool Classifier::IsDialoguePanel(const std::string &panel) const
    {
        const auto it = m_panels.find(panel);
        return it != m_panels.end() && it->second.dialogue;
    }

    std::string Classifier::SpeakerOf(const std::string &panel) const
    {
        const auto it = m_panels.find(panel);
        return it == m_panels.end() ? std::string{} : it->second.speaker;
    }

    void Classifier::Reset()
    {
        m_panels.clear();
    }
}
