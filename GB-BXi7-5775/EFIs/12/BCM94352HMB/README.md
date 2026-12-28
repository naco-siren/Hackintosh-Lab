# ⚠️ Read this before you copy this EFI

This EFI is for the **GIGABYTE BRIX Pro GB-BXi7-5775** (i7-5775R, Iris Pro 6200) with a **Broadcom BCM94352HMB** Wi-Fi/Bluetooth card, on **macOS 12 Monterey**.

## 1. Monterey checkpoint

This EFI installs and runs macOS 12 Monterey. HDMI and Mini DisplayPort both drive the attached display. The OpenCore picker plays the boot chime on the analog codec. Ventura is a later EFI: Broadwell graphics are not in macOS 13.

## 2. It only works with this Wi-Fi card

Wi-Fi and Bluetooth here only work with a BCM94352HMB (Wi-Fi `14e4:43b1`, Bluetooth `413c:8143`). The stock AW-CB161H is not supported. For any other card, change the entries listed under `#Hardware` → `WLAN-coupled` in `config.plist`.

## 3. Add your own serial numbers first

The `config.plist` here ships with **blank SMBIOS** (serial, MLB, UUID, ROM). Fill in your own before you rely on iMessage or iCloud. `Scripts/build.sh` writes a ready EFI under `EFIs/local/`. Never copy someone else's.

## Which folder?

| Folder | Use it for |
|---|---|
| [`DEBUG/EFI`](DEBUG/EFI) | First boot and troubleshooting. Verbose, debug logs, and `EFI/SysReport`. |
| [`RELEASE/EFI`](RELEASE/EFI) | Daily use, after DEBUG boots. |

Everything else is in the machine [README](../../../README.md).
