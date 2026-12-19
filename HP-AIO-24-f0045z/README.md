# HP All-in-One 24-f0045z — Hackintosh Status

> ## 🧪 Untested: not booted yet
> The EFIs were built from a Linux dump of this machine and the setups that work on other A9-9425 machines. Every
> choice that hasn't been checked on this machine is marked in [`Scripts/make_config.py`](Scripts/make_config.py).
> Graphics rely on [UnifiedRed](https://github.com/CL0utM4N/UnifiedRed) 0.3.0, an experimental pre-release.

## Hardware

| Component | Detail |
|---|---|
| Board | HP **8430**, AMI BIOS **F.20** (2018-10-26) |
| CPU | AMD **A9-9425** (Stoney Ridge, Excavator), 2 cores / 2 threads |
| iGPU | AMD **Radeon R5** `1002:98e4` rev `0xDA` at `00:01.0`, 512 MB carve-out; built-in eDP panel |
| RAM | 2 × 4 GB DDR4 (runs at 1866 MT/s) |
| Ethernet | Realtek **RTL8111H** `10ec:8168` (RealtekRTL8111) |
| WLAN | **Intel 8260NGW**: PCIe Wi-Fi `8086:24f3` + USB Bluetooth `8087:0a2b`. **The EFIs below are tied to this card.** |
| Storage | 64 GB SATA SSD (PSSBN064GA27MC1) + 1 TB SATA HDD (ST1000DM003) |
| Audio | Realtek **ALC236** on the AMD HDA controller `1022:157a` |
| USB | FCH xHCI `1022:7914`: 4 USB 3 root ports, and a Genesys hub on its USB 2 side (USB touchscreen, card reader). EHCI `1022:7908`: the internal hub `0438:7900` (Logitech receiver, Bluetooth, webcam) |
| Input | No PS/2: USB keyboard and mouse only |
| SMBIOS | `iMac19,1` |

Linux probe dump (lspci/lsusb/dmesg/dmidecode; serials redacted) in
[`Source/dump-20261219-0958/`](Source/dump-20261219-0958/). It lists the ACPI tables but doesn't contain them.

## Which EFI

| EFI | For |
|---|---|
| [`EFIs/13/8260NGW/DEBUG/EFI`](EFIs/13/8260NGW/DEBUG/EFI) | **Ventura 13**, the first boots and troubleshooting (`-v`, DEBUG OpenCore/kexts, OC log file, SysReport) |
| [`EFIs/13/8260NGW/RELEASE/EFI`](EFIs/13/8260NGW/RELEASE/EFI) | Ventura 13, daily use once DEBUG boots |

- **SMBIOS is blank** in these committed configs. `Scripts/build.sh` generates your own (`Source/smbios.local.plist`,
  gitignored) and writes ready-to-copy EFIs to `EFIs/local/…` (gitignored too). It reads its pinned inputs from
  `$RESOURCES` (default `~/Projects/Hacktinosh/Resources`): OpenCore 1.0.8 (DEBUG + RELEASE), OcBinaryData master
  (incl. `HfsPlus.efi`), Lilu 1.7.2, VirtualSMC 1.3.8, AppleALC 1.9.8, BrcmPatchRAM 2.7.2 (for BlueToolFixup),
  ECEnabler 1.0.6, UnifiedRed 0.3.0 (released as `CarrizoRed`, + its `SSDT-PNLF`), FCHXHCIFix 1.1.0 (+ its SSDTs),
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
  patch (Dell 3475 firmware bug that hides the internal USB 2 hub; matches nothing if this firmware is fine).
- **EC:** fake `EC` + `USBX` (`Source/ACPI/SSDT-EC-USBX.dsl`), ECEnabler for the real `EC0`.
- **Memory map:** this firmware has a Memory Attributes Table, so `RebuildAppleMemoryMap` + `SyncRuntimePermissions`
  and no `EnableWriteUnprotector`.
- **Wi-Fi/BT:** AirportItlwm (needs `SecureBootModel` Default for `IO80211FamilyLegacy`), IntelBluetoothFirmware +
  IntelBTPatcher + BlueToolFixup.

## Status

Nothing is confirmed yet. Expected, from the same APU on the D509BA and the Dell Inspiron 3475 AIO:

- 🟡 Display + Metal acceleration (UnifiedRed), brightness
- 🟡 USB, including the keyboard/mouse receiver and Bluetooth behind the internal USB 2 hub
- 🟡 Ethernet, Wi-Fi, Bluetooth
- ❓ **Audio**: AppleALC has no entry for the controller `1022:157a`, so it may not attach at all. `alcid=3` is a first guess
- ❓ Sleep: the config has UnifiedRed's FCH sleep setup (`SSDT-FCHSLEEP`, no `_PRW` overrides), which works on the
  D509BA and the Dell 3475; Ventura itself is untested there (UnifiedRed `docs/SLEEP.md`)
- ❓ Touchscreen (Melfas `1fd2:6102`, USB HID), untested
- ❌ Webcam and card reader not looked at

## First boot

1. Boot the **DEBUG** EFI **from `EFIs/local/`** (it has the SMBIOS) from the installer USB. The committed one
   halts with `Grabbed zero system-id for SB`: `SecureBootModel` Default needs a `SystemUUID`.
2. Whatever happens, send back from the USB stick's EFI partition: `EFI/SysReport/` (ACPI tables, PCI info; written on
   the first boot) and the `opencore-*.txt` log. Plus a photo of the screen where it stops, and any panic text.
3. The ACPI tables answer the guesses in `make_config.py`: whether `HPET._STA` depends on `OSVR` (`SSDT-XOSI`), the names of
   the D3cold flags (`XHCD`/`EHCD`), the `_PTS` signature (one argument), the `GHUB` `_UPC`, and PCI0's `_UID` (which
   of the two iGPU `DeviceProperties` paths is real).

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
├── Source/                  ← hand-made SSDT (ACPI/), Linux dump
└── Scripts/                 ← build.sh + make_config.py (config generator, every choice commented), gen_smbios.py
```
