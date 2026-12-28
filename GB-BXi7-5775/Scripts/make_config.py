#!/usr/bin/env python3
"""Build config.plist for GIGABYTE BRIX Pro GB-BXi7-5775 (i7-5775R / Iris Pro 6200 / HM87)
-> macOS 12 Monterey.

This is the Monterey checkpoint. Ventura dropped Broadwell graphics and is a later EFI,
not this one.

Base: OpenCore 1.0.8 Docs/Sample.plist, then overridden per Dortania's desktop
Haswell/Broadwell guide. Every choice that differs from Sample.plist carries its reason
inline; "dump" means Source/hack-linux-dump-20261227-0530, including the ACPI binaries
under acpi/. DSDT paths below come from that dump.

usage: make_config.py <Sample.plist> <out config.plist> <release|debug> [smbios.local.plist]
       make_config.py --layout      -> prints "<macOS>/<WLAN>" (the EFIs/ sub-path build.sh uses)
"""
import plistlib
import sys

# What this EFI is for. build.sh derives the EFIs/<macOS>/<WLAN>/ path from LAYOUT, and the same
# values land in config.plist "#Hardware" (keys starting with '#' are comments to OpenCore), so a
# copied-out EFI still says which machine/card it needs.
MACHINE = "GIGABYTE BRIX Pro GB-BXi7-5775 (DMI GB-BXi7-5775R; i7-5775R, Iris Pro 6200 8086:1622, HM87)"
MACOS = "12"
WLAN = "BCM94352HMB"
WLAN_DESC = ("Broadcom BCM94352HMB: Wi-Fi BCM4352 PCIe 14e4:43b1 + USB Bluetooth BCM20702 "
             "413c:8143; not the stock AW-CB161H / RTL8821AE")
WLAN_BOOT_ARGS = ["brcmfx-driver=2", "-btlfxallowanyaddr"]
LAYOUT = f"{MACOS}/{WLAN}"
KNOWN_ISSUES = [
    "This EFI is Monterey only. Ventura needs a different SMBIOS and Broadwell graphics patches.",
]

SMBIOS_MODEL = "iMac16,2"   # Dortania: Broadwell desktop with only an iGPU, supported through Monterey
LAYOUT_ID = 10              # AppleALC 1.9.8: "Toleda ALC269 patch for Brix"


def drv(path, comment):
    return {"Arguments": "", "Comment": comment, "Enabled": True, "HideVerbose": False,
            "LoadEarly": False, "Path": path}


def kext(bundle, comment, exe=True, min_kernel="", max_kernel="", wlan=False):
    # wlan=True: only needed for the WLAN card above -> "[WLAN]" tag + listed in "#Hardware"
    name = bundle.split("/")[-1].removesuffix(".kext")
    return {"Arch": "Any", "BundlePath": bundle, "Comment": ("[WLAN] " if wlan else "") + comment, "Enabled": True,
            "ExecutablePath": f"Contents/MacOS/{name}" if exe else "",
            "MaxKernel": max_kernel, "MinKernel": min_kernel, "PlistPath": "Contents/Info.plist"}


def ssdt(path, comment):
    return {"Comment": comment, "Enabled": True, "Path": path}


def acpi_patch(comment, find, replace, count=0):
    return {"Base": "", "BaseSkip": 0, "Comment": comment, "Count": count, "Enabled": True,
            "Find": find, "Limit": 0, "Mask": b"", "OemTableId": b"", "Replace": replace,
            "ReplaceMask": b"", "Skip": 0, "TableLength": 0, "TableSignature": b"DSDT"}


def main(sample, out, flavour, smbios_path=None):
    debug = flavour == "debug"
    p = plistlib.load(open(sample, "rb"))

    # ---------------- ACPI ----------------
    p["ACPI"]["Add"] = [
        ssdt("SSDT-PLUG.aml", "plugin-type=1 on \\_PR.CPU0 (DSDT Processor CPU0)"),
        ssdt("SSDT-EC-USBX.aml", "Fake EC under \\_SB.PCI0.LPCB + USBX; H_EC._STA already returns 0"),
        # DSDT PCI0._INI leaves OSYS at 0x07D9 unless _OSI sees Windows 8 or later.
        # PCI0._OSC calls XHC.XSEL only when OSYS >= 0x07DC. XSEL routes USB2 to XHC.
        ssdt("SSDT-XOSI.aml", "XOSI: DSDT sees Windows 8.1, so _OSC routes USB2 to XHC"),
        ssdt("SSDT-XHC.aml", "XHC._INI calls XSEL under Darwin, before the USB drivers start"),
    ]
    p["ACPI"]["Delete"] = []
    # USBInjectAll 0.8.1 iMac16,2-EHCI matches EH01/EH02, not EHC1/EHC2. DSDT binary has
    # 11 EHC1 names and 9 EHC2 names; the SSDTs have none. Count 0 replaces every DSDT hit.
    # _OSI -> XOSI is DSDT-only (6 hits, including CondRefOf). SSDT-PLUG and SSDT-EC-USBX
    # still need the real _OSI("Darwin").
    p["ACPI"]["Patch"] = [
        acpi_patch("EHC1 -> EH01 (USBInjectAll iMac16,2)", b"EHC1", b"EH01"),
        acpi_patch("EHC2 -> EH02 (USBInjectAll iMac16,2)", b"EHC2", b"EH02"),
        acpi_patch("_OSI -> XOSI (DSDT only; pairs with SSDT-XOSI)", b"_OSI", b"XOSI"),
        # POSC calls ESEL when _OSC CDW3 bit 0 is set, which routes USB2 back to EHCI.
        # The two hits are the method definition and that one call. Rename the unused
        # method, and point the call at XSEL. Count 1: each pattern is unique.
        acpi_patch("ESEL method -> ESEZ", b"\x14G\x04ESEL\x08", b"\x14G\x04ESEZ\x08", count=1),
        acpi_patch("POSC ESEL call -> XSEL", b"CDW3\x01\x00ESEL", b"CDW3\x01\x00XSEL", count=1),
    ]

    # ---------------- Booter ----------------
    b = p["Booter"]
    b["MmioWhitelist"] = []
    b["Patch"] = []
    # Dortania Haswell/Broadwell desktop defaults. SetupVirtualMap is required on Gigabyte boards.
    # The dump's EFI line has no Memory Attributes Table, so EnableWriteUnprotector stays on and
    # RebuildAppleMemoryMap stays off. If boot stops at EB|LOG:EXITBS:START, swap those.
    b["Quirks"].update({
        "AvoidRuntimeDefrag": True, "DevirtualiseMmio": False, "EnableSafeModeSlide": True,
        "EnableWriteUnprotector": True, "ProvideCustomSlide": True, "RebuildAppleMemoryMap": False,
        "SetupVirtualMap": True, "SyncRuntimePermissions": False,
    })

    # ---------------- DeviceProperties ----------------
    p["DeviceProperties"] = {"Add": {
        # iGPU at 00:02.0 (dump lspci). Device 0x1622 is native on Monterey; no device-id fake.
        # Dortania desktop Broadwell, display driving the outputs: AAPL,ig-platform-id 0x16220007.
        # WhateverGreen lists 0x16220007 as the default desktop framebuffer for 0x1622 (3 connectors).
        # This BRIX has HDMI + Mini DP and no built-in panel.
        # The AMI F1 setup is not known to expose DVMT; Dortania's Broadwell example patches stolenmem
        # to 19 MB and fbmem to 9 MB when the firmware cannot be set to 64 MB.
        # framebuffer-patch-enable also turns off WhateverGreen's automatic DP-to-HDMI conversion.
        # WhateverGreen reads framebuffer-conN as connectors[N], starting at 0, not as the
        # connector index printed in the framebuffer dump. con0 is the physical HDMI port
        # (connectors[0], port 5) and is typed HDMI. con1 and con2 are typed HDMI as well.
        # enable-max-pixel-clock-override supports more HDMI EDID configs.
        # con0 keeps the stock flags from 0x16220007.
        "PciRoot(0x0)/Pci(0x2,0x0)": {
            "AAPL,ig-platform-id": bytes.fromhex("07002216"),
            "framebuffer-patch-enable": bytes.fromhex("01000000"),
            "framebuffer-stolenmem": bytes.fromhex("00003001"),
            "framebuffer-fbmem": bytes.fromhex("00009000"),
            "framebuffer-con0-enable": bytes.fromhex("01000000"),
            "framebuffer-con0-type": bytes.fromhex("00080000"),
            "framebuffer-con1-enable": bytes.fromhex("01000000"),
            "framebuffer-con1-type": bytes.fromhex("00080000"),
            "framebuffer-con2-enable": bytes.fromhex("01000000"),
            "framebuffer-con2-type": bytes.fromhex("00080000"),
            "enable-max-pixel-clock-override": bytes.fromhex("01000000"),
        },
        # Analog codec ALC269VC on the 8-series HDA controller 00:1b.0 (dump dmesg). layout-id 10 is
        # AppleALC's BRIX patch. HDMI/DP audio is the separate controller 00:03.0, handled by WhateverGreen.
        "PciRoot(0x0)/Pci(0x1B,0x0)": {
            "layout-id": LAYOUT_ID.to_bytes(4, "little"),
        },
    }, "Delete": {}}

    # ---------------- Kernel ----------------
    k = p["Kernel"]
    k["Add"] = [
        kext("Lilu.kext", "Patch engine (must be first)"),
        kext("VirtualSMC.kext", "SMC emulator"),
        kext("SMCProcessor.kext", "CPU temperature"),
        kext("WhateverGreen.kext", "iGPU Iris Pro 6200"),
        kext("AppleALC.kext", "Audio ALC269VC, layout 10"),
        kext("RealtekRTL8111.kext", "Ethernet RTL8111 10ec:8168 (dump XID 4c0)"),
        # DSDT XHC ports have no usable _UPC. This map keeps HS01-HS09 and SS01-SS06.
        kext("USBMap.kext", "XHC map: HS01-HS09 + SS01-SS06 (make_usbmap.py)", exe=False),
        # USBInjectAll injects EH01/EH02 and their rate-matching hubs. -uia_exclude_xhc
        # leaves XHC to the map above.
        kext("USBInjectAll.kext", "EHCI + rate-matching hub ports (USBInjectAll 0.8.1)"),
        # BCM94352HMB. Same Wi-Fi chip as the EliteBook BCM94352Z (14e4:43b1). AirportBrcmFixup README:
        # block AirPortBrcm4360_Injector on 11+; build.sh removes that plugin. brcmfx-driver=2 selects
        # AirPortBrcmNIC, the same boot-arg the EliteBook Monterey EFI uses.
        kext("AirportBrcmFixup.kext", "Broadcom Wi-Fi fixups (Lilu plugin)", wlan=True),
        kext("AirportBrcmFixup.kext/Contents/PlugIns/AirPortBrcmNIC_Injector.kext",
             "bind 14e4:43b1 to AirPort_BrcmNIC", exe=False, wlan=True),
        # Bluetooth is not the EliteBook card. Dump lsusb: 413c:8143, BCM20702, product name DW1550.
        # BrcmPatchRAM3 2.7.2 matches 413c:8143 and uploads BCM20702A1_001.002.014.1443.1449.
        # Monterey needs the firmware upload plus BlueToolFixup. BrcmBluetoothInjector is for 11 and
        # older and stalls Monterey, so it is not included.
        kext("BrcmFirmwareData.kext", "Broadcom Bluetooth firmware blobs", wlan=True),
        kext("BrcmPatchRAM3.kext", "Upload firmware to 413c:8143", wlan=True),
        kext("BlueToolFixup.kext", "Monterey Bluetooth host fixup", min_kernel="21.0.0", wlan=True),
    ]
    k["Block"] = []
    k["Force"] = []
    k["Patch"] = []
    k["Quirks"].update({
        "AppleXcpmCfgLock": True,        # AMI F1: CFG Lock not known to be unlockable
        "DisableIoMapper": True,         # dump host bridge: VTdDis-
        "DisableLinkeditJettison": True,
        "PanicNoKextDump": True,
        "PowerTimeoutKernelPanic": True,
        "XhciPortLimit": False,          # unreliable on 11.3+; this EFI uses a 15-port map
    })

    # ---------------- Misc ----------------
    m = p["Misc"]
    m["Boot"].update({
        "HideAuxiliary": True, "PickerMode": "External", "PickerVariant": "Acidanthera\\GoldenGate",
        "PickerAttributes": 17, "ShowPicker": True, "Timeout": 5, "PollAppleHotKeys": True,
        "HibernateMode": "None",
    })
    # release = Dortania Post-Install: AppleDebug off, Target 3.
    # debug: OC log file, and SysReport. The Linux dump already has the ACPI tables; SysReport is a second copy from OpenCore.
    m["Debug"].update({
        "AppleDebug": debug, "ApplePanic": True, "DisableWatchDog": True,
        "Target": 67 if debug else 3,
        "DisplayLevel": 2147483714 if debug else 2147483650,
        "SysReport": debug,
    })
    m["Security"].update({
        "AllowSetDefault": True,
        "ScanPolicy": 0,
        "Vault": "Optional",
        "DmgLoading": "Signed",
        "BlacklistAppleUpdate": True,
        # iMac16,2 is not a T2 board. Disabled lets the Monterey installer start; Broadcom Wi-Fi
        # does not need Apple Secure Boot the way AirportItlwm does.
        "SecureBootModel": "Disabled",
    })
    m["Entries"] = []
    m["Tools"] = [{
        "Arguments": "", "Auxiliary": True, "Comment": "OpenShell", "Enabled": True,
        "Flavour": "OpenShell:UEFIShell:Shell", "FullNvramAccess": False, "Name": "UEFI Shell",
        "Path": "OpenShell.efi", "RealPath": False, "TextMode": False,
    }]

    # ---------------- NVRAM ----------------
    nv = p["NVRAM"]["Add"]["7C436110-AB2A-4BBB-A880-FE41995C9F82"]
    nv.pop("#INFO (prev-lang:kbd)", None)
    # -uia_exclude_xhc: USBInjectAll stays off XHC so the 15-port USBMap remains in charge there.
    common = "keepsyms=1 -uia_exclude_xhc " + " ".join(WLAN_BOOT_ARGS)
    nv["boot-args"] = (f"-v {common} debug=0x100 -liludbgall msgbuf=1048576" if debug else common)
    nv["prev-lang:kbd"] = "en-US:0"
    nv["csr-active-config"] = bytes.fromhex("00000000")
    p["NVRAM"]["Delete"]["7C436110-AB2A-4BBB-A880-FE41995C9F82"] = [
        "boot-args", "ForceDisplayRotationInEFI", "csr-active-config", "prev-lang:kbd"]

    # ---------------- PlatformInfo ----------------
    g = p["PlatformInfo"]["Generic"]
    g.update({"SystemProductName": SMBIOS_MODEL,
              "SystemSerialNumber": "", "MLB": "", "SystemUUID": "", "ROM": b"",
              "ProcessorType": 0, "SpoofVendor": True})
    if smbios_path:
        s = plistlib.load(open(smbios_path, "rb"))
        assert s["SystemProductName"] == SMBIOS_MODEL, "SMBIOS model mismatch"
        for key in ("SystemSerialNumber", "MLB", "SystemUUID", "ROM"):
            g[key] = s[key]
    p["PlatformInfo"]["UpdateSMBIOSMode"] = "Create"

    # ---------------- UEFI ----------------
    u = p["UEFI"]
    u["Drivers"] = [
        drv("OpenRuntime.efi", "Required"),
        drv("HfsPlus.efi", "HFS+ (installer USB + Recovery)"),
        drv("OpenCanopy.efi", "GUI picker"),
        drv("ResetNvramEntry.efi", "Reset NVRAM picker entry"),
        drv("AudioDxe.efi", "Boot chime via HDA (ALC269VC on 00:1b.0)"),
    ]
    # Boot chime. The WAV is pre-decoded 16-bit PCM, same file as the other machines.
    # Analog codec is on PciRoot(0x0)/Pci(0x1B,0x0). The GPU HDMI audio controller is Pci(0x3,0x0).
    u["Audio"].update({
        "AudioSupport": True, "AudioDevice": "PciRoot(0x0)/Pci(0x1B,0x0)", "AudioCodec": 0,
        "AudioOutMask": -1,
        "PlayChime": "Enabled", "SetupDelay": 0,
    })
    u["Quirks"].update({
        "IgnoreInvalidFlexRatio": True,  # Dortania: required on pre-Skylake
        "RequestBootVarRouting": True,
        "ReleaseUsbOwnership": True,     # firmware keeps the xHCI/EHCI controllers otherwise
    })
    u["ReservedMemory"] = []

    p["#Hardware"] = {
        "Machine": MACHINE,
        "macOS": f"{MACOS} (Monterey)",
        "WLAN": WLAN_DESC,
        "WLAN-coupled": [f"Kernel/Add: {e['BundlePath']}" for e in k["Add"] if e["Comment"].startswith("[WLAN]")]
                        + [f"boot-args: {a}" for a in WLAN_BOOT_ARGS],
        "KnownIssues": KNOWN_ISSUES,
        "Readme": "GB-BXi7-5775/README.md",
    }

    with open(out, "wb") as f:
        plistlib.dump(p, f)
    print(f"config.plist ({flavour}{', +SMBIOS' if smbios_path else ', blank SMBIOS'}) -> {out}")


if __name__ == "__main__":
    if sys.argv[1:] == ["--layout"]:
        print(LAYOUT)
    else:
        main(*sys.argv[1:])
