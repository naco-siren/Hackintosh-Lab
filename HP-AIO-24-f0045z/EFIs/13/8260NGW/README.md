# ⚠️ Read this before you copy this EFI

This EFI is for the **HP All-in-One 24-f0045z** (AMD A9-9425) with its stock **Intel 8260NGW** Wi-Fi/Bluetooth card, on **macOS 13 Ventura**.

## 1. 🧪 Untested and experimental

**Nobody has booted this EFI yet.** It was built from a Linux hardware dump of this machine and from the setups that work on other A9-9425 machines.

The graphics depend on [UnifiedRed](https://github.com/CL0utM4N/UnifiedRed) 0.3.0, an experimental pre-release driver. Expect the odd black screen or crash. If you get a black screen, add `-crnoaccel` to `boot-args`: you get a picture without graphics acceleration.

## 2. It only works with this Wi-Fi card

Wi-Fi and Bluetooth are set up for the Intel 8260 (PCI ID `8086:24f3`, Bluetooth `8087:0a2b`). The Wi-Fi driver is built for Ventura only, so the same EFI gives no Wi-Fi on another macOS version. To change either, edit the config entries tagged `[WLAN]`; see the machine [README](../../../README.md).

## 3. Add your own serial numbers first

The `config.plist` here ships with **blank SMBIOS** (serial, MLB, UUID, ROM). **As shipped it doesn't boot**: Apple Secure Boot (needed for the Wi-Fi driver) needs a `SystemUUID`, and OpenCore stops with `Grabbed zero system-id for SB, this is not allowed` / `Halting on critical error`. Fill in your own SMBIOS first (`Scripts/build.sh` generates one). Never copy someone else's.

## Which folder?

| Folder | Use it for |
|---|---|
| [`DEBUG/EFI`](DEBUG/EFI) | **The first boot**, and troubleshooting: verbose boot, debug logs, slower. It also saves the machine's ACPI tables to `EFI/SysReport` on the USB stick, which this EFI still needs to be checked against. |
| [`RELEASE/EFI`](RELEASE/EFI) | Daily use, once DEBUG boots. Copy it to your USB stick's or disk's EFI partition. |

Everything else (what should work, what to check, how it was built) is in the machine [README](../../../README.md).
