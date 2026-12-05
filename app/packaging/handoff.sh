#!/bin/sh
# p4wnp1-panel handoff: run as root by p4wnp1_panel-handoff.service, triggered
# at boot and whenever the engine rotates its token.
#
# It does three things, for every human login user on the box (so it works on
# any CardputerZero image whatever the account is named -- no hardcoded "at0m"):
#
#   1. TOKEN SYNC. The engine's bearer token at /run/p4wnp1/local.token is
#      root-only; the panel runs unprivileged and cannot read it. Mirror it to
#      ~user/.config/p4wnp1_panel/token (0600, owned by the user). This is the
#      durable fix for "No service" after a reboot -- the token the panel reads
#      is refreshed every time the engine rotates the real one. The token's
#      bytes are copied, never printed.
#
#   2. FIRST-RUN CREDS. On first boot the engine writes /var/lib/p4wnp1/
#      firstboot-creds (0600 root) for the panel. Copy it down to
#      ~user/.config/p4wnp1_panel/firstrun-creds (0600, owned by the user) so the
#      setup walkthrough can show it once. Never overwrite a copy already there.
#
#   3. ACKNOWLEDGEMENT. When the panel writes ~user/.config/p4wnp1_panel/
#      firstrun-ack, the user has seen the creds. Shred every path the handoff
#      file lists in an `erase=` line, then the handoff file itself and the
#      per-user copy, then the marker. The per-device Wi-Fi key is deliberately
#      NOT in that list, so Wi-Fi stays recoverable; the admin password is, by
#      the engine's design, gone after this.
#
# Best-effort throughout: a missing file or a user without the config dir is not
# an error, and nothing here ever fails the unit.

TOKEN=/run/p4wnp1/local.token
CREDS=/var/lib/p4wnp1/firstboot-creds

shred_or_rm() {
    [ -e "$1" ] || return 0
    shred -u "$1" 2>/dev/null || rm -f "$1"
}

# user:group:home for every human account with a real home directory.
getent passwd | awk -F: '$3 >= 1000 && $3 < 60000 && $6 ~ /^\/home\// { print $1 ":" $6 }' |
while IFS=: read -r user home; do
    [ -n "$user" ] && [ -d "$home" ] || continue
    grp="$(id -gn "$user" 2>/dev/null)"
    [ -n "$grp" ] || grp="$user"
    cfgdir="$home/.config/p4wnp1_panel"

    # The config dir must be owned by the user: the panel writes its own config
    # and the ack marker here, so it cannot be a root-owned directory.
    install -d -o "$user" -g "$grp" -m 755 "$home/.config" 2>/dev/null || true
    install -d -o "$user" -g "$grp" -m 700 "$cfgdir" 2>/dev/null || true

    # 1. Token sync (only when it actually changed, to avoid needless writes).
    if [ -r "$TOKEN" ]; then
        if ! cmp -s "$TOKEN" "$cfgdir/token" 2>/dev/null; then
            install -o "$user" -g "$grp" -m 600 "$TOKEN" "$cfgdir/token" 2>/dev/null || true
        fi
    fi

    # 3. Acknowledgement (checked before the copy, so an ack in the same run as a
    #    lingering handoff file still erases rather than re-copies).
    if [ -f "$cfgdir/firstrun-ack" ]; then
        if [ -f "$CREDS" ]; then
            while IFS= read -r line; do
                case "$line" in
                    erase=*) shred_or_rm "${line#erase=}" ;;
                esac
            done < "$CREDS"
            shred_or_rm "$CREDS"
        fi
        shred_or_rm "$cfgdir/firstrun-creds"
        rm -f "$cfgdir/firstrun-ack"
        continue
    fi

    # 2. First-run creds copy-down (never clobber a copy the panel may be reading).
    if [ -f "$CREDS" ] && [ ! -e "$cfgdir/firstrun-creds" ]; then
        install -o "$user" -g "$grp" -m 600 "$CREDS" "$cfgdir/firstrun-creds" 2>/dev/null || true
    fi
done

exit 0
