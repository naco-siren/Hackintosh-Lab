# HP All-in-One 24-f0045z — Hackintosh Status

> ## 🧪 Experimental
> Ventura installs and boots with graphics acceleration, Wi-Fi, Bluetooth and audio. The touchscreen is
> driven by `MelfasTrackpad.kext` in the EFI (see [Status](#status)). Graphics rely on
> [UnifiedRed](https://github.com/CL0utM4N/UnifiedRed) 0.3.0, an experimental pre-release.

## Hardware

| Component | Detail |
|---|---|
| Board | HP **8430**, AMI BIOS **F.20** (2018-10-26) |
| CPU | AMD **A9-9425** (Stoney Ridge, Excavator), 2 cores / 2 threads |
| iGPU | AMD **Radeon R5** `1002:98e4` rev `0xDA` at `00:01.0`, 512 MB carve-out; built-in eDP panel |
| RAM | 2 × 4 GB DDR4 (runs at 1866 MT/s) |
| Ethernet | Realtek **RTL8111H** `10ec:8168` (RealtekRTL8111) |
| WLAN | **Intel 8260NGW**: PCIe Wi-Fi `8086:24f3` + USB Bluetooth `8087:0a2b` — not the stock RTL8821CE. **The EFIs below are tied to this card.** |
| Storage | 64 GB SATA SSD (PSSBN064GA27MC1) + 1 TB SATA HDD (ST1000DM003) |
| Audio | Realtek **ALC236** on the AMD HDA controller `1022:157a` |
| USB | FCH xHCI `1022:7914`: 4 USB 3 root ports, and a Genesys hub on its USB 2 side (USB touchscreen, card reader). EHCI `1022:7908`: the internal hub `0438:7900` (Logitech receiver, Bluetooth, webcam) |
| Input | No PS/2: USB keyboard and mouse only |
| SMBIOS | `iMac19,1` |

**HP All-in-One 24 is a product line, and this EFI matches one dump of it.** The dumped machine is SKU `X6C10AA`, product `24-f0xx`, board **8430**, AMD **A9-9425**, iGPU `1002:98e4`. The same 24-f generation also shipped Intel boards, including 24-f0000 with an i5-8250U and 24-f0049 with an i5-9400T. Later 24-inch models — 24-df, 24-dp, 24-cb, 24-ck — are Ryzen or newer Intel. Use this EFI only when the CPU, board, and iGPU match.

Linux probe dump (lspci/lsusb/dmesg/dmidecode; serials redacted) in
[`Source/dump-20261219-0958/`](Source/dump-20261219-0958/). The ACPI tables (minus `MSDM`, which holds the Windows
product key) and PCI info come from OpenCore's SysReport: [`Source/SysReport-20261219/`](Source/SysReport-20261219/).

## Which EFI

| EFI | For |
|---|---|
| [`EFIs/13/8260NGW/DEBUG/EFI`](EFIs/13/8260NGW/DEBUG/EFI) | **Ventura 13**, the first boots and troubleshooting (`-v`, DEBUG OpenCore/kexts, OC log file, SysReport) |
| [`EFIs/13/8260NGW/RELEASE/EFI`](EFIs/13/8260NGW/RELEASE/EFI) | Ventura 13, daily use once DEBUG boots |

- **SMBIOS is blank** in these committed configs. `Scripts/build.sh` generates your own (`Source/smbios.local.plist`,
  gitignored) and writes ready-to-copy EFIs to `EFIs/local/…` (gitignored too). It reads its pinned inputs from
  `$RESOURCES` (default `~/Projects/Hacktinosh/Resources`): OpenCore 1.0.8 (DEBUG + RELEASE), OcBinaryData master
  (incl. `HfsPlus.efi`), Lilu 1.7.2, VirtualSMC 1.3.8, VoodooHDA 3.7.1-alpha, BrcmPatchRAM 2.7.2 (for BlueToolFixup),
  ECEnabler 1.0.6, UnifiedRed 0.3.0 (released as `CarrizoRed`, + its `SSDT-PNLF`; `Scripts/build_carrizored.sh`
  rebuilds that tag from `References/UnifiedRed`), FCHXHCIFix 1.1.0 (+ its SSDTs),
  RealtekRTL8111 3.0.0, AirportItlwm 2.3.0 (Ventura build), IntelBluetoothFirmware 2.4.0, AMD_Vanilla at `eaf52ef`
  (core count set to 2 by `make_config.py`).
- **Different WLAN card?** Every entry that only exists for the 8260NGW has a `Comment` starting with `[WLAN]`, and
  each `config.plist` lists them under its `#Hardware` key (OpenCore ignores it). AirportItlwm is gated to Darwin 22:
  other macOS versions need its build for that version.

## BIOS settings

- **Secure Boot: off.** It's on now (dump: `secureboot: Secure boot enabled`), and the firmware won't start OpenCore with it on.
- **Legacy/CSM boot: off** (UEFI only).
- Graphics memory stays at 512 MB or more; UnifiedRed gives a black screen with less.

## What's in the config

Details and evidence are inline in [`Scripts/make_config.py`](Scripts/make_config.py); the reference for most of it
is UnifiedRed's EFI for the ASUS D509BA, which has the same APU and the same FCH.

- **Graphics:** UnifiedRed + `device-id` `EF670000` on the iGPU, which runs it on Apple's Polaris drivers.
  `SSDT-PNLF` for the panel's brightness.
- **CPU:** AMD_Vanilla patches (2 cores), `DummyPowerManagement`, `ProvideCurrentCpuInfo`, `npci=0x3000`.
- **USB:** FCHXHCIFix (the FCH xHCI's interrupts never reach macOS) + the `AppleUSBXHCI::reset()` timeout patch, and
  from its README: `SSDT-XOSI` + `_OSI → XOSI` (the firmware turns the HPET off unless it sees Windows),
  `SSDT-FCHXHCI` (clears the xHCI/EHCI D3cold flags), `SSDT-FCHSLEEP` + `_PTS → ZPTS` (sleep), and the `GHUB` `_UPC`
  patch (the Dell 3475's firmware bug that hides the internal USB 2 hub; this DSDT has it too).
- **EC:** fake `EC` + `USBX` (`Source/ACPI/SSDT-EC-USBX.dsl`), ECEnabler for the real `EC0`.
- **Memory map:** this firmware has a Memory Attributes Table, so `RebuildAppleMemoryMap` + `SyncRuntimePermissions`
  and no `EnableWriteUnprotector`.
- **Fusion Drive:** `UEFI → APFS → GlobalConnect`, or OpenCore connects `apfs.efi` to one tier only and finds no
  macOS volume.
- **Wi-Fi/BT:** AirportItlwm (needs `SecureBootModel` Default for `IO80211FamilyLegacy`), IntelBluetoothFirmware +
  IntelBTPatcher + BlueToolFixup, and the NVRAM variables `bluetoothInternalControllerInfo` /
  `bluetoothExternalDongleFailed`.
- **Audio:** VoodooHDA, with an extra personality matching `1022:157a` (the stock kext only matches a controller
  named `HDAS`; this one is `AZAL`). AppleHDA doesn't start on this AMD controller. The boot chime is OpenCore
  `AudioDxe` on that same controller, `PciRoot(0x0)/Pci(0x9,0x2)`, playing the 16-bit WAV in `Source/Resources/Audio`.
- **USB:** `XHC0.RHUB.PRT8` is marked not connectable in the DSDT; behind it sit the Genesys hub, the touchscreen
  and the card reader. The config marks it connectable.

## Status

Ventura 13, installed on a Fusion Drive (SSD + HDD), 2026-12-19:

- ✅ Install and boot
- ✅ Display with Metal acceleration (UnifiedRed)
- ✅ Wi-Fi (AirportItlwm; shows up as native Wi-Fi in the menu bar)
- ✅ USB keyboard and mouse, webcam
- ✅ Bluetooth (THIRD_PARTY_DONGLE, controller on)
- ✅ Audio (VoodooHDA): Speaker, Headphones, Microphone (Black Rear), Microphone (Digital)
- ✅ Genesys hub, touchscreen and card reader enumerate (`XHC0 PRT8` marked connectable)
- ✅ RELEASE `logd` stays quiet. Stock CarrizoRed 0.3.0 printed every traced display call:
  `dmesg` on 2026-12-20 had 2721 of 2753 lines in 4.1 s as `CarrizoRed:` traces, about 656 a second
  (`uc.fbVBlank`, `uc.fbVUpdate`, `uc.fbDequeue`, `uc.swsubmit`, `uc.hwsubmit`).
  `Scripts/build_carrizored.sh` rebuilds that tag and prints those lines only when `boot-args`
  contain `-crdbg`. The stage wrappers stay installed. Confirmed on the RELEASE EFI the same day.
- ✅ Boot chime, heard on 2026-12-20
- ✅ **Touchscreen** (Melfas `1fd2:6102`): `MelfasTrackpad.kext` matches the panel and reads report `0x10`
  (1 to 5 contacts, X/Y 0..4095). One finger is an absolute pointer: tap, drag, double-click, 1:1 with
  the screen. Two or more fingers become an external Magic Trackpad 2 (USB product `0x0265`). The gesture
  starts at the centroid of the fingers; each millimetre of movement on the glass is one millimetre on
  that virtual trackpad, so a three-finger swipe fits in a hand span on this 24-inch panel. macOS then
  runs the standard Trackpad gestures. A two-finger tap is held at the landing points until a finger
  moves about 8 mm, so panel jitter is not read as a short scroll. A two- or three-finger tap moves
  the absolute pointer to the finger centroid before the lift, so the click lands where the fingers were.
  Confirmed on 2026-12-20. Boot the EFI that contains the kext. No menu bar app is required.
  If `MelfasTouch` is still installed, quit it and turn off Open at Login, or it will fight the kext for
  the pointer. System Settings shows Trackpad once that external device is attached. Turn off Force Click
  if that option is shown. The earlier command-line tools in `Scripts/` remain for dumps. Layout:
  [`Source/touch-descriptor.txt`](Source/touch-descriptor.txt)
- ✅ Ethernet (RealtekRTL8111)
- ✅ Brightness (`SSDT-PNLF`)
- ❓ Sleep: untested. The config has UnifiedRed's FCH sleep setup (`SSDT-FCHSLEEP`, no `_PRW` overrides)

[`Scripts/diagnose.sh`](Scripts/diagnose.sh), run on the machine, writes what macOS sees of Bluetooth, audio, the
touchscreen and the CPU load to one file on the Desktop.

## Booting

Boot the EFI **from `EFIs/local/`** (it has the SMBIOS). The committed one halts with `Grabbed zero system-id for SB`:
`SecureBootModel` Default needs a `SystemUUID`.

### If it doesn't boot

| Symptom | Try |
|---|---|
| Stops at `EB\|LOG:EXITBS:START` | Booter quirks without a MAT: `EnableWriteUnprotector` on, `RebuildAppleMemoryMap` and `SyncRuntimePermissions` off |
| Black screen after the Apple logo | `-crnoaccel` (display only). Still black: `-croff` and remove `device-id` (no graphics driver) |
| Black screen, no panic | `crpanicat=60`: UnifiedRed panics on purpose with a report of the GPU's state |
| Dead keyboard/mouse | The receiver sits behind the EHCI hub: try another USB port (some are on the xHCI); check that FCHXHCIFix loaded (`kextstat \| grep FCH`) |
| Wi-Fi missing on a non-Ventura macOS | AirportItlwm's build for that version (it's per-version) |

UnifiedRed writes a log to `/private/var/log/CarrizoRed-<time>.log` on every boot (0.3.0 still uses the old name).

## Repository layout

```
HP-AIO-24-f0045z/
├── README.md                ← this file
├── EFIs/
│   ├── 13/8260NGW/          ← committed EFIs (blank SMBIOS) + README for downloaders
│   │   ├── DEBUG/EFI/
│   │   └── RELEASE/EFI/
│   └── local/               ← your EFIs with SMBIOS (gitignored)
├── Source/                  ← hand-made SSDT (ACPI/), chime WAV (Resources/Audio), Linux dump, OpenCore SysReport
├── Scripts/                 ← build.sh + make_config.py (config generator, every choice commented), gen_smbios.py,
│                              diagnose.sh, touch-dump, touch-mouse (run on the machine)
└── Touch/                   ← MelfasTrackpad.kext, built into the EFI by `Scripts/build.sh`. The old MelfasTouch app remains in this folder and is no longer required.
```
