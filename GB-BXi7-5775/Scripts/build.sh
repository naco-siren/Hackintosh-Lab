#!/bin/bash
# Assemble OpenCore EFIs for GIGABYTE BRIX Pro GB-BXi7-5775 -> macOS Monterey.
#
# Both flavours come from the same make_config.py; they differ only in binaries and debug knobs:
#   DEBUG   = DEBUG OpenCore + DEBUG kexts where one exists, -v -liludbgall, OC log file (Target 67), SysReport
#   RELEASE = RELEASE OpenCore + RELEASE kexts, no -v, AppleDebug off, Target 3 (Dortania Post-Install)
#
# Layered like the other machines (<macOS>/<WLAN card>/<FLAV>); LAYOUT comes from make_config.py:
#   EFIs/<macOS>/<WLAN>/<FLAV>/EFI          blank SMBIOS, safe to commit
#   EFIs/local/<macOS>/<WLAN>/<FLAV>/EFI    with Source/smbios.local.plist, gitignored -> copy to an ESP
# Inputs are NOT in this repo: they live in $RESOURCES (default ~/Projects/Hacktinosh/Resources).
#
# usage: Scripts/build.sh [RELEASE|DEBUG ...]   (default: both; generates Source/smbios.local.plist on first run)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(dirname "$HERE")"
RES="${RESOURCES:-$HOME/Projects/Hacktinosh/Resources}"
SRC="$ROOT/Source"
OUT="$ROOT/EFIs"
OC_VER="1.0.8"
MACSERIAL="${MACSERIAL:-$HOME/Projects/Hacktinosh/Tools/GenSMBIOS/Scripts/macserial}"
SMBIOS="$SRC/smbios.local.plist"
FLAVOURS=("${@:-RELEASE DEBUG}"); FLAVOURS=(${FLAVOURS[*]})
LAYOUT="$(python3 -I "$HERE/make_config.py" --layout)"   # 12/BCM94352HMB

# "<zip under $RES/Kexts>:<bundle path inside it>" for flavour $1 (load order is set in make_config.py).
# RealtekRTL8111 ships a Release build only.
kext_sources() {
  local F="$1"
  cat <<EOF
acidanthera/Lilu-1.7.2-$F.zip:Lilu.kext
acidanthera/VirtualSMC-1.3.8-$F.zip:Kexts/VirtualSMC.kext
acidanthera/VirtualSMC-1.3.8-$F.zip:Kexts/SMCProcessor.kext
acidanthera/WhateverGreen-1.7.1-$F.zip:WhateverGreen.kext
acidanthera/AppleALC-1.9.8-$F.zip:AppleALC.kext
Mieze/RealtekRTL8111-V3.0.0.zip:RealtekRTL8111-V3.0.0/Release/RealtekRTL8111.kext
daliansky/USBInjectAll_v0.8.1.zip:USBInjectAll.kext
acidanthera/AirportBrcmFixup-2.2.1-$F.zip:AirportBrcmFixup.kext
acidanthera/BrcmPatchRAM-2.7.2-$F.zip:BrcmFirmwareData.kext
acidanthera/BrcmPatchRAM-2.7.2-$F.zip:BrcmPatchRAM3.kext
acidanthera/BrcmPatchRAM-2.7.2-$F.zip:BlueToolFixup.kext
EOF
}

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "== common: OC Docs/ocvalidate, OcBinaryData, USBMap"
mkdir -p "$WORK/oc-rel" "$WORK/ocbin" "$WORK/usbmap"
unzip -q "$RES/OpenCore/OpenCore-$OC_VER-RELEASE.zip" 'Docs/*' 'Utilities/ocvalidate/*' -d "$WORK/oc-rel"
unzip -q "$RES/OcBinaryData/OcBinaryData-master.zip" -d "$WORK/ocbin"
OCBIN="$(find "$WORK/ocbin" -maxdepth 1 -mindepth 1 -type d | head -1)"
OCVALIDATE="$WORK/oc-rel/Utilities/ocvalidate/ocvalidate"
python3 -I "$HERE/make_usbmap.py" "$WORK/usbmap"
xattr -dr com.apple.quarantine "$WORK" 2>/dev/null || true

[ -f "$SMBIOS" ] || { echo "== SMBIOS (first run)"; python3 -I "$HERE/gen_smbios.py" "$MACSERIAL" "$SMBIOS"; }

assemble() {  # $1 = flavour, $2 = dest dir, $3 = smbios plist or ""
  local flav="$1" dest="$2" smb="$3" oc="$WORK/oc-$1/X64/EFI" kx="$WORK/kexts-$1"
  rm -rf "$dest/EFI"
  mkdir -p "$dest/EFI/BOOT" "$dest/EFI/OC"/{ACPI,Drivers,Kexts,Tools,Resources}
  cp "$oc/BOOT/BOOTx64.efi" "$dest/EFI/BOOT/"
  cp "$oc/OC/OpenCore.efi" "$dest/EFI/OC/"
  for d in OpenRuntime OpenCanopy ResetNvramEntry AudioDxe; do cp "$oc/OC/Drivers/$d.efi" "$dest/EFI/OC/Drivers/"; done
  cp "$OCBIN/Drivers/HfsPlus.efi" "$dest/EFI/OC/Drivers/"
  cp "$oc/OC/Tools/OpenShell.efi" "$dest/EFI/OC/Tools/"
  cp "$SRC/ACPI/"*.aml "$dest/EFI/OC/ACPI/"
  cp -R "$kx/"*.kext "$WORK/usbmap/USBMap.kext" "$dest/EFI/OC/Kexts/"
  # OpenCanopy assets from OcBinaryData; Audio = only the 16-bit wav chime (no mp3s, see make_config.py)
  cp -R "$OCBIN/Resources/"{Font,Image,Label} "$dest/EFI/OC/Resources/"
  cp -R "$SRC/Resources/Audio" "$dest/EFI/OC/Resources/"
  python3 -I "$HERE/make_config.py" "$WORK/oc-rel/Docs/Sample.plist" "$dest/EFI/OC/config.plist" \
      "$(echo "$flav" | tr A-Z a-z)" ${smb:+"$smb"}
  find "$dest" -name .DS_Store -delete
  "$OCVALIDATE" "$dest/EFI/OC/config.plist" | grep -E 'issue|Completed'
}

for flav in "${FLAVOURS[@]}"; do
  echo "== $flav: OpenCore $OC_VER + kexts"
  mkdir -p "$WORK/oc-$flav" "$WORK/kexts-$flav"
  unzip -q "$RES/OpenCore/OpenCore-$OC_VER-$flav.zip" 'X64/*' -d "$WORK/oc-$flav"
  while IFS=: read -r zip path; do
    z="$WORK/kz-$flav/$zip"
    [ -d "$z" ] || { mkdir -p "$z"; unzip -q "$RES/Kexts/$zip" -d "$z"; }
    [ -d "$z/$path" ] || { echo "missing $path in $RES/Kexts/$zip" >&2; exit 1; }
    cp -R "$z/$path" "$WORK/kexts-$flav/"
  done < <(kext_sources "$flav")
  # AirportBrcmFixup README: "You have to block (or remove) AirPortBrcm4360_Injector.kext in 11+".
  rm -rf "$WORK/kexts-$flav/AirportBrcmFixup.kext/Contents/PlugIns/AirPortBrcm4360_Injector.kext"
  xattr -dr com.apple.quarantine "$WORK/kexts-$flav" 2>/dev/null || true
  assemble "$flav" "$OUT/$LAYOUT/$flav" ""
  assemble "$flav" "$OUT/local/$LAYOUT/$flav" "$SMBIOS"
done

echo "== done: EFIs/local/$LAYOUT/<FLAV>/EFI -> ESP"
