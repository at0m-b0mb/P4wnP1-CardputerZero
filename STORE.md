# Publishing to the CardputerZero app store

Everything here was read out of the store's own repositories and workflow code on
2026-11-25, not from a summary. Where a policy is enforced, the enforcing line is cited.

## The short version

The device has arrived and the panel runs on it. From 0.9.0 the package passes every check
the store's own validator runs (re-run below). A first release still needs a human review and
a video of the app on the device.

## Two channels, same checks

| | `czdev publish` (CLI) | `dev.cardputer.cc` (web) |
|---|---|---|
| where the `.deb` lands first | a Release in **your own fork** of `CardputerZero/packages` | the official `staging` Release, name-prefixed with your login |
| size limit | 2 GiB per asset | 80 MB by default |
| then | opens a PR touching only `pool/main/` | a trusted workflow opens the PR |
| validation | `validate-pr.yml`, read-only sandbox | the same policy scripts |
| **first release** | **human review + device demo** | **human review + device demo** |
| later updates | auto-merged once checks pass | auto-merged once checks pass |

Both channels share `install_path_policy.py`, so a rejection reads identically either way.

### The first-release gate is in the code, not just the docs

`CardputerZero/packages/.github/workflows/validate-pr.yml:316`

> First release of a new package name is gated on a human: the privileged stage re-derives
> this on its own and will not auto-merge

`validate-pr-comment.yml:99`

> the first release of a new package name stays open until a maintainer has watched the demo
> video and merges by hand

The dev-portal README says automated review merges with no human intervention. That is true
of **updates**. It is not true of a new package name.

## Package-name ownership is first-come-first-served

From the portal README and `validate-pr.yml:55`: ownership is claimed by whoever submits a
package name first, recorded as `uploaded_by` (a GitHub login). Afterwards only that account
or an admin can update or withdraw it. The `.deb`'s `Maintainer` email is *not* matched
against the GitHub account.

So `p4wnp1-panel` is unclaimed until someone submits it.

## The rule that reshaped the package

`validate-package-pr.sh` (re-read 2026-12-05) rejects any `.deb` that ships a systemd
**system** unit running as root, i.e. with no `User=`. "Apps must NOT run as root." Up to
0.8.0 the panel shipped three: the token/first-run handoff, the sharing hotspot and a
(disabled) root copy of the panel. The install-path policy also refuses `/usr/libexec/**`,
`/usr/lib/systemd/user/**` and `/usr/lib/NetworkManager/**`.

So from 0.9.0 the panel's privileged half ships in `p4wnp1-aloa`, the engine package, which
never goes through the store. The store package is now a binary, a launch wrapper in
`/usr/lib/p4wnp1_panel/`, a `.desktop`, data, a conffile and maintainer scripts that only
enable the engine's units when they are present. The panel runs as the launcher's user and
starts or stops the hotspot through a polkit rule the engine ships (the same shape as
APPLaunch's own `60-applaunch-updater.rules`).

## What has been checked, with the store's own scripts

Run against `app/dist/P4wnP1_0.9.3_rev1_arm64.deb` (2026-12-06, with the store's scripts as
of that day):

| check | result |
|---|---|
| `install_path_policy.py` | **0 rejected install paths** |
| root systemd system units | none: the package ships no units at all |
| maintainer-script dangerous patterns (the validator's regex) | none |
| setuid / setgid files, device nodes | none |
| `.desktop` | `usr/share/APPLaunch/applications/p4wnp1_panel.desktop` |
| architecture | `arm64` |
| `app-builder.json` | passes `./check-store-manifest.py`, version matches the build |

Reproduce, reading the policy straight from the store repository:

```bash
gh api repos/CardputerZero/packages/contents/.github/scripts/install_path_policy.py --jq .content | base64 -d > /tmp/install_path_policy.py
python3 -I /tmp/install_path_policy.py p4wnp1-panel app/dist/P4wnP1_0.9.3_rev1_arm64.deb /tmp/bad.txt
test -s /tmp/bad.txt && cat /tmp/bad.txt || echo "no rejected paths"
```

## Getting the engine onto a store user's device (built in 0.9.1)

The store installs exactly one `.deb`: its package helper runs `dpkg --install`, falling back to
`apt-get install ./file.deb` only to pull missing `Depends` from the Debian/Raspberry Pi
sources. It never runs `apt-get update`, has no store apt source on the device and no field
for "also install this other store package". And the store's own rules reject what the engine
has to ship (root system units, a polkit rule, NetworkManager config).

So the store package **carries the engine `.deb` as data** and installs it only when the owner
asks:

- `/usr/share/p4wnp1_panel/engine/p4wnp1-aloa.deb` and `engine.manifest` (package, version,
  sha256, size, depends), written by `build-deb.sh` from the engine release it bundles.
- On launch with no engine (or an older one), the panel shows a setup card instead of an
  error: every package the engine needs, which are already on the device and which will be
  added; Enter; the owner's password, masked; a progress bar fed by apt's status pipe; then
  done, "restart to finish", or one plain reason and Try again.
- The password goes once, on stdin, to `sudo -S -k -p "" -- /usr/lib/p4wnp1_panel/install-engine`
  and is wiped from memory after. It is never written anywhere.
- `install-engine` takes no arguments that pick a file. It installs only the bundled file at a
  fixed path, and only if its SHA-256 matches the manifest. It runs `apt-get update` only when a
  dependency is missing, finishes an interrupted dpkg run first, waits up to two minutes for
  another install's lock, and logs to `/var/log/p4wnp1_panel-engine-install.log`.
- It never downgrades: an engine newer than the bundled one is left alone.

The checks that matter for the store all still pass: no root unit in the package, every path
inside the policy, maintainer scripts free of the grepped patterns. The store does not look
inside a nested `.deb`, so this has to be **disclosed**, not discovered. The PR text:

> P4wnP1 is the screen for the P4wnP1 A.L.O.A. engine (USB gadget, Wi-Fi, web console), which
> runs as root and so cannot be a store package. This package carries the engine's released
> `.deb` (from https://github.com/at0m-b0mb/P4wnP1_aloa/releases) as data and installs nothing
> by itself. On first launch it lists every package the engine needs and asks before
> installing; the owner types their password, which goes once to `sudo -S` and is never stored.
> The root helper installs only that bundled file, after checking its SHA-256. The engine adds
> root services: `P4wnP1.service` (starts at boot), a first-run credential handoff, and a
> polkit rule letting the `sudo` group start/stop the sharing hotspot and stop the image's boot
> splash (`fb_load.service`, so auto-start can show the panel). System > Uninstall
> P4wnP1 removes both. Happy to change the delivery if you prefer another shape.

Fallback if the maintainers refuse it: Mountable-style. Ship the engine inside the store package
and start it as a transient root unit (`systemd-run --unit=...`) after the same password prompt.
That loses boot-time start and the root handoff units, so do it only if the above is refused.

## Submitting

1. Record a short video of the panel running on the device. A phone recording is fine.
2. Submit:

```bash
czdev login
cd app    # czdev reads app-builder.json, the screenshots and the icon from here
czdev publish --deb dist/P4wnP1_0.9.5_rev1_arm64.deb
```

3. Post the video in the PR it opens, and wait for a maintainer.

The panel without the engine says the service is not answering, so the PR should say plainly
that it is the face for `p4wnp1-aloa`, installed from this repository's releases.

## Afterwards

Version updates merge on validation alone, so the second release onwards is
`./build-deb.sh && czdev publish`. An app keeps only its highest Debian version in the store;
the publish PR removes older manifests in the same change.
