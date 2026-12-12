# P4wnP1 panel UI notes

How the panel looks and why. Read this before changing a screen. The code that carries it out is
`app/src/view/ui_const.h` (colour tokens and the type scale), `app/src/view/theme.*` (the palette),
`app/src/view/board.*` (every motif below, drawn one way) and `app/src/app/asset_manager.*` (the faces).
A screen never draws a motif by hand: it calls `view::board`.

## The bar

A 320x170 screen and a keyboard. It has to be as easy as the best phone apps and still look made by a
person with taste:

- **One job per page.** Status answers "is it up, and is a computer on the cable?" Cable answers "what will
  the computer see?" Everything else is one Tab away.
- **Hierarchy by type, not by boxes.** A serif page name and headline, small gold captions for names, plain
  text for values. Boxes appear only for a moment that wants the owner (the band) and for keys.
- **Same place, every page.** The title bar, the gutter (10 px), the head line, the list rows and the key bar
  sit at the same coordinates on all eight pages, so nothing is learned twice.
- **Keys shown as keys.** Every key the owner can press is drawn as a keycap, at most four on the bar.

What makes a screen look generated, and is not allowed here: emoji or icons standing in for words; a grid of
identical cards; a hint under every control; generic names ("Dashboard", "Settings"); neon-green hacker
colours, framework blue, gradients, glass, pills; decoration that carries nothing.

## The design language: the board

P4wnP1 reads "pawn". A pawn that reaches the far rank is **promoted**: it becomes whatever piece the game
needs. That is exactly what this gadget does on a USB cable. It becomes the keyboard, the network card or
the drive the moment calls for, and the panel is where the owner decides which. So the panel borrows its
marks from the chessboard, and from the chess clock beside it.

Every ornament below carries information or structure. None is there for looks alone: you could explain
each one to a chess player.

| Motif | Where | What it is | What it carries |
| --- | --- | --- | --- |
| **The rank** | title bar (every page); Cable; the walkthrough and engine setup | one rank of a board: squares alternating dark and light, starting dark as a1 does, framed by a hairline in the dark square's colour; struck squares are gold | in the title bar, which of the eight pages this is (the lit square moves along the rank as Tab moves you); on Cable, how many of the gadget's seven USB endpoints are spent (red when over); in an overlay, which step of how many |
| **The pieces** | Cable, Jobs, System, Bluetooth, Network, the page heads | a round mark: solid is a piece on its square, a ring is an empty square | whether a thing is present (on, running, deployed) or not; the colour says which kind: gold on, green live, amber waiting on you, red refused |
| **The clock** | Status | a chess clock's dial: a ring that fills as the reading ages | how old the figures under it are, against the 20 s after which they stop counting as current; when that passes the flag falls (amber, then red when the service is lost) |
| **The band** | the foot of any page that asks or reports | a card across the foot; when it asks, its top edge is a 2 px gold rule ("your move") and it carries the keys that answer | that something needs the owner, and which keys decide it |

Rules for the motifs:

- **At most two motifs on a page.** Status has the rank and the clock. Cable has the rank (title and
  endpoints are the same board) and the pieces. Every list page has the rank and the pieces. The band and
  the keycaps are the page's furniture, not ornaments: they are how a question is asked and a key is shown.
  A page that wants a third motif is doing too much.
- **Gold marks, it never fills.** The accent is for struck squares, solid pieces, captions, rules and the
  cursor's edge. A large gold area would read as decoration.
- **Only the clock moves.** It moves because time does. The lit square jumps when you change page; nothing
  slides, fades or bounces for its own sake. The welcome tour's USB-SW animation is the one exception, and it
  shows a real switch moving.
- **Shapes stay simple.** Square corners on squares and the cursor; 3 px corners on keycaps; 4 px on cards
  and overlays. No pills, no blobs, no shadows except under an overlay.

## Type

Three faces, all SIL Open Font License 1.1, bundled in `app/assets/fonts/` with their licences, so the
simulator draws with exactly the device's metrics. Each falls back to the system's Noto Sans CJK (for the zh
locales), then to the built-in Montserrat.

| Role | Face | Where |
| --- | --- | --- |
| Display | Source Serif 4 Semibold, 17 px (15 px for a figure) | page titles, the Status headline, overlay titles, the endpoint count, the join card's headline |
| Text | Inter Regular and SemiBold, 12 and 11 px | rows, sentences, values; SemiBold for a row that is on or chosen |
| Captions | Inter SemiBold 10 px, capitals, 1 px tracking, in brass | the name of a row or a group ("TARGET", "ENDPOINTS", "PASSWORD"); never a sentence |
| Quoted | JetBrains Mono 11 px | anything quoted exactly: addresses, file names, the hotspot's name and password, the endpoint on Status |

The serif is a display face only. It is never set below 15 px, where Source Serif's strokes would start to
break up on true black. The mono earns its place on the password: l, 1 and I stay apart.

## Colour

Two themes, toggled with **6** and remembered, each a full set of `Tone{light, dark}` pairs declared once in
`ui_const.h` and checked by `app/tests/test_contrast.cpp`. A pairing is not allowed in until that test passes;
it caught three failures while this language was being built (the dark board's squares were invisible on the
bar, and a dark keycap could not stand out on true black until it had a light edge).

| Theme | Ground | Accent | The board |
| --- | --- | --- | --- |
| **Paper** (light) | warm white `#F3F1EC`, white cards | brass `#80631D` for text, `#9D7E1E` for marks | cream and walnut tan |
| **Night** (dark) | true black `#000000`, `#0E0E0E` cards | champagne `#D7B45A` for text, `#F0CE6A` for marks | two warm graphites; nothing may read as blue |

- **Gold marks what to read.** It never means "good".
- **State colours are words first.** Green, amber and red always sit beside a word that says the same thing,
  and a piece's shape (solid or ring) says it a third time, so colour never works alone.
- **Keycaps are dark in both themes**, like the CardputerZero's own keys; on true black they carry a light
  edge so the cap reads as an object.

## The pages

- **Title bar.** The page's name in the serif; the rank of eight beside it at a fixed x, so Tab moves only the
  light; then Wi-Fi, Ethernet, battery and time. A gold hairline is the bar's foot: the edge of the board.
- **Status.** The clock and the serif headline ("Service up"); on the right, in mono, where the panel is
  talking: "engine socket", or for an engine older than 0.9.5 "port 8000, not verified". Then five rows, each a caption and a value (USB, Target, Wi-Fi, Address in mono, Jobs). When the reading is
  not current every value dims, because they are last-known. The foot names the lit icon in brass and shows
  the two keys of the whole app.
- **Cable.** "ENDPOINTS", the rank of seven (spent squares gold, the count in the serif on the right), then the
  six functions in two columns: a piece (solid on, ring off), the name (SemiBold when on), and its endpoint cost
  as that many small squares. Deploying asks in the band.
- **Payloads, Loadouts, Jobs, Network, Bluetooth, System.** The same head on every one: a caption on the left,
  a short state on the right (with a piece when it is a state), a hairline at y 19, then rows from y 22 at a
  14 px pitch, the cursor a light wash of gold with a 3 px edge. Payload names are file names, so they are in
  the mono. A running job is a green piece; a Bluetooth flag and a System setting are a piece with the word
  "on" or "off".
- **The join card** (Network, Q). The QR on the left; the headline in the serif; WI-FI, PASSWORD and THEN OPEN
  as captions with the values in the mono. A value too wide for its column takes a full line under its caption:
  a password is never cut.
- **Overlays** (keyboard help, the welcome tour, engine setup). A card with a 4 px corner over a dimmed page;
  the title in the serif; progress as a rank of the steps where there are steps; keys as keycaps at the foot.

## Icon

`tools_gen_icon.py` draws it: a gold Staunton pawn wearing a crown, set at a tilt because the promotion has
only just happened, with a glint off the crown, standing on a board that fades into the dark; a black tile with
a gold rim, the same family as Quish's icon. Drawn at 1024 and reduced to the store icon (256) and the launcher
icons (100, 80), always together: `check-store-manifest.py` fails if the two differ.

## Checks before a UI change is done

1. `./run-tests.sh`: the contrast suite passes for both themes (and the other suites).
2. Look at every page in both themes in the simulator (`P4WNP1_PAGE`, `P4WNP1_SHOT`, `P4WNP1_KEYS`; `demo.sh`
   starts the stand-in service), including the bands (`P4WNP1_DEPLOY_STATE=1`) and the overlays.
3. On the device: the same pages from `/dev/fb0`, keys typed on the real keyboard. Redact the home SSID and the
   IP before any capture leaves the device.
