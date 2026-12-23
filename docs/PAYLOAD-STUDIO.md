# Payload Studio

**See and simulate any payload before it fires.**

Design, 2026-12-22. Not built. Grounded in the panel at v0.9.14 and the engine at 0.9.5.
Every claim that touches the engine cites where it was read, so nothing here is assumed.

---

## Why this, and why now

The CardputerZero's red-team slot is not empty: **RaspyJack** (`github.com/7h30th3r0n3/Raspyjack`,
MIT, ~1.4k stars) is already in the app store and names the CardputerZero directly. It is a broad
Python kitchen sink — ~231 payloads across WiFi, NFC, Sub-GHz, BLE, SDR — but it runs everything
as root (its own README admits "not a least-privilege setup"), ships a sudoers workaround for a
launch bug, and has no screenshots of its own UI.

We do not win by cloning its breadth. We win where it is soft and we are already hard: **depth on
USB/HID, trust, and polish.** Payload Studio is the first move — it turns the one place every USB
tool is blind (you fire a payload without knowing what it does) into the place ours is clearest.

This document plans that feature end to end. The strategic record lives in the project vault note;
this is the engineering plan.

## What it is, in one line

Today the Payloads screen (`app/src/view/screens/payloads_screen.cpp`) lists `.js` names and runs
one. Payload Studio adds the state between *list* and *run*: **understand**. Select a payload and
see exactly what it will do — its target, its keystrokes, its run-time, its dangers — and, as the
signature feature, **rehearse it on screen with nothing plugged in.**

## Goals

- Make a payload legible *before* it is fired, in the panel's own honest voice.
- A small, curated, documented, layout-tagged library — quality as identity.
- Keep the whole inspector **pure and host-testable**, like `catalog.cpp`: no device, no engine
  change, no network to analyse a payload.
- Stay inside the panel's existing ethos: name every action before it happens; say what is unknown
  rather than invent it; never run as root.

## Non-goals

- **Not** a race to 231 payloads. Twenty flawless beats two hundred uneven.
- **Not** a claim that the host accepted the keystrokes. The panel cannot know this and must not
  pretend to (`README.md`, "What is honest about it"). The Inspector describes the *script*, not
  the outcome.
- **Not** an exploit framework or a new scripting language. It reads and runs what the engine
  already stores.
- **Not** a payload *editor* in v1. Authoring is a later slice (see Build plan).

---

## The spine: Browse → Inspect → Run

A payload moves through states on the 320×170 screen, driven by the 46-key keyboard:

1. **Browse** — the library: categories, type-to-filter, a cursor. (Extends today's list.)
2. **Inspect** — the readout for the payload under the cursor. *(new — the heart of the feature)*
3. **Run** — the existing confirm flow (`deploy_state` 0 idle → 1 confirm → 2 starting → 3 started →
   4 refused), now carrying the Inspector's one-line "what this does" and danger flag into the
   confirm band.

Later slices add **Rehearse** (between Inspect and Run) and **Author**/**Import**.

---

## The Inspector

Select a payload, press a key (proposed: **I**), and instead of a filename you get a `PayloadSummary`.

### How it reads the source — no engine change

The engine has **no RPC that returns a stored payload's source**. The HID RPCs are, in full
(`app/src/service/rpc_client.cpp`): `ListStoredHIDScripts` (bare names, l.354), `HIDRunScriptJob`
(absolute path, l.399), `HIDCancelAllScriptJobs` (l.422), `HIDGetRunningScriptJobs` (l.445), and
`HIDGetRunningJobState` (l.555, a *running* job's source only).

But the panel already reads the script directory from disk: `kHidScriptDir =
"/usr/local/P4wnP1/HIDScripts"` (`rpc_client.cpp:350`), walked by `script_name_for_source`
(`service/script_names.cpp`) to match a running job back to its file. So the Inspector reads the
`.js` straight from that directory and parses it locally. Pure, offline, no new engine surface.

> **Open — confirm:** that directory sits in the engine's tree (likely root-owned). The panel runs
> as the user. `script_name_for_source` already reads it, so it is presumably readable, but this
> must be confirmed on the device, and the Inspector must degrade honestly if a file cannot be read
> (see "honest unknowns").

### The dialect, and honest unknowns

P4wnP1 HIDScript is **JavaScript** run by the engine (`type()`, `press()`, `delay()`, `layout()`,
plus loops, variables, string building). That means a `type(buildPayload())` **cannot always be
resolved statically.** The Inspector is therefore a *best-effort static reading*, and — in keeping
with the panel's existing honesty (`README.md`: "Where a value is unknown it says so") — it reports
what it could not analyse ("3 lines not statically analysable") rather than presenting a tidy
summary that is quietly incomplete. This honesty is the feature, not a limitation to hide.

### What the summary shows

- **Title / category / description** — from a metadata header (see Library), falling back to
  `first_meaningful_line` (already in `catalog.cpp`).
- **Target OS + keyboard layout** — inferred from `layout("…")` and from the shell idioms typed
  (`press("GUI r")` + `cmd`/`powershell` → Windows; Spotlight/`Terminal` → macOS; explicit
  `// @target` wins). Honest "unknown" when it cannot tell.
- **Cost on target** — keystroke count and an **estimated run-time** (`Σ delay(ms)` + typed
  characters × per-char time). Surfaced as "~8 s of unlocked session" — the number a red-teamer
  actually plans around, which no comparable tool shows.
- **The danger lens** — lines/strings that do risky things, named in plain words and grouped:
  download-and-run, encoded execution, AV/firewall tampering, persistence, credential access,
  destructive. **Flagged, never blocked** — the operator decides, the panel just makes it visible.
- **Target match** — cross-checks the payload's target layout against what is deployed now (the
  panel already reads USB link state and the deployed gadget): green "matches," amber "payload is
  DE, device is US."

---

## The Rehearsal (the signature)

A mode that **plays the payload on screen, keystroke by keystroke, with nothing attached.** Scrubbed
along a timeline drawn in the panel's chess-clock motif (`view/board.h`, motif 3). It is both the
demo-video money shot ("watch what it does — safely") and a real audit tool: step through a
stranger's payload before trusting it. Possible only because the Inspector already understands the
script locally. Built on the pure parser; no device needed to develop or test it.

---

## The Library

- **Categories + type-to-filter.** The 46-key keyboard makes filtering feel like a laptop; the
  cursor plumbing already exists (`gadget_cursor` reused by the Payloads screen).
- **Self-describing metadata.** *(Proposed)* payloads carry their own metadata in a `//`-comment
  header — `// @title`, `// @target`, `// @category`, `// @desc` — so a payload is portable and
  needs no sidecar database. Untagged payloads fall back to `first_meaningful_line`. (Alternative: a
  bundled catalog file. Decision below.)
- **Provenance badge** — curated / imported / edited, feeding the trust story and a future audit log.
- **A curated starter set** — a handful of flawless, documented, layout-tagged payloads shipped with
  the panel, as the quality benchmark.

---

## Architecture

A new **pure module**, in the same shape as `service/catalog.cpp` and `service/script_names.cpp`
("strings in, values out, no sockets and no LVGL, so every shape can be pinned on a host"):

- **`app/src/service/hidscript.{h,cpp}`** — `PayloadSummary summarize(const std::string& source)`.
  Named for what it parses (the codebase already says "HIDScript": `kHidScriptDir`,
  `ListStoredHIDScripts`). A later DuckyScript importer would be a separate bridge, not this module.
- **Data flow:** `kHidScriptDir`/file → `hidscript::summarize()` → `PayloadSummary` → screen render.
  The listing stays an RPC (`list_payloads()`); only the *source* is read from disk, and only for the
  payload under the cursor (and only when Inspect is opened), so a big library costs nothing until
  asked — mirroring how `payloads_screen.cpp` already fetches lazily into file-statics.
- **Reuse:** `first_meaningful_line` (`catalog.cpp`), `display_name`/`clip_text` (`json_safe.h`), the
  confirm flow and `deploy_state` subject, the `view::board` motifs and `redact` for capture safety.
- **No engine change. No new privilege. Additive.**

### `PayloadSummary` (shape, to be pinned by tests)

```
struct DangerFlag { enum Kind { DownloadExec, EncodedExec, AvTamper, Persistence,
                                CredAccess, Destructive, Other }; Kind kind; std::string plain; int line; };

struct PayloadSummary {
    bool        ok = false;            // false: the file could not be read at all
    std::string title;                 // from @title, else first_meaningful_line, else the file name
    std::string category;              // from @category, else "Uncategorised"
    std::string description;           // from @desc, empty if none
    std::string target_os;             // "Windows" | "macOS" | "Linux" | "" (unknown)
    std::string layout;                // from layout(), e.g. "us"; "" if unset
    int         keystrokes = 0;        // best-effort count of typed characters + key presses
    int         est_runtime_ms = 0;    // Σ delay + typed chars × per-char time
    int         unresolved_lines = 0;  // lines the static reader could not analyse (honest unknowns)
    std::vector<DangerFlag> dangers;   // named in plain words, never a reason to block
};
```

---

## Testing

Host suites, the same way every other pure module is tested (`run-tests.sh`):

- **`tests/test_hidscript.cpp`** — one `clang++ -std=c++17 -Wall -Wextra src/service/hidscript.cpp
  tests/test_hidscript.cpp -o "$OUT/hidscript"` line, beside `catalog` and `scriptnames`. Pins every
  `PayloadSummary` field against recorded payload fixtures: a clean Windows recon script, a
  download-and-run one (danger flagged), a layout-tagged one, a dynamic/obfuscated one (unresolved
  lines reported honestly), an empty file, and an unreadable path.
- **Fixtures** — a `tests/payloads/` directory of small real-shaped `.js` files, since none ship in
  the repo today.
- **Contrast suite** — the new Inspector/Rehearsal screens join `test_contrast.cpp`, as all screens do.
- **Privacy** — a payload may contain sensitive strings (URLs, hosts). Inspector capture must honour
  `P4WNP1_REDACT` and `scan-privacy.sh`, the same as the Status screen's addresses.

---

## Build plan (slices)

Each slice is independently valuable, independently shippable, and says what needs the device.

1. **Pure parser + tests** — `service/hidscript.{h,cpp}` + `tests/test_hidscript.cpp` + the
   `run-tests.sh` line + fixtures. *No device, no engine change, purely additive.* **← first.**
2. **Inspector view** — a detail view off the Payloads screen (press **I**), and the one-line "what
   this does" + danger flag carried into the Run confirm band. *Simulator-testable against fixtures.*
3. **Library** — categories, type-to-filter, the `// @tag` metadata, the targeting guard, a curated
   starter set. *Simulator-testable.*
4. **Rehearsal** — on-screen keystroke playback on the chess-clock timeline. *Simulator-testable.*
5. **Dream backlog** — DuckyScript import (if the engine's converter is solid), on-device authoring
   with live lint, and the composite-gadget "it landed" confirmation. *Some need the device.*

## Risks and open questions

- **Read access** to `/usr/local/P4wnP1/HIDScripts` from the panel's user — confirm on device; the
  Inspector must degrade honestly if denied.
- **Static-analysis limits** — dynamic JS cannot be fully read; mitigated by reporting unresolved
  lines rather than guessing.
- **Render cost** — parse on Inspect-open and cache, never per cursor move (`payloads_screen.cpp`
  already notes the Cable screen's per-move re-render cost).
- **Privacy** — payload contents in screenshots; handled by redaction.
- **GPL-3.0** — this is a derivative; the module carries the same SPDX header as the rest of the app.

## Decisions for the engine's author

1. **Metadata** — self-describing `//`-header convention in each `.js` (recommended: portable, no DB),
   a bundled catalog, or both?
2. **Dialect** — is all stored content JS HIDScript, and how reliable is the DuckyScript converter?
   That sizes the Import play.
3. **Inspector depth** — a fast call-scan that is honest about unknowns (recommended for v1) vs. a
   fuller JS walk later.
4. **Module name** — `service/hidscript` (recommended, matches the codebase's own naming).

## Definition of done (v1 = slices 1–3)

The Payloads screen lets you browse a curated, categorised, filterable library; inspect any payload's
target, cost and dangers before running; and fire it through the existing honest confirm flow carrying
that knowledge. Pure parser pinned by host tests; new screens in the contrast suite; capture-safe.
The device is not required to build or prove any of it.
