<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="images/banner-dark.png">
    <img src="images/banner.png" alt="P4wnP1 A.L.O.A. on the CardputerZero" width="100%">
  </picture>
</p>

<p align="center">
  <a href="https://github.com/at0m-b0mb/P4wnP1-CardputerZero/releases/latest"><img alt="Release" src="https://img.shields.io/github/v/release/at0m-b0mb/P4wnP1-CardputerZero?include_prereleases&label=release&color=8A6A1F"></a>
  <a href="LICENSE"><img alt="Licence" src="https://img.shields.io/badge/licence-GPL--3.0--only-8A6A1F"></a>
  <img alt="Target" src="https://img.shields.io/badge/target-CardputerZero%20%C2%B7%20aarch64-1A1713">
  <img alt="Package" src="https://img.shields.io/badge/package-p4wnp1--panel.deb-1A1713">
  <img alt="Tests" src="https://img.shields.io/badge/host%20suites-22%20passing-2E6F4E">
  <img alt="Hardware" src="https://img.shields.io/badge/on%20device-verified%20%C2%B7%20USB%20enumerates-8A6A1F">
</p>

An on-device panel for [P4wnP1 A.L.O.A.](https://github.com/at0m-b0mb/P4wnP1_aloa) running on
an M5Stack CardputerZero, packaged as an ordinary Debian package.

**The point is that the device does not need a different SD card to become a USB rig.** It
installs onto the stock CardputerZero OS, it removes cleanly, and while it is not in use the
device's own Wi-Fi settings keep working.

## See it running

<p align="center">
  <img src="images/tour.gif" alt="A tour of all eight screens" width="100%">
</p>

Every frame is a real 320×170 framebuffer, scaled by an integer factor. Drive it yourself:

```bash
./demo.sh            # the panel against a stand-in service
./demo.sh --dark
./demo.sh --redact   # as you would capture it for publishing
```

`demo.sh` starts `tests/fake_service.py`, points the panel at it, and tears it down on exit —
so there is something on screen other than *No service*.

## Install

**From the CardputerZero store:** install **P4wnP1** and open it. The engine travels inside the
store package, so the first launch shows one setup screen instead of an error: every package
the engine needs (which are already on the device, which will be added), then your password,
then a progress bar while it installs. Nothing is installed without that Enter and that
password; the password goes once to `sudo` and is never saved. It needs Wi-Fi only if a
dependency is missing. The log is at `/var/log/p4wnp1_panel-engine-install.log`.

**From this repository's releases:** take the package from
[the latest release](https://github.com/at0m-b0mb/P4wnP1-CardputerZero/releases/latest). It is
the same store package, so the setup screen does the rest:

```bash
sudo apt install ./P4wnP1_0.9.13_rev1_arm64.deb
```

Or install the engine yourself first, and the setup screen never appears. Both files are on
this repository's [latest release](https://github.com/at0m-b0mb/P4wnP1-CardputerZero/releases/latest):

```bash
sudo apt install ./p4wnp1-aloa_0.9.5_arm64.deb ./P4wnP1_0.9.13_rev1_arm64.deb
```

`0.9.5` is the engine from the
[engine's v0.9.5 release](https://github.com/at0m-b0mb/P4wnP1_aloa/releases/tag/v0.9.5), packaged
with this repository's auto-start units, which open the panel straight from the boot logo. With
an older engine installed, the panel offers the update the first time it opens.

Upgrading from panel 0.8.0 or earlier, install both together like this: apt orders them. With
plain `dpkg -i`, list the panel first, because the engine refuses to unpack beside an older
panel whose files it is taking over.

Two packages, even when one carries the other: `p4wnp1-aloa` is the engine and everything that
runs as root (the token and first-run handoff, the internet-sharing hotspot, auto-start), and
`p4wnp1-panel` is the screen, which runs as your normal user. Its only privileged part is
`/usr/lib/p4wnp1_panel/install-engine`, which runs through `sudo` with your password and
installs nothing but the engine file shipped beside it, after checking its SHA-256. That split
is what lets the panel go through the CardputerZero app store, which refuses packages that ship
root services.

It appears in APPLaunch as **P4wnP1**. `apt remove` leaves the device as it was found; `apt
purge` additionally removes `/etc/p4wnp1_panel.conf`. System > Uninstall P4wnP1 removes both
packages. First-run setup walks through the USB switch, token handoff and Wi-Fi credentials so
the device is usable immediately after install.

## Connect it to a computer

**Nothing types until the CardputerZero is the device on the cable, not the host.** It has one
USB controller, and a physical switch decides which way it faces:

| Switch (left side of the device) | The CardputerZero is | Use this port | Also working |
|---|---|---|---|
| **Host** (the green light stays on) | a computer: the internal hub, left USB-A, left USB-C, Ethernet and HAT USB are live | — | everything |
| **Slave** | a USB device: P4wnP1's keyboard, mouse and network appear on the target | the **right-side USB-C** | Wi-Fi, screen, keyboard, microSD |

1. Slide the switch on the left side to **Slave**.
2. Plug the target computer into the **right-side USB-C**, with a **data** cable. Many USB-C
   cables that come with chargers carry power only. The right port also charges the
   CardputerZero.
3. On **Status**, *Target* should read **computer connected**. Until it does, it says what is
   wrong instead: *slide USB-SW left, right USB-C*, *plug target into right USB-C*, or
   *unplugged, or computer asleep* once a computer that was there stops talking. It reads the
   USB controller's own status four times a second, so a cable change shows almost at once.
4. Only then run a payload. On macOS the first connection opens *Keyboard Setup Assistant*;
   close it.

In Host mode the computer you plugged into the left USB-C shows up as a device *on the
CardputerZero's* hub, which is why a payload can "start" and type nothing. The panel warns
before and after running one when no computer is attached. SSH and the web console keep
working in either position, because Wi-Fi is not on the USB bus.

## Eight screens

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="images/screens-dark.png">
    <img src="images/screens.png" alt="All eight screens of the panel" width="100%">
  </picture>
</p>

| | |
|---|---|
| **Status** | what the service reports: USB composition, interface addresses, Wi-Fi, reflexes, running jobs — re-read every five seconds; whether a computer is on the cable — re-read four times a second |
| **Cable** | compose a USB gadget and watch the endpoint budget *before* deploying; load a stored USB preset with **L** and cycle with arrows |
| **Payloads** | list stored HID scripts and run one against the attached host |
| **Loadouts** | apply a saved bundle of USB, network and reflex settings; pin one to boot with **B**; delete one |
| **Jobs** | stored trigger-action sets: browse, deploy and delete them; stop all running jobs with **S** |
| **System** | identify (LED blink), database backup / restore, three toggles (auto-start, hotspot, boot default), reboot and shutdown — eight actions on a cursor list |
| **Network** | stored Wi-Fi configs — apply or delete; when an AP is up, shows a QR code so a phone can join. Press **E** to switch to Ethernet interface settings |
| **Bluetooth** | stored Bluetooth configs — apply or delete; shows radio status (powered, discoverable, LE, NAP) |

### Where the keys take you

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="images/flow-dark.png">
    <img src="images/flow.png" alt="Key navigation and the shared confirm flow" width="100%">
  </picture>
</p>

## The endpoint meter

The dwc2 controller has a small fixed number of USB endpoints and each gadget function spends
some of them. Compose past the budget and the deploy is refused — correctly — with a message
that names a number and not a thing to turn off:

```
Gadget Settings consume 8 out of 7 available USB Endpoints
```

So the panel counts first. A spent endpoint is drawn filled and a free one as an outline, so
the shape carries the reading and colour is not doing the work alone. The costs mirror
`endpointCost` in P4wnP1's `oled/client.go`, and the arithmetic is pinned by
`tests/test_gadget_budget.cpp` — including the case the upstream comment calls out: keyboard
plus both network functions plus mass storage is exactly 7, and raw HID on top of that is 8.

## What is honest about it

The panel reports what the service reports. **It cannot tell you whether an attached host
accepted what was typed into it**, and it does not pretend to.

- **It stops claiming a reading the moment it stops having one.** Status re-reads every five
  seconds and Jobs every two. When a read fails the headline stops saying *Service up*, every
  figure under it dims to mark it last-known, and the corner says how old it is. Four states
  are distinguished and tested separately: never reached, live, *not refreshing* (the poll is
  wedged, the service may be fine) and *lost the service*. Those last two look alike on a
  naive display and call for opposite actions.
- A reply that cannot be read counts as *did not answer*, never as *answered with nothing*.
  An empty shelf of loadouts and an unreachable service put the same number of rows on
  screen, and the panel words them differently.
- Where a value is unknown it says so, rather than showing a zero that would read as measured.
  A job whose source carries no title shows its id and says the source has no title, rather
  than a filename the service never sent.
- Every action that changes the device is named before it happens, in the same shape:
  *selected → confirm → running → result*, with the result in the service's own words.
  Deploying re-enumerates the host's USB connection, running a payload types into whatever is
  plugged in, and a loadout changes both at once.
- Reboot and shutdown kill the process drawing the screen, so the screen says what is about to
  happen *before* the call and takes it back only if the call is refused. It cannot report its
  own success.
- A service that is down and a service that refuses are distinguished, because they call for
  different actions.

## Networking is borrowed, not seized

P4wnP1's `install.sh` runs `systemctl disable NetworkManager`. That is **persistent**: it
survives a reboot, and the CardputerZero's LaunchWizard and Settings — both of which depend
on NetworkManager — stay broken until someone re-enables it by hand.

This panel only ever **stops** the service, which is runtime state. A reboot starts it again
by itself, because it is still enabled. That one word is the whole safety argument.

**When it happens.** Only a gadget carrying RNDIS or CDC ECM brings up `usbeth`, which
P4wnP1 then runs a DHCP server on — that is the one thing NetworkManager fights it for. So
networking is borrowed when you deploy such a gadget and handed back when you deploy one
without. A keyboard-only gadget never costs the device its networking, and the confirm only
mentions NetworkManager when the selection actually involves it.

**How it is always given back.** The property that matters is not "disarm restores it", but
that it is restored even when disarm never happens:

| it never happens because | what puts it back |
|---|---|
| you deployed a gadget with no network function | the deploy itself |
| the panel crashed or was killed | the next startup reconciles before the UI is drawn |
| the package was removed while borrowed | `prerm` asks the panel to hand it back; `postrm` clears the marker if that failed |
| the power was cut | the reboot — a stop does not survive one |
| everything else | `p4wnp1_panel --restore-networking` |

Custody is recorded on disk *before* NetworkManager is stopped and cleared only *after* it is
running again. The marker lives in `/run` deliberately: a stop does not survive a reboot, so
neither should the record of it.

**It refuses rather than guesses.** If the panel cannot tell whether NetworkManager is
running — no systemd, no permission — it does nothing and says why. Treating "could not ask"
as "not running" would have it record a borrow while taking nothing, which is the same class
of false claim this file had to correct once already.

**It may not be allowed to.** Stopping a unit needs privileges, and APPLaunch does not
necessarily grant them. The panel then says *"Deployed, but NetworkManager needs root to
pause"* — the deploy still succeeded, and custody failing does not fail it.

See it decide without letting it act:

```bash
p4wnp1_panel --netcheck          # what it would do right now
p4wnp1_panel --netcheck-armed    # ...as if a network gadget were deployed
```

## Your network stays yours

The Status screen shows `wlan0`'s address and the Wi-Fi SSID. In the simulator those come
from a fake service. On real hardware they are **your** network — and the store requires
screenshots, so the moment you most want a picture of the panel is the moment it is showing
something that should not be published.

```bash
P4WNP1_REDACT=1 p4wnp1_panel     # capture safely
./scan-privacy.sh                # check before pushing
```

Redaction is display-only and keeps the shape: `172.16.x.x`, `AP <ssid>`, `item 1`. The
panel still knows the real values and still acts on them. `scan-privacy.sh` reads the working
tree, **the whole git history**, the commit identities and any built `.deb`, and reports the
byte count it read, because a scan that matched nothing and a scan that read nothing look the
same otherwise.

## Hardware status

The CardputerZero is here and every screen has been exercised on it.

**Confirmed on the device:**

- it boots arm64 and the panel runs from APPLaunch
- first-run onboarding completes and the device is operational from a fresh install
- the on-device UI is checked by an input-and-framebuffer harness, not by eye — keys are
  injected and the screen is pixel-diffed (see `tools/device-e2e`)
- dwc2 enters **device mode** with the physical switch on **Slave**, and the USB gadget
  **enumerates** on an attached host off the **right-side USB-C**: the host brings up the
  gadget's RNDIS/CDC-ECM network interface and takes a DHCP lease (`172.16.0.2`, device at
  `172.16.0.1`), so the host can reach the device directly over the cable
- all eight pages render and all CRUD operations (deploy, delete, pin to boot, stop)
  complete against the live P4wnP1 service
- cursor-lock during confirm bands: pressing arrow keys while a destructive action is pending
  does not move the cursor, preventing wrong-item deletion
- Wi-Fi AP mode shows the QR code and credentials; a phone joins and reaches the web console

**Still open:**

- a host actually *executing* a typed payload — the gadget enumerates and HID is composed,
  but end-to-end keystroke delivery into a host application has not been captured yet
- the endpoint budget — 7 is the Pi Zero W figure and the CM0 may differ, so the panel shows
  it as the budget it is assuming, not a measured ceiling

[HARDWARE.md](HARDWARE.md) is the bring-up checklist: ordered so that nothing destructive
happens until a dry run has said what it would do, with the expected output at each step and
a table to fill in as each line is retired.

[PLAN.md](PLAN.md) splits the remaining work into what can be finished without the device and
what cannot.

## Building

```bash
./run-tests.sh      # twenty-two host suites, none needing hardware
./build-deb.sh      # the arm64 .deb, built natively in a Debian container
./test-install.sh   # install it, inspect it, remove it, purge it
./test-hostile.sh   # the panel, under sanitizers, against an engine that misbehaves
```

| suite | what it pins |
|---|---|
| `test_contrast` | every text pairing against WCAG AA, in both themes |
| `test_redact` | that a published screenshot cannot carry your SSID or addresses |
| `test_gadget_budget` | the endpoint arithmetic and cursor behaviour |
| `test_network_custody` | the borrow-and-return decision, over every input |
| `test_custody_runtime` | that it survives a refused stop, a failed restore and no systemd at all |
| `test_status_parse` | the service's reply shapes |
| `test_freshness` | that a reading is never shown as current once it stops being so |
| `test_catalog` | stored items and jobs, and that "none" never masquerades as "could not ask" |
| `test_rpc_integration` | the real client against `fake_service.py`, on a TCP port and again over a unix socket; and that a listener which is not the engine is sent nothing |
| `test_socket_trust` | which socket is the engine's: who owns it and its folders, who is listening, and that a missing socket never means "use the port" |
| `test_keymap` | that every evdev code maps to the correct LVGL key |
| `test_application_config` | TOML load/save round-trip for panel preferences |
| `test_creds_source` | token and credential file parsing |
| `test_qr_payload` | WPA QR format correctness for Wi-Fi join codes |
| `test_script_names` | that payload paths are joined correctly for the engine |
| `test_usb_link` | USB link state detection from gadget sysfs |
| `test_mirror_queue` | that a remote panel busy pressing keys still answers: at most 16 keys accepted and not yet pressed, one pass of presses bounded in time, and a frame that waits half a second at most for the keys sent before it |
| `test_child_proc` | that the sudo password is wiped once handed over, and that the installer's helper cannot flood the panel |

**The panel checks who it is talking to.** Port 8000 is unprivileged: while the engine is down,
any program on the device can hold it and answer as the engine. From engine 0.9.5 the panel
does not use that port. The engine listens on a unix socket in a folder only root can write,
and before each call the panel checks that the socket and its folders are root's and asks the
kernel who is listening. Only then is the request, and the token in it, written. If that
engine's socket is missing or fails a check, the panel talks to nothing and says so; it does
not fall back to the port, because the socket is missing exactly when the port can be
somebody else's. An engine older than 0.9.5 has no socket and is still reached on port 8000;
Status then reads `127.0.0.1:8000, not verified`, and the Update card offers the newer engine.

What this does not cover: a program running as the same user as the panel. It can read the
panel's token, draw on the screen and drive the mirror socket, with or without the engine's
socket. The web console and the engine's command-line client still use their ports as before.

**The panel treats what it reads as hostile.** Checking who answers does not make the answer
well-formed, and an old engine is still reached on a port anything can hold. Every reply is
therefore bounded before it reaches a screen: text to 256 bytes, lists to 1024 entries, nesting to 24
levels, names to what a file name can be. `./test-hostile.sh` builds the whole panel with
AddressSanitizer and UBSan and walks its pages with random keys while a stand-in engine sends
wrong types, megabyte strings and broken transport, on a TCP port and again behind the unix
socket; it puts a stand-in that is not the engine on the socket and on port 8000 and counts
what the panel sends it, which must be nothing; and it does the same kind of thing to the
mirror socket and to the installer's helper. A pass means no memory error, crash or hang on the inputs tried. It
is a test, not a proof.

The simulator runs on macOS and Linux:

```bash
cmake --preset darwin-arm64 && cmake --build --preset darwin-arm64-dbg
./build/darwin-arm64/Debug/p4wnp1_panel
```

`P4WNP1_API` and `P4WNP1_TOKEN` point the panel at a service; `app/tests/fake_service.py`
stands in for one while there is no device. `P4WNP1_API` takes a URL, or `unix:/path/api.sock`
for a stand-in on a unix socket (`fake_service.py --unix`), in which case `P4WNP1_ENGINE_UID`
says which account that stand-in runs as. These are read by the simulator and the tests only:
the device build compiles them out, so nothing in the panel's environment can say where the
engine is.

**The screenshots in this README were made by pressing the keys, not by faking the state they
produce.** `P4WNP1_KEYS=down,enter,y` replays keystrokes through the same handler a real
keypress goes through, so a capture is evidence about the wiring and not only the drawing.
`P4WNP1_PAGE`, `P4WNP1_ACTION`, `P4WNP1_DEPLOY_STATE` and `P4WNP1_SHOT` select the screen,
the pending question, the band state and when to capture.

**No cross toolchain is needed.** On Apple Silicon the container is already aarch64 Linux, so
its root is a valid sysroot and `-DCM0_SDK_ROOT=/` satisfies the CM0 branch of the build.

## Publishing to the CardputerZero store

```bash
./check-store-manifest.py   # the store's policy, checked before anything uploads
```

The manifest passes, and the package passes the store's own `install_path_policy.py` with
zero rejected paths — [STORE.md](STORE.md) records every check, with the workflow lines that
enforce them.

The panel runs on a real device and the manifest passes all checks. Per
[AppBuilder's policy](https://github.com/CardputerZero/AppBuilder/blob/main/docs/APP_BUILDER_JSON.md),
a new app is not auto-merged — a short video of it running *on a real device* has to be
posted in the packages PR before a maintainer merges it. Version updates merge on validation
alone.

Two things worth knowing if you scaffold your own app from the Template: it ships a **100×100**
icon where the store requires **128–512**, so a fresh scaffold fails that check until the icon
is replaced; and the manifest's version and the CMake project version are written in two
places with nothing holding them together, so `check-store-manifest.py` here asserts they
match after they silently drifted apart once.

## Licence

GPL-3.0-only, as a work built to drive GPL-3.0 software. Scaffolded from
[CardputerZero/Template](https://github.com/CardputerZero/Template), whose MIT notice is kept
in [app/NOTICE](app/NOTICE) for the parts that came from it.

Repo art is generated by [`tools_gen_banner.py`](tools_gen_banner.py) from the real 320×170
framebuffers in `app/screenshot/`, scaled by an integer factor only.
