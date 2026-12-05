#!/bin/bash
# Read-only report on how the Cardputer Zero's one USB controller is set up:
# host or device, what decides it, and what is attached. Changes nothing.
#   ssh -t <user>@<device> 'sudo bash -s' < tools/usb-diag.sh   (or copy it over and sudo run it)
udc=/sys/class/udc
echo "== kernel";      uname -r
echo "== config.txt (usb lines and sections)"
grep -n -i -E 'dwc|otg|usb|^\[' /boot/firmware/config.txt 2>/dev/null
echo "== cmdline";     grep -o -E 'modules-load=[^ ]*|dwc[^ ]*' /boot/firmware/cmdline.txt 2>/dev/null
echo "== device tree node for the controller"
for n in /proc/device-tree/soc/usb@7e980000 /proc/device-tree/soc/usb@*; do
  [ -d "$n" ] || continue
  for f in compatible dr_mode status usb-role-switch g-np-tx-fifo-size; do
    [ -e "$n/$f" ] && printf '  %s: %s\n' "$f" "$(tr '\0' ' ' < "$n/$f")"
  done
  break
done
echo "== udc";         for s in $udc/*/state; do echo "  $s: $(cat "$s")"; done
echo "== usb_role";    ls /sys/class/usb_role/ 2>&1; for r in /sys/class/usb_role/*/role; do [ -e "$r" ] && echo "  $r: $(cat "$r")"; done
echo "== dwc2 debugfs"
d=$(ls -d /sys/kernel/debug/usb/*.usb 2>/dev/null | head -1)
if [ -n "$d" ]; then
  ls "$d"
  for f in dr_mode mode regdump; do
    [ -e "$d/$f" ] || continue
    if [ "$f" = regdump ]; then grep -E 'GOTGCTL|GUSBCFG|GINTSTS|HPRT0|DCFG|DCTL|DSTS' "$d/$f"
    else echo "  $f: $(cat "$d/$f")"; fi
  done
fi
echo "== modules";     lsmod | grep -E 'dwc2|libcomposite|usb_f|dwc_otg' || echo "  none"
echo "== gadget";      for g in /sys/kernel/config/usb_gadget/*; do [ -d "$g" ] && echo "  $g UDC=[$(cat "$g/UDC")]"; done
echo "== attached to the host side"
for dev in /sys/bus/usb/devices/[0-9]-[0-9]*; do
  [ -e "$dev/idVendor" ] && echo "  ${dev##*/} $(cat "$dev/idVendor"):$(cat "$dev/idProduct") $(cat "$dev/product" 2>/dev/null)"
done
echo "== gpio lines that might steer a USB switch"
if command -v gpioinfo >/dev/null; then gpioinfo 2>/dev/null | grep -i -E 'usb|otg|vbus|host|slave|mux|sel|hub' || echo "  none named"
else grep -i -E 'usb|otg|vbus|host|slave|mux|sel|hub' /sys/kernel/debug/gpio 2>/dev/null || echo "  none named"; fi
echo "== dmesg (dwc2 / usb role)"
dmesg 2>/dev/null | grep -i -E 'dwc2|otg|usb_role|gadget|udc|mode mismatch|id pin' | tail -25
echo "== done"
