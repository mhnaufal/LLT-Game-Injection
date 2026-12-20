# May an injected caption reader ship in the Microsoft Store?

Policy research, 2026-11-05. The question is D-07's premise rather than its wording: `AGENTS.md` bans injection in the
shipped app because it "fails Store certification". That was a belief, not a citation. This note replaces the belief
with the actual clauses, quotes them, and separates what is **forbidden**, what is **contemplated**, and what is a
**judgement call by a reviewer**.

Read the verdict first: **nothing forbids it by name, and nothing permits it either.** It would be decided by a
certification reviewer's reading of two clauses plus Defender's behavioural classification. That is a risk decision for
the owner and the PM, not a fact.

---

## The clauses that actually bear on it

**Microsoft Store Policies v7.20, effective 2026-10-22** (`learn.microsoft.com/windows/apps/publish/store-policies`).

**10.2 Security**, preamble — the umbrella:

> "Your product must not jeopardize or compromise user security, or the security or functionality of the device, system
> or related systems. […] You will not disable any platform safety or comfort features […]"

**10.2.3** — the one that could be used against us:

> "Your product must not contain or enable malware as defined by the Microsoft criteria for Unwanted and Malicious
> Software."

**10.2.8** — the closest thing to a rule about *methods*, and the one a reviewer would quote:

> "You are required to use **supported methods** and must obtain user consent to change any user's Windows settings,
> preferences, settings UI, or modify the user's Windows experience in any way. **Unsupported methods include but are not
> limited to use of accessibility APIs or undocumented or unsupported APIs in unsupported ways.**"

Written for app-pinning and defaults, but the phrase *"undocumented or unsupported APIs in unsupported ways"* describes
ReadProcessMemory/`CreateRemoteThread`/detouring a game's internals very precisely.

**11.12 User Generated Content** — evidence the Store *contemplates* mod-adjacent products rather than banning them:

> "If your product integrates with a third-party game mod or UGC platform, you must: integrate with the applicable
> reporting or complaint mechanisms where available […] clearly disclose to users when content is not created,
> published, or sourced by the developer or publisher […]"

## What "malware as defined by Microsoft's criteria" actually says

Source: *How Microsoft identifies malware and potentially unwanted applications* (Defender docs). Relevant categories:

| Category | Text | Bearing on a caption tap |
|---|---|---|
| **Hacktool** (malware) | "A type of tool that can be used to gain unauthorized access to your device." | A reader grants no access. But Defender classifies by **behaviour**, and `CreateRemoteThread` + `WriteProcessMemory` into another process is the canonical hacktool signature |
| **Tampering software** | Examples given: disabling security software, abusing OS features, manipulating system components, privilege escalation, **unauthorized registry changes**, tampering with boot processes | Our footprint is none of these: no security software touched, no driver, no elevation, HKCU only, and it does not touch the *game's* files |
| **Lack of choice** (unwanted) | "Fail to clearly indicate when the software is active", "attempt to hide or disguise its presence", "Circumvent user consent dialogs from the browser or operating system" | **This is the one we can design against**: say plainly what the tap does, show when it is attached, and never read a game the user did not name |
| **Evasion software** (PUA) | "Software that actively tries to evade detection by security products, including software that behaves differently in the presence of security products" | Any obfuscation or anti-detection trick would land here. So: none |

**Nothing in either document names DLL injection, hooking, or reading another process's memory.**

## The risks that are not Microsoft's

1. **The game's EULA and its anti-cheat.** This is the larger exposure and it belongs to whoever publishes the game.
   `HANDOVER.md` rule 1 already restricts us to single-player, offline, owner-owned titles for exactly this reason.
2. **Defender behaviour classification**, independent of the Store: an injector gets flagged on reputation and behaviour
   long before a human reads a policy. `Hacktool` and `Evasion` are the two to stay clear of by design.
3. **The Store's own review is a human judgement.** 10.2 and 10.2.8 give a reviewer room to refuse without citing
   anything more specific. An appeal exists (ReportApp), and the numbers on the policy page are real: 1 118 appeals,
   623 overturned in a year — so a refusal is contestable but not cheap.

## What this means for our plan

| Option | Assessment |
|---|---|
| **A. Injection inside the Store app** (`D-07`'s ban) | **Keep banned.** Not because a rule names it, but because 10.2.8's "supported methods" is a defensible refusal and the Store is the one channel where a refused submission costs weeks. The ban is a **precaution**, and the note should say so rather than claiming a rule exists |
| **B. A separate tool, not on the Store** (installed by the user, own installer) | **The realistic shape for a tap.** No Store certification applies; consent, disclosure and the game's EULA are the binding constraints. This is what the research on `research/game-backbuffer` has been building all along |
| **C. Companion tool distributed *through* the Store** | Possible but contested: it needs 10.2.8's "supported methods" to be argued, a clear "not a mod, reads text only" justification, and a benign Defender reputation. Worth putting to Microsoft's certification team **before** building it, not after |
| **D. The browser-caption path we already ship** | **Unaffected, and explicitly the favoured shape.** The UMS criteria go further than the Store policies here: *"Software that changes your browsing experience must only use the browser's supported extensibility model"* — which is exactly a store extension plus a native-messaging host. The path we built is the sanctioned one |

**Two things the PM should hear as findings, not opinions:**

1. **We should stop writing "fails Store certification" as if a rule says it.** The honest sentence is "no clause names
   it; two clauses give a reviewer grounds to refuse; Defender's behavioural classification is a separate risk".
2. **The browser path is the only caption source we have that is *positively* endorsed** by Microsoft's own criteria.
   The OCR path is neutral. Injection is the contested one.

## "But the tap only polls now, not hooks — is that allowed?"

Asked 2026-11-06, after `RX-6` measured that Unreal subtitles only arrive through polling, never through the `SetText`
hook. **The distinction does not help, and it is important to say so before anyone plans around it.**

- **Hook and poll are the same act as far as the Store is concerned.** Both require our code to be running inside another
  vendor's process first: UE4SS gets there by sideloading `dwmapi.dll` next to the game's exe, which loads `UE4SS.dll`
  in-process. *After* that point, a hook rewrites a function pointer and a poll reads a value. The clause that bites,
  10.2.8, is about how the code got there — "undocumented or unsupported APIs in unsupported ways" — not about what it
  does once it is there. Saying "we only poll" answers a question Store policy never asks.
- **What polling does buy is a better behavioural story, and it is worth having.** A poll never writes to the game's
  code, never patches a function pointer, never touches the game's files, and touches no security software. So the tool
  can be described — and verified — as *read-only*: it changes nothing about the game or the machine. That is the
  strongest available defence under 10.2 ("must not jeopardize… the functionality of the device, system or related
  systems") and it is why Defender's **Tampering software** category (disabling security software, kernel drivers,
  privilege escalation, registry tampering) does not describe us.
- **It is a difference of degree, not of category.** Defender classifies on behaviour, and "a foreign DLL inside a game
  process reading its objects" is still the shape of the tools it files under **Hacktool**. Read-only lowers the odds;
  it does not change the class.
- **The only caption paths that avoid the question entirely are the two we already ship:** OCR over a screen region, and
  the browser extension plus native-messaging host. Both are *supported* mechanisms by Microsoft's own wording. **That is
  the argument for keeping OCR the default and the last resort, and for keeping the tap outside the package** — not a
  preference, but the only position that does not need a policy reading at all.

**Verdict unchanged:** research-only on the `research/game-backbuffer` branch, never merged into the app, until `Q-10` is
answered. Polling makes the tool cleaner to defend if a companion is ever built; it does not make it submittable.

## What is still unknown

- **No submission has been attempted**, so there is no measured answer, only a reading. The cheap experiment, if it is
  ever worth it: a throwaway Partner Center submission of a stub that injects into a game the tester owns, and see what
  certification says. That costs a review cycle (~7 business days for extensions, longer for apps) and is the only way to
  turn this note into a fact.
- **Defender reputation was not tested either.** Submitting an injector to
  `microsoft.com/wdsi/filesubmission` and reading the verdict would answer the *other* half of the risk for free.

## Sources

- Microsoft Store Policies v7.20 (effective 2026-10-22): <https://learn.microsoft.com/en-us/windows/apps/publish/store-policies>
- How Microsoft identifies malware and potentially unwanted applications (Defender XDR criteria): <https://learn.microsoft.com/en-us/windows/security/threat-protection/intelligence/criteria>
