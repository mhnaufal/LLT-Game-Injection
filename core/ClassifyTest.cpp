// RX-10 tests: every fixture below is a shape measured on Last Train Home in one of the six recorded runs. The text is
// synthetic on purpose — the shapes are what matter and the game's dialogue is not ours to commit.
//
// No framework: this has to build with a bare cl.exe and no package manager (D-20 keeps dependencies out, and a research
// tool that needs vcpkg to say "PASS" will not get run).
#include "Classify.h"

#include <cstdio>
#include <string>
#include <vector>

using llt::tap::Classifier;
using llt::tap::RawText;
using llt::tap::Verdict;
using llt::tap::VerdictKind;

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

    std::size_t CountKind(const std::vector<Verdict> &verdicts, const VerdictKind kind)
    {
        std::size_t count = 0;
        for (const Verdict &verdict : verdicts)
        {
            if (verdict.kind == kind)
            {
                ++count;
            }
        }
        return count;
    }

    const Verdict *FirstOfKind(const std::vector<Verdict> &verdicts, const VerdictKind kind)
    {
        for (const Verdict &verdict : verdicts)
        {
            if (verdict.kind == kind)
            {
                return &verdict;
            }
        }
        return nullptr;
    }

    // A dialogue box from the real session: LabelBox holds the name plate and the caption as siblings.
    const RawText kSpeaker{"LabelBox", "SpeakerNameLabel", "Captain Langer"};
    RawText Caption(const std::string &text)
    {
        return RawText{"LabelBox", "SubtitleLabel", text};
    }

    // --- rung 3 negatives: shapes that look like a pair and are not a dialogue box ------------------------------------

    void LoneShortValueIsNotASpeaker()
    {
        Classifier classifier;
        const auto verdicts = classifier.OnTick({RawText{"HorizontalBox_1", "SaveDistance", "39 km"}});

        CHECK(CountKind(verdicts, VerdictKind::Text) == 1);
        CHECK(CountKind(verdicts, VerdictKind::Speaker) == 0);
        CHECK(CountKind(verdicts, VerdictKind::Line) == 0);
        CHECK(!classifier.IsDialoguePanel("HorizontalBox_1"));
    }

    void WideOptionsPanelLearnsNothing()
    {
        Classifier classifier;
        std::vector<RawText> tick;
        tick.push_back(RawText{"VerticalBox_0", "OptionNameLabel", "Option Name"});
        for (int i = 0; i < 150; ++i)
        {
            tick.push_back(RawText{"VerticalBox_0", "Label", "Some setting label number " + std::to_string(i)});
        }

        const auto verdicts = classifier.OnTick(tick);

        CHECK(CountKind(verdicts, VerdictKind::Line) == 0);
        CHECK(CountKind(verdicts, VerdictKind::Speaker) == 0);
        CHECK(CountKind(verdicts, VerdictKind::Text) == 151);
        CHECK(!classifier.IsDialoguePanel("VerticalBox_0"));
    }

    // A credits row is short role + long name list: the same shape as a name plate + caption, and it must not become one.
    void CreditRowIsNotDialogue()
    {
        Classifier classifier;
        const auto verdicts = classifier.OnTick({RawText{"Title_Lionbridge_3", "Label_3", "Test Associates"},
                                                 RawText{"Title_Lionbridge_3", "Name_3", "First Person\nSecond Person\nThird Person"}});

        CHECK(CountKind(verdicts, VerdictKind::Speaker) == 1);
        CHECK(CountKind(verdicts, VerdictKind::Text) == 1);
        CHECK(CountKind(verdicts, VerdictKind::Line) == 0);
        CHECK(!classifier.IsDialoguePanel("Title_Lionbridge_3"));
    }

    void SaveRowIsNotDialogue()
    {
        Classifier classifier;
        const auto verdicts = classifier.OnTick(
            {RawText{"VerticalBox_2", "AshTextBlock_1", "Save date:"}, RawText{"VerticalBox_2", "SaveDateTime", "Nov 6, 2026, 7:40:17 AM"}});

        CHECK(CountKind(verdicts, VerdictKind::Line) == 0);
        CHECK(!classifier.IsDialoguePanel("VerticalBox_2"));
    }

    // --- rung 4: promotion, the only thing that separates a dialogue box from a one-shot label/value row -----------------

    void DialoguePairThenSecondCaptionPromotes()
    {
        Classifier classifier;

        // Tick 1: the name plate and the first caption arrive together, and the tap does not yet know this is dialogue.
        const auto first = classifier.OnTick({kSpeaker, Caption("The first caption, long enough to not be a name.")});
        CHECK(CountKind(first, VerdictKind::Speaker) == 1);
        CHECK(CountKind(first, VerdictKind::Text) == 1);
        CHECK(CountKind(first, VerdictKind::Line) == 0);

        // Tick 2: a caption changes while the name plate holds still. Now it is known.
        const auto second = classifier.OnTick({Caption("The second caption, also long enough.")});
        CHECK(CountKind(second, VerdictKind::DialogueConfirmed) == 1);
        CHECK(CountKind(second, VerdictKind::Line) == 1);
        const Verdict *line = FirstOfKind(second, VerdictKind::Line);
        CHECK(line != nullptr && line->speaker == "Captain Langer");
        CHECK(line != nullptr && line->text == "The second caption, also long enough.");

        // Tick 3: from here on every caption is a line.
        const auto third = classifier.OnTick({Caption("The third caption, long enough too.")});
        CHECK(CountKind(third, VerdictKind::Line) == 1);
        CHECK(CountKind(third, VerdictKind::DialogueConfirmed) == 0);
        CHECK(classifier.IsDialoguePanel("LabelBox"));
        CHECK(classifier.SpeakerOf("LabelBox") == "Captain Langer");
    }

    // The cache order is not screen order. Measured: the caption was visited before the name plate that owns it.
    void PairOrderWithinTickDoesNotMatter()
    {
        Classifier classifier;
        const auto verdicts = classifier.OnTick({Caption("A caption that arrives before its name plate."), kSpeaker});

        CHECK(CountKind(verdicts, VerdictKind::Speaker) == 1);
        CHECK(CountKind(verdicts, VerdictKind::Text) == 1);
        CHECK(CountKind(verdicts, VerdictKind::Line) == 0);
    }

    void SpeakerChangeMidDialogueIsALine()
    {
        Classifier classifier;
        classifier.OnTick({kSpeaker, Caption("First speaker, first caption, long enough.")});
        classifier.OnTick({Caption("First speaker, second caption, long enough.")});
        CHECK(classifier.IsDialoguePanel("LabelBox"));

        const auto verdicts = classifier.OnTick({RawText{"LabelBox", "SpeakerNameLabel", "Corporal Someone"},
                                                 Caption("A different speaker now, caption long enough.")});

        const Verdict *line = FirstOfKind(verdicts, VerdictKind::Line);
        CHECK(line != nullptr && line->speaker == "Corporal Someone");
        CHECK(classifier.SpeakerOf("LabelBox") == "Corporal Someone");
    }

    // --- shim hygiene that the core still enforces, because a shim is someone else's code ---------------------------------

    void HostDebugWidgetsAreDropped()
    {
        Classifier classifier;
        const auto verdicts = classifier.OnTick({RawText{"CanvasPanel_6", "TxtText", "Retro Debug"},
                                                 RawText{"VerticalBox", "UObjectName", "UObjectName"},
                                                 RawText{"VerticalBox", "FunctionName", "FunctionName"}});

        CHECK(verdicts.empty());
    }

    void EmptyTextIsNotAnEvent()
    {
        Classifier classifier;
        CHECK(classifier.OnTick({RawText{"LabelBox", "SubtitleLabel", ""}}).empty());
    }

    void TextIsNotNormalised()
    {
        Classifier classifier;
        const auto verdicts = classifier.OnTick({RawText{"HorizontalBox_1", "SaveDistance", "  39 km  "}});
        const Verdict *text = FirstOfKind(verdicts, VerdictKind::Text);
        CHECK(text != nullptr && text->text == "  39 km  ");
    }

    // --- known limitation, asserted so that fixing it is a deliberate act ------------------------------------------------

    void ShortCaptionEndingInMultibyteEllipsisIsNowRead()
    {
        // Was asserted as a misread for three weeks: LooksLikeSpeaker only tested ASCII terminators, and a UTF-8 ellipsis is
        // three bytes, so `Yes it is…` was a name plate. RX-12 measured what that cost on Japanese -- two of six captions
        // lost -- and the scan now decodes the codepoint instead of the byte.
        CHECK(!llt::tap::LooksLikeSpeaker("Yes it is\xE2\x80\xA6"));
        CHECK(!llt::tap::LooksLikeSpeaker("The Great War is over, and we want to go home"));
    }

    // --- RX-12: the script-aware name test -------------------------------------------------------------------------------

    void CjkNamePlateIsShortAndUnpunctuated()
    {
        // アンナ (three characters) is a name plate; the captions below are the six shapes the Japanese intro produced.
        CHECK(llt::tap::LooksLikeSpeaker("\u30A2\u30F3\u30CA"));
        CHECK(llt::tap::LooksLikeSpeaker("\u5C11\u4F50"));                                     // 少佐 (two characters)
        CHECK(!llt::tap::LooksLikeSpeaker("\u307E\u3060\u5F85\u3063\u3066\u3044\u308B\u2026")); // ends … (ellipsis)
        CHECK(!llt::tap::LooksLikeSpeaker("\u3053\u306E\u5358\u8A9E\u306F\u9577\u3044\u3002")); // ends 。
        CHECK(!llt::tap::LooksLikeSpeaker("\u306A\u305C\u305D\u3046\u601D\u3046\uFF1F"));       // ends ？
        CHECK(!llt::tap::LooksLikeSpeaker("\u3042\u306E\u7537\u306E\u305B\u3044\u3067\u3001\u308F\u305F\u3057\u305F\u3061\u306F\u8D70\u308B\u3002")); // 17 characters, comma, 。
        // Thirteen CJK characters with no terminator is still a sentence, not a name.
        CHECK(!llt::tap::LooksLikeSpeaker("\u3042\u3044\u3046\u3048\u304A\u304B\u304D\u304F\u3051\u3053\u3055\u3057\u3059\u305B"));
        // The Latin branch is unchanged: a name is a few words, a sentence ends with . ! ?
        CHECK(llt::tap::LooksLikeSpeaker("Captain Langer"));
        CHECK(!llt::tap::LooksLikeSpeaker("The train leaves at dawn."));
        CHECK(!llt::tap::LooksLikeSpeaker("One two three four five"));
    }

    // Precision: a confirmed panel must not turn every other widget in it into a caption. 95 of 124 `LINE`s were HUD text
    // before this rule; the caption widget is remembered when the panel proves itself.
    void OnlyTheCaptionWidgetSpeaks()
    {
        Classifier classifier;
        (void)classifier.OnTick({kSpeaker, Caption("First caption, long enough to not be a name.")});
        const auto confirm = classifier.OnTick({Caption("Second caption, long enough too.")});
        CHECK(CountKind(confirm, VerdictKind::Line) == 1);

        const auto mixed = classifier.OnTick({RawText{"LabelBox", "AshTextBlock_42", "A HUD sentence that is long."}});
        CHECK(CountKind(mixed, VerdictKind::Line) == 0);
        CHECK(CountKind(mixed, VerdictKind::Text) == 1);

        // The caption widget itself still speaks.
        const auto again = classifier.OnTick({Caption("Third caption, long enough as well.")});
        CHECK(CountKind(again, VerdictKind::Line) == 1);
    }

    // The Unity shape: the cue and the plate never share a panel, but a tick that changes exactly one short and one long
    // text is still an unambiguous pair. Measured on Rogue Trader, 2026-11-20: recall 0 % -> 53.6 %, precision 93.8 %.
    void CrossPanelPairLearnsTheSpeaker()
    {
        Classifier classifier;
        const RawText cue{".../CuePlace", "SurfaceDialogCueView", "A narration line, long enough to be a sentence."};
        const RawText plate{".../LeftSide", "SpeakerName", "Anna"};

        const auto first = classifier.OnTick({cue, plate});
        CHECK(CountKind(first, VerdictKind::Line) == 0);
        CHECK(classifier.SpeakerOf(".../CuePlace") == "Anna");

        const auto second =
            classifier.OnTick({RawText{".../CuePlace", "SurfaceDialogCueView", "The next narration line, also long."}});
        const Verdict *line = FirstOfKind(second, VerdictKind::Line);
        CHECK(line != nullptr && line->speaker == "Anna");
        CHECK(line != nullptr && line->text == "The next narration line, also long.");
    }

    // Two long texts in different panels are not a pair: nothing is learned from them.
    void TwoLongTextsAcrossPanelsLearnNothing()
    {
        Classifier classifier;
        (void)classifier.OnTick({RawText{"PanelA", "Label", "A long line of description text here."},
                                 RawText{"PanelB", "Label", "Another long line of description text."}});
        CHECK(classifier.SpeakerOf("PanelA").empty());
        CHECK(classifier.SpeakerOf("PanelB").empty());
    }

    // The other half of the RX-12 defect: a plate re-set beside every caption must not swallow the caption.
    void RepeatedPlateDoesNotSwallowTheCaption()
    {
        Classifier classifier;

        const auto first = classifier.OnTick({kSpeaker, Caption("The first caption, long enough to not be a name.")});
        CHECK(CountKind(first, VerdictKind::Speaker) == 1);
        CHECK(CountKind(first, VerdictKind::Line) == 0);

        // Tick 2 arrives with the same name plate again, which is what Last Train Home does for every caption.
        const auto second = classifier.OnTick({kSpeaker, Caption("The second caption, also long enough.")});
        CHECK(CountKind(second, VerdictKind::DialogueConfirmed) == 1);
        const Verdict *line = FirstOfKind(second, VerdictKind::Line);
        CHECK(line != nullptr && line->text == "The second caption, also long enough.");
        CHECK(line != nullptr && line->speaker == "Captain Langer");
        CHECK(CountKind(second, VerdictKind::Speaker) == 0); // a repeat is not a new plate
        CHECK(classifier.IsDialoguePanel("LabelBox"));

        // Tick 3, the same way: every later caption under that plate is a line.
        const auto third = classifier.OnTick({kSpeaker, Caption("The third caption, long enough too.")});
        CHECK(CountKind(third, VerdictKind::Line) == 1);
        CHECK(CountKind(third, VerdictKind::DialogueConfirmed) == 0);
    }

    // RX-15 M10h, the shape Still Wakes the Deep writes: speaker and line in one widget, `Trots:  ...`. Measured on the
    // 2026-12-08 capture, where 33 real captions produced 0 `LINE`s because no plate ever shared the caption's panel.
    void InlineCaptionNeedsTwoSightings()
    {
        Classifier classifier;
        const std::string panel = "Border_Text";
        const std::string widget = "DialogueText";

        const auto first = classifier.OnTick({RawText{panel, widget, "Trots:  Look. There's no escaping this."}});
        CHECK(CountKind(first, VerdictKind::Line) == 0); // one sighting is not proof
        CHECK(CountKind(first, VerdictKind::DialogueConfirmed) == 0);
        CHECK(!classifier.IsDialoguePanel(panel));

        const auto second =
            classifier.OnTick({RawText{panel, widget, "Trots:  because they want the oil."}});
        CHECK(CountKind(second, VerdictKind::DialogueConfirmed) == 1);
        const Verdict *line = FirstOfKind(second, VerdictKind::Line);
        CHECK(line != nullptr && line->speaker == "Trots");
        CHECK(line != nullptr && line->text == "because they want the oil.");
        CHECK(CountKind(second, VerdictKind::Text) == 0);
        CHECK(classifier.IsDialoguePanel(panel));
    }

    // The same widget, the same rule, a different voice: no plate, no extra tick.
    void InlineCaptionSpeakerChangesWithTheLine()
    {
        Classifier classifier;
        const std::string panel = "Border_Text";
        const std::string widget = "DialogueText";
        (void)classifier.OnTick({RawText{panel, widget, "Trots:  The Beira's down to the bare bones."}});
        (void)classifier.OnTick({RawText{panel, widget, "Trots:  and Cadal are going to cut more."}});

        const auto third = classifier.OnTick({RawText{panel, widget, "Gibbo:  Aw come on!"}});
        const Verdict *line = FirstOfKind(third, VerdictKind::Line);
        CHECK(line != nullptr && line->speaker == "Gibbo");
        CHECK(line != nullptr && line->text == "Aw come on!");

        // An inline caption is not a name plate, so it must never be reported as one.
        CHECK(CountKind(third, VerdictKind::Speaker) == 0);
    }

    // A label that reads like `Name:  line` and never changes is still not a dialogue box.
    void RepeatingOneInlineTextDoesNotConfirm()
    {
        Classifier classifier;
        const std::string panel = "Border_Text";
        const std::string widget = "DialogueText";
        const RawText once{panel, widget, "Objective:  Find the generator room."};
        (void)classifier.OnTick({once});
        const auto second = classifier.OnTick({once});
        CHECK(CountKind(second, VerdictKind::DialogueConfirmed) == 0);
        CHECK(!classifier.IsDialoguePanel(panel));
    }

    // The negatives that matter: a HUD counter, a date, and a two-line header all contain a colon.
    void ColonLabelsAreNotInlineCaptions()
    {
        std::string speaker;
        std::string line;
        CHECK(!llt::tap::LooksLikeInlineCaption("FPS : 0", speaker, line));
        CHECK(!llt::tap::LooksLikeInlineCaption("Date: 01/01/2001", speaker, line));
        CHECK(!llt::tap::LooksLikeInlineCaption("Date: 01/01/2001\r\nTime: 00:00:00.0000", speaker, line));
        CHECK(!llt::tap::LooksLikeInlineCaption("Version 1.0 B1234\r\nDate: 01/01/2001", speaker, line));
        CHECK(!llt::tap::LooksLikeInlineCaption("Scene 01: The rig is quiet now.", speaker, line));
        CHECK(!llt::tap::LooksLikeInlineCaption("no colon at all in this text", speaker, line));
        CHECK(!llt::tap::LooksLikeInlineCaption(": nothing before the colon", speaker, line));

        Classifier classifier;
        const std::string panel = "BuildInfoHorizontalBox";
        (void)classifier.OnTick({RawText{panel, "vFPSText", "FPS : 0"}, RawText{panel, "vDateTimeText",
                                                                         "Date: 01/01/2001\r\nTime: 00:00:00.0000"}});
        const auto second = classifier.OnTick({RawText{panel, "vFPSText", "FPS : 61"},
                                               RawText{panel, "vDateTimeText",
                                                       "Date: 01/01/2001\r\nTime: 00:00:01.0000"}});
        CHECK(CountKind(second, VerdictKind::Line) == 0);
        CHECK(!classifier.IsDialoguePanel(panel));
    }

    // The positive half of the splitter, including the apostrophe a real name in this game carries.
    void InlineCaptionSplitterNamesTheSpeaker()
    {
        std::string speaker;
        std::string line;
        CHECK(llt::tap::LooksLikeInlineCaption("O'Connor:  He's got a point though, Gibbo.", speaker, line));
        CHECK(speaker == "O'Connor");
        CHECK(line == "He's got a point though, Gibbo.");

        CHECK(llt::tap::LooksLikeInlineCaption("ALL:  (laughter)", speaker, line));
        CHECK(speaker == "ALL");
        CHECK(line == "(laughter)");

        // A colon three lines down is a caption that happens to contain one, not a speaker.
        CHECK(llt::tap::LooksLikeInlineCaption("Caz:  I'm not great in tight spaces, it's blowing a gale.",
                                               speaker,
                                               line));
        CHECK(speaker == "Caz");
    }
}

int main()
{
    LoneShortValueIsNotASpeaker();
    WideOptionsPanelLearnsNothing();
    CreditRowIsNotDialogue();
    SaveRowIsNotDialogue();
    DialoguePairThenSecondCaptionPromotes();
    PairOrderWithinTickDoesNotMatter();
    SpeakerChangeMidDialogueIsALine();
    HostDebugWidgetsAreDropped();
    EmptyTextIsNotAnEvent();
    TextIsNotNormalised();
    ShortCaptionEndingInMultibyteEllipsisIsNowRead();
    CjkNamePlateIsShortAndUnpunctuated();
    CrossPanelPairLearnsTheSpeaker();
    TwoLongTextsAcrossPanelsLearnNothing();
    OnlyTheCaptionWidgetSpeaks();
    RepeatedPlateDoesNotSwallowTheCaption();
    InlineCaptionNeedsTwoSightings();
    InlineCaptionSpeakerChangesWithTheLine();
    RepeatingOneInlineTextDoesNotConfirm();
    ColonLabelsAreNotInlineCaptions();
    InlineCaptionSplitterNamesTheSpeaker();

    std::printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
