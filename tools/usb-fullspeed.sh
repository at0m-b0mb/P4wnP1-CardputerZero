#!/bin/bash
# Re-attach the P4wnP1 gadget at full speed (12 Mbit/s) instead of high speed.
#
# Why: hosts got as far as "new device is high-speed" / "new address 1" and
# then stalled, with a Mac and an iPhone alike. Stalling straight after the
# address is the classic sign of a marginal high-speed link; full speed is far
# more tolerant and is still plenty for a keyboard.
#
# Reversible: deploying from the panel's Cable page rebuilds the gadget at the
# default speed. Run as root, with the target computer plugged into the
# RIGHT-side USB-C and the switch on Slave.
set -u
g=$(ls -d /sys/kernel/config/usb_gadget/*/ 2>/dev/null | head -1); g=${g%/}
udc=$(ls /sys/class/udc 2>/dev/null | head -1)
[ -n "$g" ] && [ -n "$udc" ] || { echo "no gadget or no UDC: deploy from the Cable page first"; exit 1; }

echo "before: state=$(cat "/sys/class/udc/$udc/state")  speed=$(cat "$g/max_speed" 2>/dev/null)"

echo "" > "$g/UDC"
sleep 1
echo full-speed > "$g/max_speed"
echo "$udc" > "$g/UDC"
echo "re-attached at $(cat "$g/max_speed"); waiting up to 20 s for the computer"

for _ in $(seq 1 20); do
  [ "$(cat "/sys/class/udc/$udc/state")" = configured ] && break
  sleep 1
done
echo "after:  state=$(cat "/sys/class/udc/$udc/state")"
echo "-- last USB messages"
dmesg | grep -v "Mode Mismatch" | grep -i -E "dwc2|gadget|udc|hid" | tail -10
