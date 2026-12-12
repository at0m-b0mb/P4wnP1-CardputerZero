# p4wnp1-aloa — the engine, as a Debian package

`p4wnp1-panel` is the face. This is the thing behind it: the P4wnP1 A.L.O.A.
service, CLI, payload tree, keymaps, web console and systemd units, installable
with `apt` and removable without a trace.

Two packages, deliberately:

| | |
|---|---|
| `p4wnp1-aloa` | the engine — service on `:8000`, USB gadget, HID, DuckyScript |
| `p4wnp1-panel` | the 320x170 on-device front-end that talks to it |

The panel runs without the engine (it will tell you the service is not
answering) and the engine runs without the panel (drive it from the web console
or the CLI). Install both for a device that does the whole job from its own
screen.

```bash
sudo apt install ./p4wnp1-aloa_0.9.0_arm64.deb ./p4wnp1-panel_0.5.0_rev1_arm64.deb
sudo reboot            # USB gadget mode needs dtoverlay=dwc2 and a UDC
```

## What it does to your device, in full

**Networking: nothing, until you arm a mode.**

This is the whole reason the package exists rather than `install.sh`. Upstream's
installer runs `systemctl disable NetworkManager` at install time, and the
CardputerZero's own LaunchWizard and Settings pages depend on NetworkManager —
so installing P4wnP1 the upstream way breaks the device's networking UI. The
postinst here changes no network service state at all. The panel stops
NetworkManager when a network mode is **armed** and starts it again on
**disarm**, on crash, and on removal of either package.

**Files**

| path | what | survives removal? |
|---|---|---|
| `/usr/local/bin/P4wnP1_service`, `_cli`, `p4wnp1-hashpw` (and `p4wnp1-update`, only from a bundle whose updater refuses package installs) | binaries | no |
| `/usr/share/p4wnp1-aloa/payload/` | pristine shipped content | no |
| `/usr/lib/systemd/system/P4wnP1.service`, `p4wnp1-firstboot.service` | units | no |
| `/var/lib/p4wnp1/` | **your** live tree: `store/`, `ums/`, payloads you wrote | **yes** — only `apt purge` removes it |
| `/usr/local/P4wnP1` | symlink to `/var/lib/p4wnp1` | no (the link goes, the data stays) |
| `/etc/p4wnp1/auth.json`, `generated-ap.psk`, `generated-bt.pin` | per-device secrets made on first boot and by the engine, 0600 | yes, unless purged |
| `/usr/lib/p4wnp1-aloa/panel-handoff`, `share-hotspot` | the panel's root helpers | no |
| `/usr/lib/systemd/system/p4wnp1_panel-handoff.{path,service}`, `p4wnp1_panel-sharehotspot.service` | the panel's root units | no |
| `/usr/lib/systemd/user/p4wnp1_panel.service`, `p4wnp1_panel-gate.{service,timer}` | panel auto-start at login | no |
| `/usr/lib/p4wnp1-aloa/panel-gate` | runs as the user at login, before the launcher draws: opens the panel instead of it when the engine answers and ends the boot splash once the panel has drawn, otherwise leaves the launcher | no |
| `/usr/lib/NetworkManager/conf.d/90-p4wnp1-unmanaged.conf` | keeps NetworkManager off the interfaces P4wnP1 runs (`uap0`, `usb0`, `usb1`, `usbeth`, `bteth`), so it keeps running for `wlan0` | no |
| `/usr/share/polkit-1/rules.d/60-p4wnp1-panel.rules` | lets the `sudo` group start/stop the hotspot unit and NetworkManager, start the two sharing settings and Uninstall, and stop the boot splash (`fb_load.service`), nothing else | no |
| `/usr/lib/systemd/system/P4wnP1.service.d/50-p4wnp1-panel-handoff.conf` | re-runs the handoff on every engine start (each start mints a new token) | no |
| `/usr/lib/tmpfiles.d/p4wnp1-panel.conf` | `/run/p4wnp1-panel`, where the panel records a NetworkManager borrow | no |
| `/usr/lib/p4wnp1-aloa/api-socket` | a one-line marker: this engine answers local callers on `/run/p4wnp1-engine/api.sock`. While it is there the panel never asks port 8000 | no |
| `/run/p4wnp1-engine/api.sock` | made by the running engine, in a directory only root can write (see below) | no (gone whenever the engine stops) |

**How the panel and the hotspot helper know they are talking to the engine.**
The web console is on port 8000, and so, once, were they. That port is
unprivileged: while the engine is down, any program on the device can hold it
and answer in the engine's place, and what it answered became the hotspot's
name and key, or the join code on the panel. From engine 0.9.5 the JSON API
also listens on `/run/p4wnp1-engine/api.sock`, in a directory the engine makes,
owned by root and writable by nobody else. A caller checks that with `lstat`
before it connects, and asks the kernel who is listening (`SO_PEERCRED`) before
it sends its token. The hotspot helper asks there and nowhere else. The gate
asks there, and on port 8000 only when no socket exists. Port 8000 itself is
unchanged: the console, the CLI and older panels use it as before.

**Why the panel's root half is in this package.** `p4wnp1-panel` goes through the
CardputerZero app store, whose validator refuses any package that ships a root
system unit or writes outside its own directories. So since 0.9.0-1 everything
the panel needs done as root ships here, under the same unit names it always had
(`Replaces`/`Breaks: p4wnp1-panel (<< 0.9.0)` hands the files over on upgrade),
and the panel runs entirely as the launcher's user. The one config reload this
postinst does, `nmcli general reload conf`, re-reads the `uap0` drop-in; it is
not a restart and changes no running connection.

On upgrade, shipped directories (`keymaps`, `www`, `helper`, `legacy`) are
**replaced** and `scripts`/`HIDScripts` are **merged**, so payloads you wrote
are left alone. `store/` and `ums/` are never touched. That is the same rule
`p4wnp1-update` follows, for the same reason.

**Credentials are per-device.** No shared default ever ships. The web
console's admin password is generated on first boot (after the reboot) and
shown once on the panel's setup walkthrough; root can read it in
`/root/INITIAL_CREDENTIALS.txt`. The Wi-Fi key is the engine's own per-device
key: the panel's Network page and the web console's WiFi page show it, and
root can read `/etc/p4wnp1/generated-ap.psk` once the engine has made it.
Earlier builds also wrote a random SSID and passphrase to
`/etc/p4wnp1/initial.conf`; the engine never used them, so that file is no
longer generated (one you wrote yourself is left alone).

`apt purge p4wnp1-aloa` removes all of those, the first-boot report in
`/root`, any snapshots `p4wnp1-update` took, and the token and unacknowledged
first-run password the handoff copied into each user's
`~/.config/p4wnp1_panel/` (removed as that user, never as root).

**Updates come from apt.** `p4wnp1-update` refuses to run on a package install:
it copies units into `/etc/systemd/system`, where they would shadow this
package's forever and survive a purge.

**The panel's helpers serve the `sudo` group only.** The token handoff, the
first-run password and panel auto-start go to members of `sudo`, the group the
polkit rule trusts; any other login gets none of them.

## Why it installs into `/usr/local`

Debian policy says packages should not, and this one does. Fourteen shipped
files hardcode those paths — `common/globals.go` sets
`PATH_ROOT = "/usr/local/P4wnP1"`, both units `ExecStart=/usr/local/bin/...`,
and the healthcheck, firstboot and updater scripts all look there. Relocating
would mean patching a tested engine on its way into a package, at the one point
in the pipeline where nothing re-tests it.

The compromise: binaries in `/usr/local/bin`, and the writable tree in
`/var/lib/p4wnp1` with `/usr/local/P4wnP1` as a symlink. Hardcoded paths
resolve, and state lives where state belongs.

## Built from the released update bundle

```bash
./engine/build-engine-deb.sh --version v0.9.0
./engine/build-engine-deb.sh --bundle ../../P4wnP1_aloa/image/out/P4wnP1-ALOA-v0.9.0-update-arm64.tar.xz
```

The `.deb` is packed from the same `-update-arm64.tar.xz` that
`p4wnp1-update` installs, so an apt install and an in-place update cannot drift
apart and there is no second definition of what P4wnP1 consists of.

Note that **v0.8.0 and earlier shipped no update bundle at all** — images only —
so `--version` has nothing to fetch for those tags. v0.9.0 is the first release
with both architectures' bundles attached.

## Not verified on hardware

Consistent with the rest of this repository, and the list is short because the
package is new:

- **Nothing here has run on a CardputerZero.** The layout, maintainer scripts
  and seeding logic are tested by building the package and running
  `dpkg --install` / `--remove` / `--purge` in a Debian trixie arm64 container,
  which is a real `dpkg` doing real work — but it is not the device.
- **USB gadget mode on a CM0 is unconfirmed.** `dtoverlay=dwc2` is present in
  the stock image's `[all]` section with no `dr_mode`, so it should default to
  OTG, and there is a physical Host/Slave switch whose software visibility is
  unknown.
- **This would be the first arm64 boot this engine has ever had.** The P4wnP1
  arm64 images have never been booted on any board.
