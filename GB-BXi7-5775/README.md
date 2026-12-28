# GIGABYTE BRIX Pro GB-BXi7-5775 — Hackintosh Status

Monterey is the checkpoint. Ventura is the target after this EFI boots: Apple dropped Broadwell graphics in macOS 13, and this machine has no discrete GPU.

## Hardware

| Component | Detail |
|---|---|
| Board | GIGABYTE **MBHM87P-00**, AMI BIOS **F1** (2015-08-14). DMI product name **GB-BXi7-5775R** |
| CPU | Intel **i7-5775R** (Broadwell), 4 cores / 8 threads |
| iGPU | Intel **Iris Pro Graphics 6200** `8086:1622`, `AAPL,ig-platform-id` `0x16220007`. HDMI + Mini DisplayPort |
| RAM | 2 × 8 GB DDR3-1866 |
| Ethernet | Realtek **RTL8111** `10ec:8168` (RealtekRTL8111) |
| WLAN | **Broadcom BCM94352HMB**: PCIe Wi-Fi `14e4:43b1` + USB Bluetooth `413c:8143` — not the stock AW-CB161H / RTL8821AE. **The EFIs below are tied to this card.** |
| Audio | Realtek **ALC269VC** (AppleALC `layout-id` 10, the BRIX patch), headphone jack with S/PDIF. HDMI/DP audio is the iGPU controller `8086:160c` |
| USB | 8-series xHCI `8086:8c31`, map `HS01`–`HS09` + `SS01`–`SS06`. `EHC1`/`EHC2` are renamed `EH01`/`EH02`. Bluetooth is on the xHCI |
| SMBIOS | `iMac16,2` |

Linux probe dump (lspci/lsusb/dmesg/dmidecode; addresses and serials redacted) in
[`Source/hack-linux-dump-20261227-0530/`](Source/hack-linux-dump-20261227-0530/). ACPI table binaries are in [`acpi/`](Source/hack-linux-dump-20261227-0530/acpi/). The DSDT names the CPUs `\_PR.CPU0`–`CPU7`, the LPC bridge `LPCB`, and a `H_EC` whose `_STA` returns 0. `SSDT-PLUG` and `SSDT-EC-USBX` use those paths.

## Which EFI

| EFI | For |
|---|---|
| [`EFIs/12/BCM94352HMB/DEBUG/EFI`](EFIs/12/BCM94352HMB/DEBUG/EFI) | **Monterey 12**, the first boots and troubleshooting (`-v`, DEBUG OpenCore/kexts, OC log file, SysReport) |
| [`EFIs/12/BCM94352HMB/RELEASE/EFI`](EFIs/12/BCM94352HMB/RELEASE/EFI) | Monterey 12, daily use once DEBUG boots |

- **SMBIOS is blank** in these committed configs. `Scripts/build.sh` generates your own (`Source/smbios.local.plist`, gitignored) and writes ready-to-copy EFIs to `EFIs/local/…` (gitignored too). It reads its pinned inputs from `$RESOURCES` (default `~/Projects/Hacktinosh/Resources`): OpenCore 1.0.8, OcBinaryData, Lilu 1.7.2, VirtualSMC 1.3.8, WhateverGreen 1.7.1, AppleALC 1.9.8, RealtekRTL8111 3.0.0, AirportBrcmFixup 2.2.1, BrcmPatchRAM 2.7.2.
- **Different WLAN card?** Every entry that only exists for the BCM94352HMB has a `Comment` starting with `[WLAN]`, and each `config.plist` lists them under its `#Hardware` key (OpenCore ignores it).
- Wi-Fi follows the EliteBook BCM94352Z recipe: `AirportBrcmFixup` + `AirPortBrcmNIC_Injector` + `brcmfx-driver=2`. Bluetooth does not. This card is `413c:8143`, so the EFI uploads firmware with `BrcmPatchRAM3` + `BrcmFirmwareData` and loads `BlueToolFixup` on Monterey.

## BIOS settings

- **Secure Boot: off.**
- **CSM: off** (UEFI only).
- **VT-d:** the config sets `DisableIoMapper`, so VT-d can stay on.
- **XHCI / EHCI hand-off:** on, if the setup shows it.
- DVMT pre-allocated: 64 MB or more, if the setup shows it. The EFI already patches stolen memory for a 32 MB firmware default.

## Status

Monterey 12 is the checkpoint. Ventura is the later target.

- ✅ Iris Pro 6200, HDMI and Mini DisplayPort
- ✅ Wi-Fi and Bluetooth (BCM94352HMB)
- ✅ Ethernet
- ✅ Audio (`layout-id` 10)
- ✅ Boot chime on the analog codec
- ✅ USB
- ✅ Sleep

## What's in the config

- **Graphics:** `AAPL,ig-platform-id` `0x16220007`. Stolen memory is patched for a 32 MB firmware default. WhateverGreen `framebuffer-conN` selects `connectors[N]` from 0. `con0` is the physical HDMI port and is typed HDMI. `enable-max-pixel-clock-override` supports more HDMI EDID configs.
- **USB:** `SSDT-XOSI` and a DSDT-only `_OSI` → `XOSI` patch make the firmware treat Darwin as Windows 8.1, so `PCI0._OSC` routes USB2 to xHCI. `SSDT-XHC` calls `XSEL` from `XHC._INI`. The DSDT `ESEL` method is renamed `ESEZ`, and `XHC.POSC`'s call to `ESEL` is patched to `XSEL`.
- **Wi-Fi / Bluetooth:** AirportBrcmFixup for `14e4:43b1`. Bluetooth `413c:8143` uses BrcmPatchRAM3 firmware upload plus BlueToolFixup.
- **Audio:** AppleALC `layout-id` 10. The boot chime is OpenCore `AudioDxe` on the analog HDA controller `PciRoot(0x0)/Pci(0x1B,0x0)`.

## Booting

Copy `EFIs/local/12/BCM94352HMB/RELEASE/EFI` for daily use, or `DEBUG/EFI` when something fails.

### If it doesn't boot

| Symptom | Try |
|---|---|
| Stops at `EB\|LOG:EXITBS:START` | Booter quirks with a Memory Attributes Table: `EnableWriteUnprotector` off, `RebuildAppleMemoryMap` and `SyncRuntimePermissions` on |
| Black screen after the Apple logo | Another `AAPL,ig-platform-id`: `02002216` is the mobile Iris Pro 6200 framebuffer |

## Repository layout

```
GB-BXi7-5775/
├── README.md
├── EFIs/
│   ├── 12/BCM94352HMB/     ← committed EFIs (blank SMBIOS) + README
│   │   ├── DEBUG/EFI/
│   │   └── RELEASE/EFI/
│   └── local/              ← your EFIs with SMBIOS (gitignored)
├── Source/                 ← SSDTs, chime WAV, Linux dump
└── Scripts/                ← build.sh + make_config.py + gen_smbios.py
```
