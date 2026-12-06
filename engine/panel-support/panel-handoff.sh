#!/bin/sh
# p4wnp1-panel handoff: run as root by p4wnp1_panel-handoff.service, triggered
# at boot and whenever the engine rotates its token. Shipped by p4wnp1-aloa (the
# engine) as /usr/lib/p4wnp1-aloa/panel-handoff: the panel package runs nothing
# as root, which the CardputerZero store requires.
#
# It does three things, for every panel user on the box (so it works on any
# CardputerZero image whatever the account is named -- no hardcoded "at0m"):
#
#   1. TOKEN SYNC. The engine's PANEL token at /run/p4wnp1/panel.token is
#      root-only; the panel runs unprivileged and cannot read it. (Not
#      local.token: that one can do everything the console can, including
#      run bash as root, and a copy in a user's home made every program
#      running as that user root without a password. The panel token reaches
#      only the RPCs the panel makes; see the engine's auth/panelcred.go.) Mirror it to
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
#      firstrun-ack, the user has seen the creds. The user's own copy and the
#      marker are removed, then root shreds every path the handoff file lists
#      in an `erase=` line and the handoff file itself. The per-device Wi-Fi
#      key is deliberately NOT in that list, so Wi-Fi stays recoverable; the
#      admin password is, by the engine's design, gone after this.
#
# WHO IS A PANEL USER
#
#   A member of the `sudo` group with a home under /home -- the same group the
#   polkit rule trusts to start the panel's units. The token is the engine's
#   full admin API, which is root in all but name, and the first-run password
#   is the admin login. This used to go to EVERY account with uid 1000-59999,
#   so any local login could read both, and could also acknowledge, erasing a
#   password the owner had not seen yet.
#
# ROOT NEVER TOUCHES A USER'S FILES
#
#   ~/.config/p4wnp1_panel belongs to the user, so everything in it can be a
#   symlink or a FIFO the user put there. This script used to work on those
#   paths as root: `shred -u firstrun-creds` followed a link to /etc/shadow
#   and shredded it, `install ... token` through a symlinked directory planted
#   a user-owned file in /etc/cron.daily, and `cmp` on a FIFO hung the unit for
#   every user. Now each per-user step runs AS THAT USER (runuser), with the
#   root-only bytes fed in on stdin, so a link can only reach what the user
#   could already write. Root itself only ever shreds root-owned paths. Each
#   step has a timeout, so one user's FIFO cannot stall anyone else.
#
# Best-effort throughout: a missing file or a user without the config dir is not
# an error, and nothing here ever fails the unit.

TOKEN=/run/p4wnp1/panel.token
CREDS=/var/lib/p4wnp1/firstboot-creds
PANEL_GROUP=sudo

# Only for paths root owns: the handoff file and the erase= list in it, which
# root wrote. A symlink is unlinked, never followed.
shred_or_rm() {
    if [ -L "$1" ]; then rm -f -- "$1"; return 0; fi
    [ -e "$1" ] || return 0
    shred -u -- "$1" 2>/dev/null || rm -f -- "$1"
}

# What runs as the user. $1 is the step, $2 the user's home. It is a fixed
# string: nothing from root's side is interpolated into it, and the only data
# it gets is on stdin. umask 077 means every file it makes is 0600 from birth.
# A temp file plus a rename inside the user's own directory, so the panel
# never reads a half-written token.
USER_STEP='
umask 077
PATH=/usr/sbin:/usr/bin:/sbin:/bin
home="$2"
d="$home/.config/p4wnp1_panel"
drop() {   # remove one of our files; never write through a link or a FIFO
    if [ -f "$1" ] && [ ! -L "$1" ]; then
        shred -u -- "$1" 2>/dev/null || rm -f -- "$1"
    else
        rm -f -- "$1"
    fi
}
mkcfg() {
    [ -d "$home/.config" ] || mkdir -m 755 "$home/.config" 2>/dev/null
    [ -d "$d" ] || mkdir -m 700 "$d" 2>/dev/null
    [ -d "$d" ]
}
case "$1" in
  token)   # stdin: the engine token
    mkcfg || exit 1
    t=$(mktemp "$d/.token.XXXXXX") || exit 1
    cat > "$t" || { rm -f -- "$t"; exit 1; }
    # Only when it changed, to spare the card a write on every run.
    if [ -f "$d/token" ] && [ ! -L "$d/token" ] && cmp -s -- "$t" "$d/token"; then
        rm -f -- "$t"
    else
        mv -fT -- "$t" "$d/token" || { rm -f -- "$t"; exit 1; }
    fi ;;
  creds)   # stdin: the first-run creds, minus the erase= lines
    mkcfg || exit 1
    # Never clobber a copy the panel may be reading.
    [ -e "$d/firstrun-creds" ] || [ -L "$d/firstrun-creds" ] && exit 0
    t=$(mktemp "$d/.firstrun-creds.XXXXXX") || exit 1
    cat > "$t" || { rm -f -- "$t"; exit 1; }
    # ln refuses an existing name, so a copy that appeared meanwhile wins.
    ln -- "$t" "$d/firstrun-creds" 2>/dev/null
    rm -f -- "$t" ;;
  ack)     # exit 0 only if the user acknowledged; clean their side up
    [ -e "$d/firstrun-ack" ] || [ -L "$d/firstrun-ack" ] || exit 1
    drop "$d/firstrun-creds"
    rm -f -- "$d/firstrun-ack"
    exit 0 ;;
  forget)  # the original is gone: a copy left behind is stale plaintext
    drop "$d/firstrun-creds" ;;
esac
exit 0
'

# as_user USER HOME STEP: run one step of USER_STEP as USER, stdin passed on.
# runuser -u execs the command directly (no login shell, no password). The
# timeout bounds anything the user's files could make it wait on.
as_user() {
    timeout -k 3 15 runuser -u "$1" -- /bin/sh -c "$USER_STEP" p4wnp1-handoff "$3" "$2"
}

# Run the handoff the moment the panel writes $1 (a user's firstrun-ack). A
# transient path unit on the LITERAL path: the static .path unit cannot watch
# per-user paths (a glob gets inotify only on its fixed prefix, /home). Armed on
# every run while creds wait, because transient units do not survive a reboot;
# when it is already armed systemd-run refuses the duplicate name, which is
# fine. Once the handoff deletes the marker the watch idles harmlessly.
arm_ack_watch() {
    command -v systemd-run >/dev/null 2>&1 || return 0
    unit="p4wnp1_panel-ack-$(systemd-escape -- "$2" 2>/dev/null || echo "$2")"
    systemd-run --quiet --collect --unit="$unit" \
        --path-property="PathExists=$1" \
        --description="P4wnP1 panel: erase first-run creds on acknowledgement ($2)" \
        /usr/lib/p4wnp1-aloa/panel-handoff >/dev/null 2>&1 || true
}

# user:home for every panel user (see WHO IS A PANEL USER).
panel_users() {
    getent passwd | awk -F: '$3 >= 1000 && $3 < 60000 && $6 ~ /^\/home\// { print $1 ":" $6 }' |
    while IFS=: read -r user home; do
        [ -n "$user" ] && [ -d "$home" ] || continue
        id -nG "$user" 2>/dev/null | tr ' ' '\n' | grep -qx "$PANEL_GROUP" || continue
        printf '%s:%s\n' "$user" "$home"
    done
}
USERS="$(panel_users)"
# One entry per line; a home may contain spaces, and nothing here is a glob.
IFS='
'
set -f

# 3. Acknowledgement first, so an ack in the same run as a lingering handoff
#    file erases rather than re-copies. Any one panel user's ack is the owner
#    having seen the password, so the root original goes.
acked=0
for entry in $USERS; do
    if as_user "${entry%%:*}" "${entry#*:}" ack </dev/null; then
        acked=1
    fi
done
if [ "$acked" = 1 ] && [ -f "$CREDS" ] && [ ! -L "$CREDS" ]; then
    while IFS= read -r line; do
        case "$line" in
            erase=*) shred_or_rm "${line#erase=}" ;;
        esac
    done < "$CREDS"
    shred_or_rm "$CREDS"
fi

for entry in $USERS; do
    user="${entry%%:*}"; home="${entry#*:}"

    # 1. Token sync.
    if [ -s "$TOKEN" ]; then
        as_user "$user" "$home" token < "$TOKEN" || true
    fi

    # 2. First-run creds copy-down, or, once the original is gone, removal of
    #    any copy another user's acknowledgement left behind.
    if [ -f "$CREDS" ]; then
        sed '/^erase=/d' "$CREDS" | as_user "$user" "$home" creds || true
        # Erase straight after the acknowledgement, not at the next boot.
        arm_ack_watch "$home/.config/p4wnp1_panel/firstrun-ack" "$user"
    else
        as_user "$user" "$home" forget </dev/null || true
    fi
done

exit 0
