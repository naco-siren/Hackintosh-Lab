#!/bin/bash
# Assemble OpenCore EFIs for HP All-in-One 24-f0045z (A9-9425 Stoney Ridge) -> macOS Ventura.
#
# Both flavours come from the same make_config.py; they differ only in binaries and debug knobs:
#   DEBUG   = DEBUG OpenCore + DEBUG kexts where one exists, -v -liludbgall -crdbg, OC log file (Target 67), SysReport
#   RELEASE = RELEASE OpenCore + RELEASE kexts, no -v, AppleDebug off, Target 3 (Dortania Post-Install)
#
# Layered like the other machines (<macOS>/<WLAN card>/<FLAV>); LAYOUT comes from make_config.py:
#   EFIs/<macOS>/<WLAN>/<FLAV>/EFI          blank SMBIOS, safe to commit
#   EFIs/local/<macOS>/<WLAN>/<FLAV>/EFI    with Source/smbios.local.plist, gitignored -> copy to an ESP
# Inputs are NOT in this repo: they live in $RESOURCES (default ~/Projects/Hacktinosh/Resources), sorted by class
# (see Resources/README.md). Every input is pinned by file name below.
# CarrizoRed is then rebuilt from the UnifiedRed tag v0.3.0 (default ~/Projects/Hacktinosh/References/UnifiedRed)
# by Scripts/build_carrizored.sh, which needs MacKernelSDK and the Lilu DEBUG zip.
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
AMD_VANILLA="$RES/AMD_Vanilla/patches-eaf52ef.plist"   # AMD-OSX/AMD_Vanilla master @ eaf52ef (2025-10-17)
FCHXHCIFIX="$RES/Kexts/CL0utM4N/FCHXHCIFix-1.1.0.zip"   # single build; also carries SSDT-XOSI/FCHXHCI/FCHSLEEP
PNLF="$RES/Kexts/CL0utM4N/SSDT-PNLF-0.3.0.aml"          # UnifiedRed 0.3.0 release asset
FLAVOURS=("${@:-RELEASE DEBUG}"); FLAVOURS=(${FLAVOURS[*]})
LAYOUT="$(python3 -I "$HERE/make_config.py" --layout)"   # 13/8260NGW

# "<zip under $RES/Kexts>:<bundle path inside it>" for flavour $1 (load order is set in make_config.py).
# Kexts with a single build use it in both flavours.
kext_sources() {
  local F="$1" Fc
  case "$F" in RELEASE) Fc=Release ;; DEBUG) Fc=Debug ;; esac
  cat <<EOF
acidanthera/Lilu-1.7.2-$F.zip:Lilu.kext
acidanthera/VirtualSMC-1.3.8-$F.zip:Kexts/VirtualSMC.kext
averycblack/ECEnabler-1.0.6-$F.zip:ECEnabler.kext
CL0utM4N/CarrizoRed-0.3.0-$Fc.zip:CarrizoRed.kext
CloverHackyColor/VoodooHDA-v3.7.1-RELEASE-alpha-d9e642d.zip:VoodooHDA_BL.kext
Mieze/RealtekRTL8111-V3.0.0.zip:RealtekRTL8111-V3.0.0/Release/RealtekRTL8111.kext
CL0utM4N/FCHXHCIFix-1.1.0.zip:FCHXHCIFix.kext
OpenIntelWireless/AirportItlwm_v2.3.0_stable_Ventura.kext.zip:AirportItlwm.kext
acidanthera/BrcmPatchRAM-2.7.2-$F.zip:BlueToolFixup.kext
OpenIntelWireless/IntelBluetooth-v2.4.0.zip:IntelBluetoothFirmware.kext
OpenIntelWireless/IntelBluetooth-v2.4.0.zip:IntelBTPatcher.kext
EOF
}

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "== common: OC Docs/ocvalidate, OcBinaryData, FCHXHCIFix SSDTs, MelfasTrackpad, CarrizoRed"
bash "$ROOT/Touch/Kext/build.sh"
bash "$HERE/build_carrizored.sh" RELEASE "$ROOT/Touch/Kext/build/CarrizoRed-RELEASE.kext"
bash "$HERE/build_carrizored.sh" DEBUG "$ROOT/Touch/Kext/build/CarrizoRed-DEBUG.kext"
mkdir -p "$WORK/oc-rel" "$WORK/ocbin" "$WORK/acpi"
unzip -q "$RES/OpenCore/OpenCore-$OC_VER-RELEASE.zip" 'Docs/*' 'Utilities/ocvalidate/*' -d "$WORK/oc-rel"
unzip -q "$RES/OcBinaryData/OcBinaryData-master.zip" -d "$WORK/ocbin"
OCBIN="$(find "$WORK/ocbin" -maxdepth 1 -mindepth 1 -type d | head -1)"
OCVALIDATE="$WORK/oc-rel/Utilities/ocvalidate/ocvalidate"
unzip -q -j "$FCHXHCIFIX" 'SSDT-*.aml' -d "$WORK/acpi"
cp "$PNLF" "$WORK/acpi/SSDT-PNLF.aml"
cp "$SRC/ACPI/"*.aml "$WORK/acpi/"   # hand-made SSDTs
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
  cp "$WORK/acpi/"*.aml "$dest/EFI/OC/ACPI/"
  cp -R "$kx/"*.kext "$dest/EFI/OC/Kexts/"
  # OpenCanopy assets from OcBinaryData; Audio = only the 16-bit wav chime (no mp3s, see make_config.py)
  cp -R "$OCBIN/Resources/"{Font,Image,Label} "$dest/EFI/OC/Resources/"
  cp -R "$SRC/Resources/Audio" "$dest/EFI/OC/Resources/"
  python3 -I "$HERE/make_config.py" "$WORK/oc-rel/Docs/Sample.plist" "$AMD_VANILLA" "$dest/EFI/OC/config.plist" \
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
  # Stock VoodooHDA only claims a controller named HDAS, or AMD HDMI IDs 0xAA00-0xABFF. This machine's codec sits
  # on 1022:157a named AZAL. Add a personality that matches that PCI ID. InhibitCache: the VoodooHDA notes for AMD.
  python3 -I -c '
import plistlib, sys
path = sys.argv[1]
info = plistlib.load(open(path, "rb"))
base = dict(info["IOKitPersonalities"]["VoodooHDA"])
base.pop("IONameMatch", None)
base.update({
    "IOPCIMatch": "0x157a1022",
    "IOProbeScore": 100000,
    "InhibitCache": True,
    "NodesToPatch": [],
})
info["IOKitPersonalities"]["VoodooHDA-157a"] = base
plistlib.dump(info, open(path, "wb"))
' "$WORK/kexts-$flav/VoodooHDA_BL.kext/Contents/Info.plist"
  cp -R "$ROOT/Touch/Kext/build/MelfasTrackpad.kext" "$WORK/kexts-$flav/"
  # Stock 0.3.0 IOLogs every traced display call. The local build prints those only with -crdbg.
  rm -rf "$WORK/kexts-$flav/CarrizoRed.kext"
  cp -R "$ROOT/Touch/Kext/build/CarrizoRed-$flav.kext" "$WORK/kexts-$flav/CarrizoRed.kext"
  xattr -dr com.apple.quarantine "$WORK/kexts-$flav" 2>/dev/null || true
  assemble "$flav" "$OUT/$LAYOUT/$flav" ""
  assemble "$flav" "$OUT/local/$LAYOUT/$flav" "$SMBIOS"
done

echo "== done: EFIs/local/$LAYOUT/<FLAV>/EFI -> ESP"
