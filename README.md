# Hackintosh-Lab

OpenCore EFIs for specific machines. **Every EFI here is built for one machine *and* one Wi-Fi/Bluetooth card.** Use one only if both match your hardware, and read its known issues first.

| Machine | Year | CPU | GPU | WLAN card (required) | EFI | ⚠️ Known issues |
|---|---|---|---|---|---|---|
| HP EliteBook 840 G5 | 2018 | Intel i5-8350U | Intel UHD Graphics 620 | Broadcom **BCM94352Z** (`14e4:43b1`) | [`11 Big Sur`](HP-Elitebook-840-G5/EFIs/11/BCM94352z/RELEASE/)<br>[`12 Monterey`](HP-Elitebook-840-G5/EFIs/12/BCM94352z/RELEASE/)<br>[`13 Ventura`](HP-Elitebook-840-G5/EFIs/12/BCM94352z/RELEASE/) | - |
| HP ProDesk 600 G3 DM | 2017 | Intel i5-7500T | Intel HD Graphics 630 | Apple **BCM943224PCIEBT2** (`14e4:4353`) | [`13 Ventura`](HP-ProDesk-600-G3/EFIs/13/BCM943224PCIEBT2/RELEASE/) | 🛑 **Sleep broken**: waking with a DP monitor attached freezes the machine. Disable sleep. |
| HP All-in-One 24-f0045z | 2018 | AMD A9-9425 | AMD Radeon R5 | Intel **8260NGW** (`8086:24f3`) | [`13 Ventura`](HP-AIO-24-f0045z/EFIs/13/8260NGW/RELEASE/) | 🧪 **Experimental**: the touchscreen is driven by `MelfasTrackpad.kext`. Graphics use the experimental UnifiedRed driver. |
| GIGABYTE BRIX GB-BXi7-5775 | 2015 | Intel i7-5775R | Intel Iris Pro Graphics 6200 | Broadcom **BCM94352HMB** (`14e4:43b1`) | [`12 Monterey`](GB-BXi7-5775/EFIs/12/BCM94352HMB/RELEASE/) | - |

Before you use any of them:

1. **SMBIOS is blank.** Generate your own serial, MLB, UUID and ROM; never reuse someone else's.
2. **Different Wi-Fi card?** Each `config.plist` has a `#Hardware` key (OpenCore ignores it) that lists the entries that exist only for the card above. Remove or replace those for your card.
3. **RELEASE** is for daily use. **DEBUG** is for troubleshooting.

Per-machine details: [EliteBook 840 G5](HP-Elitebook-840-G5/README.md) · [ProDesk 600 G3 DM](HP-ProDesk-600-G3/README.md) · [All-in-One 24-f0045z (A9-9425)](HP-AIO-24-f0045z/README.md) · [BRIX GB-BXi7-5775](GB-BXi7-5775/README.md)
