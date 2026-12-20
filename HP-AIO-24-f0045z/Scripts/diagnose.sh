#!/usr/bin/env bash
#
# Run on the HP AIO (Ventura) to capture what macOS sees of the parts that don't work yet, into one text file:
#   - Bluetooth: Intel 8087:0a2b behind the EHCI internal hub 0438:7900 (EHC1 GHUB port 3): does it enumerate,
#     did IntelBluetoothFirmware upload ibt-11-5, what bluetoothd makes of it
#   - Audio: AZAL 1022:157a (00:09.2) and the GPU's HDMI audio 1002:15b3 (00:01.1): which driver attached
#   - Touchscreen: Melfas 1fd2:6102 (USB HID, xHCI behind a Genesys hub): which HID objects exist, its report
#     descriptor
#   - CPU load: top processes and kernel_task
#   - CarrizoRed: whether dmesg still fills with per-frame "CarrizoRed: ->" trace lines
#
# Usage:   bash diagnose.sh
# Output:  ~/Desktop/aio-diagnose-YYYYMMDD-HHMM.txt   (copy it back with the USB stick or AirDrop)

set -uo pipefail
OUT="$HOME/Desktop/aio-diagnose-$(date +%Y%m%d-%H%M).txt"

sec() { printf '\n===== %s =====\n' "$1"; }

{
  sec "System"
  sw_vers; uname -a
  echo "uptime: $(uptime)"
  echo "boot-args: $(nvram boot-args 2>&1)"
  nvram bluetoothInternalControllerInfo bluetoothExternalDongleFailed 2>&1
  csrutil status 2>&1

  sec "kextstat (third-party + audio/BT/HID families)"
  kextstat 2>/dev/null | grep -v com.apple | sed 1d
  echo "--- VoodooHDA"
  kextstat 2>/dev/null | grep -i voodoo || echo "(VoodooHDA not loaded)"
  ioreg -r -c VoodooHDADevice -w0 2>/dev/null | grep -E '\+-o|IONameMatched|IOPCIMatch' | head
  kextstat 2>/dev/null | grep -i -E 'AppleHDA|IOAudio|Bluetooth|BTPatcher|IOHID|Multitouch' | awk '{print $6, $7}'

  sec "USB device tree"
  ioreg -p IOUSB -w0 -l 2>/dev/null | grep -E '\+-o |"idVendor"|"idProduct"|"USB Product Name"|"locationID"'

  sec "Bluetooth: USB device + firmware state"
  ioreg -l -w0 -r -c IOUSBHostDevice 2>/dev/null \
    | grep -E '^\s*\+-o |"idVendor"|"idProduct"|"USB Product Name"|"UsbConnector"|"fw_name"|"locationID"' \
    | grep -B2 -A6 -i -E 'Bluetooth|"idVendor" = 32903' || echo "(no Intel USB device: not enumerated)"
  ioreg -l -w0 2>/dev/null | grep -E '^\s*\+-o .*(IntelBluetooth|BluetoothHostController|IOBluetooth|BTPatcher)' | head -20
  system_profiler SPBluetoothDataType 2>&1 | head -40
  echo "--- bluetoothd log (last boot)"
  log show --last boot --style compact --predicate 'process == "bluetoothd"' 2>/dev/null \
    | grep -i -E 'error|fail|chipset|controller|dongle|transport|power' | head -60
  echo "--- kernel log (IntelBluetooth / BTPatcher / BlueToolFixup)"
  log show --last boot --style compact --predicate 'process == "kernel"' 2>/dev/null \
    | grep -i -E 'IntelBluetooth|IBT|BTPatcher|BlueToolFixup|bluetooth' | head -80

  sec "Audio: PCI devices and what attached"
  ioreg -w0 -r -n AZAL@9,2 2>/dev/null | head -30 || echo "(no AZAL)"
  ioreg -l -w0 -r -c IOPCIDevice 2>/dev/null \
    | grep -E '^\s*\+-o |"class-code"' | grep -B1 -E '<00030400>' | grep '+-o'
  ioreg -l -w0 2>/dev/null | grep -E '^\s*\+-o .*(VoodooHDA|AppleHDA|IOAudioEngine|IOAudioDevice)' | head -20
  system_profiler SPAudioDataType 2>&1 | head -40
  echo "--- kernel log (VoodooHDA)"
  log show --last boot --style compact --predicate 'process == "kernel"' 2>/dev/null \
    | grep -i -E 'voodoo|hda' | head -80

  sec "Touchscreen: Melfas 1fd2:6102"
  ioreg -l -w0 -r -c IOUSBHostDevice 2>/dev/null | grep -A60 -E '"idVendor" = 8146' | grep -E '\+-o|"idProduct"|"USB Product Name"' | head
  ioreg -l -w0 -r -c IOHIDInterface 2>/dev/null \
    | grep -E '^\s*\+-o |"VendorID"|"ProductID"|"PrimaryUsagePage"|"PrimaryUsage"|"ReportDescriptor"' \
    | grep -A6 -E '"VendorID" = 8146' || echo "(no IOHIDInterface for VID 0x1fd2)"
  ioreg -l -w0 2>/dev/null | grep -B2 -A12 -E '"VendorID" = 8146' | grep -E '\+-o|"IOClass"|"DeviceUsagePairs"' | head -20
  echo "--- MelfasTrackpad"
  kextstat 2>/dev/null | grep -i MelfasTrackpad || echo "(MelfasTrackpad not loaded)"
  ioreg -l -w0 -r -c MelfasTrackpad 2>/dev/null | grep -E '\+-o|IOClass' | head
  ioreg -l -w0 2>/dev/null | grep -E '"Product" = "Magic Trackpad 2"|"Product" = "Melfas Touch Pointer"|"ProductID" = 613|"TrackpadEmbedded"|"ApplePreferenceIdentifier"' | head
  ioreg -l -w0 -r -c AppleMultitouchTrackpadHIDEventDriver 2>/dev/null | grep -E '\+-o|TrackpadEmbedded|ProductID|ApplePreferenceIdentifier' | head
  echo "--- kernel log (MelfasTrackpad)"
  log show --last boot --style compact --predicate 'process == "kernel"' 2>/dev/null \
    | grep -i MelfasTrackpad | head -40

  sec "CPU load"
  top -l 2 -s 3 -o cpu -n 15 -stats pid,command,cpu,time,threads 2>/dev/null | tail -18
  echo "--- Spotlight / first-boot indexing"
  mdutil -as 2>&1 | head
  sysctl -n machdep.cpu.brand_string vm.loadavg 2>&1
  pmset -g 2>&1 | grep -E 'sleep|hibernate'

  sec "UnifiedRed log (newest)"
  L=$(ls -t /private/var/log/CarrizoRed-*.log /private/var/log/UnifiedRed-*.log 2>/dev/null | head -1)
  [ -n "$L" ] && { echo "$L"; tail -40 "$L"; } || echo "(none)"

  sec "CarrizoRed trace in dmesg"
  # Stock 0.3.0 prints every traced display call. The local build prints those only with -crdbg.
  dmesg 2>/dev/null | grep -c 'CarrizoRed: ->' || true
  dmesg 2>/dev/null | grep 'CarrizoRed:' | tail -20 || echo "(no CarrizoRed lines in dmesg)"
} > "$OUT" 2>&1

echo "written: $OUT ($(wc -l < "$OUT") lines)"
