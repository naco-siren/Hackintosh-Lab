#!/usr/bin/env python3
"""Build config.plist for HP All-in-One 24-f0045z (A9-9425 Stoney Ridge / Radeon R5 / FCH) -> macOS Ventura.

Base: OpenCore 1.0.8 Docs/Sample.plist, then overridden per Dortania's AMD Family 15h guide (AMD/fx.md) and the
reference EFI of UnifiedRed (References/UnifiedRed/scripts/build_efi_d509ba.py, ASUS D509BA: the same A9-9425, iGPU
1002:98e4 rev 0xDA and FCH xHCI 1022:7914, on AMI firmware with EC0 at the same path). Every choice that differs from
Sample.plist carries its reason inline; "dump" means Source/dump-20261219-0958 (Fedora 45, BIOS F.20).

The DSDT-dependent parts were first written from AMD's reference firmware as found on the D509BA and Dell Inspiron
3475 (an AIO with the same APU family), then checked against this machine's tables: Source/SysReport-20261219/ (the
DEBUG build's SysReport; "DSDT" below means that dump).

usage: make_config.py <Sample.plist> <AMD_Vanilla patches.plist> <out config.plist> <release|debug> [smbios.local.plist]
       make_config.py --layout      -> prints "<macOS>/<WLAN>" (the EFIs/ sub-path build.sh uses)
"""
import plistlib
import sys

# What this EFI is for. build.sh derives the EFIs/<macOS>/<WLAN>/ path from LAYOUT, and the same values land in
# config.plist "#Hardware" (keys starting with '#' are comments to OpenCore), so a copied-out EFI still says which
# machine/card it needs.
MACHINE = "HP All-in-One 24-f0045z (board 8430; AMD A9-9425 Stoney Ridge, Radeon R5 1002:98e4)"
MACOS = "13"
WLAN = "8260NGW"
WLAN_DESC = "Intel Dual Band Wireless-AC 8260 (8260NGW): Wi-Fi PCIe 8086:24f3 + USB Bluetooth 8087:0a2b; not the stock RTL8821CE"
WLAN_BOOT_ARGS = []
# Intel Bluetooth on Ventura: with all three kexts loaded, Bluetooth did nothing on the first boot. These NVRAM
# variables are the fix reported for that on Ventura (IntelBluetoothFirmware issues #438/#441: bluetoothd then accepts
# the card as a third-party dongle). Zeroed values, also listed under NVRAM Delete so a config change replaces them.
WLAN_NVRAM = {
    "bluetoothInternalControllerInfo": bytes(14),
    "bluetoothExternalDongleFailed": bytes(1),
}
LAYOUT = f"{MACOS}/{WLAN}"
KNOWN_ISSUES = [
    "Graphics rely on UnifiedRed 0.3.0, an experimental pre-release (expect the odd panic or black screen). "
    "Black screen: add -crnoaccel (display only). -croff disables it.",
    "Touchscreen is driven by MelfasTrackpad.kext alone. One finger is an absolute pointer; two or more fingers are a Magic Trackpad 2, so the standard gestures come from macOS. Quit MelfasTouch if it is still installed.",
    "Sleep untested.",
]

SMBIOS_MODEL = "iMac19,1"
CORE_COUNT = 2              # A9-9425: 2 cores, 2 threads (dump cpuinfo: "cpu cores : 2")
IGPU_DEVICE_ID = bytes.fromhex("EF670000")   # Polaris 11 0x67EF (UnifiedRed README "Setup", step 2)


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


def acpi_patch(comment, find, replace, count):
    return {"Base": "", "BaseSkip": 0, "Comment": comment, "Count": count, "Enabled": True,
            "Find": bytes.fromhex(find), "Limit": 0, "Mask": b"", "OemTableId": b"", "Replace": bytes.fromhex(replace),
            "ReplaceMask": b"", "Skip": 0, "TableLength": 0, "TableSignature": b"DSDT"}


def amd_vanilla(path):
    patches = plistlib.load(open(path, "rb"))["Kernel"]["Patch"]
    cores = [p for p in patches if "cpuid_cores_per_package" in p["Comment"]]
    assert len(cores) == 4, f"expected 4 core-count patches in AMD_Vanilla, found {len(cores)}"
    for p in cores:  # byte 1 of Replace is the core count (AMD_Vanilla README)
        rep = bytearray(p["Replace"])
        rep[1] = CORE_COUNT
        p["Replace"] = bytes(rep)
    return patches


def main(sample, vanilla, out, flavour, smbios_path=None):
    debug = flavour == "debug"
    p = plistlib.load(open(sample, "rb"))

    # ---------------- ACPI ----------------
    p["ACPI"]["Add"] = [
        ssdt("SSDT-EC-USBX.aml", "Fake EC next to EC0 under SBRG + USBX (hand-made, Source/ACPI)"),
        # FCHXHCIFix 1.1.0 release zip, Install steps 5-7. HPET._STA returns 0x0F only if OSVR >= 0x0C (DSDT), and
        # OSVR comes from _OSI ("Windows ..."); macOS needs the HPET (D509BA: dead keyboard/USB without it).
        ssdt("SSDT-XOSI.aml", "XOSI: firmware sees Windows 10 under macOS (FCHXHCIFix 1.1.0; with _OSI -> XOSI)"),
        # Windows 8+ mode arms the FCH xHCI/EHCI D3cold flags macOS can't come back from (Dell 3475: USB 2 dead).
        # The DSDT has both, as \XHCD and \EHCD.
        ssdt("SSDT-FCHXHCI.aml", "Clear XHCD/EHCD under macOS (FCHXHCIFix 1.1.0; needed with SSDT-XOSI)"),
        ssdt("SSDT-FCHSLEEP.aml", "Keep EHCI powered through _PTS so it doesn't wake S3 at once (FCHXHCIFix 1.1.0)"),
        # eDP panel (dump: card1-eDP-1, backlight amdgpu_bl1). Without PNLF the panel attaches as AppleDisplay:
        # no brightness slider (UnifiedRed README "Brightness"; docs/opencore/SSDT-PNLF.dsl).
        ssdt("SSDT-PNLF.aml", "Backlight device for the eDP panel (UnifiedRed 0.3.0 release asset)"),
    ]
    p["ACPI"]["Delete"] = []
    p["ACPI"]["Patch"] = [
        # OpenCore log: 22 replacements, _PTS 1, GHUB 1.
        acpi_patch("_OSI -> XOSI (pairs with SSDT-XOSI)", "5F4F5349", "584F5349", 0),
        acpi_patch("_PTS -> ZPTS, definition only (pairs with SSDT-FCHSLEEP)", "5F50545301", "5A50545301", 1),
        # FCHXHCIFix README "USB 2 hub port marked not connectable" (Dell Inspiron 3475 AIO): EHC1.RHUB.GHUB _UPC
        # starting with Zero hides the FCH's internal USB 2 hub 0438:7900 from macOS. This DSDT has the same bug.
        # Behind the hub (dump lsusb): the Logitech receiver (keyboard + mouse), Intel Bluetooth, the webcam.
        acpi_patch("EHC1 GHUB _UPC: connectable", "47485542085F41445201085F555043120704000AFF0000",
                   "47485542085F41445201085F555043120704010AFF0000", 1),
        # XHC0.RHUB.PRT8 _UPC starts with Zero (DSDT), so macOS never enumerates that port. Its child devices are
        # PRT1 and PRT3, the same ports Linux sees on the Genesys hub (dump lsusb: touchscreen on hub port 1, card
        # reader on hub port 3). Find is PRT8 + _ADR 8 + that _UPC; one match in the DSDT.
        acpi_patch("XHC0 PRT8 _UPC: connectable (Genesys hub: touchscreen, card reader)",
                   "50525438085F4144520A08085F555043120704000AFF0000",
                   "50525438085F4144520A08085F555043120704010AFF0000", 1),
    ]

    # ---------------- Booter ----------------
    b = p["Booter"]
    b["MmioWhitelist"] = []
    b["Patch"] = []
    # The firmware publishes a Memory Attributes Table (dump dmesg: "efi: ... MEMATTR=0xdc34c018"; the D509BA had
    # none). Dortania (config.plist/coffee-lake.md): with a MAT use RebuildAppleMemoryMap + SyncRuntimePermissions and
    # turn EnableWriteUnprotector off (they conflict). If boot stops at "EB|LOG:EXITBS:START", go back to the D509BA's
    # set: EnableWriteUnprotector on, the other two off.
    b["Quirks"].update({
        "AvoidRuntimeDefrag": True, "DevirtualiseMmio": False, "EnableSafeModeSlide": True,
        "EnableWriteUnprotector": False, "ProvideCustomSlide": True, "RebuildAppleMemoryMap": True,
        "SetupVirtualMap": True, "SyncRuntimePermissions": True,
    })

    # ---------------- DeviceProperties ----------------
    # Apple's Polaris drivers only match their own device IDs; UnifiedRed adapts them to the Stoney iGPU (00:01.0).
    # PciRoot(0x0): PCI0 _UID is Zero (DSDT), and SysReport PCIInfo lists the iGPU at PciRoot(0x0)/Pci(0x1,0x0).
    p["DeviceProperties"] = {"Add": {
        "PciRoot(0x0)/Pci(0x1,0x0)": {"device-id": IGPU_DEVICE_ID},
    }, "Delete": {}}

    # ---------------- Kernel ----------------
    k = p["Kernel"]
    k["Add"] = [
        kext("Lilu.kext", "Patch engine (must be first)"),
        kext("VirtualSMC.kext", "SMC emulator"),
        # EC0 has fields wider than a byte, which AppleACPIEC can't read; on UnifiedRed's HP Kabini laptops the
        # EC's _REG failed without it. In the D509BA reference EFI too.
        kext("ECEnabler.kext", "Multi-byte EC field reads"),
        # UnifiedRed 0.3.0 is the newest release; it predates the rename, so the bundle is still CarrizoRed.kext
        # (boot-args keep their -cr names either way). It also names the GPU and CPU in About This Mac.
        # Scripts/build_carrizored.sh rebuilds that tag and stops the per-frame trace IOLog unless -crdbg.
        kext("CarrizoRed.kext", "UnifiedRed 0.3.0: Stoney iGPU on Apple's Polaris drivers (display + Metal)"),
        # Codec ALC236 on the AMD HDA controller 1022:157a (DSDT: PCI0.AZAL, 00:09.2). AppleHDAController only starts
        # on controllers in its own table; AppleALC patches AMD into it for the Zen IDs 1457/1487/15E3 only
        # (Controllers.plist 1.9.8), and with AppleALC + alcid=3 System Information listed no audio device at all.
        # VoodooHDA 3.7.1-alpha embeds IOAudioFamily, so OpenCore can inject it (the binary imports no IOAudioFamily
        # symbols). Bundle VoodooHDA_BL.kext. Its stock personalities don't match this machine: "VoodooHDA" matches
        # IOName HDAS (ours is AZAL / pci1022,157a) and "VoodooHDA-HDMI" also requires IOPCIMatch 0xAA001002.
        # build.sh adds a personality with IOPCIMatch 0x157a1022. First boot with the stock plist: kext absent from
        # kextstat, System Information audio empty (aio-diagnose-20261219-1150).
        kext("VoodooHDA_BL.kext", "Audio: ALC236 on 1022:157a (VoodooHDA 3.7.1-alpha, IOPCIMatch patched in)"),
        kext("RealtekRTL8111.kext", "Ethernet RTL8111H 10ec:8168 (dump: XID 541)"),
        # The FCH xHCI's interrupts never reach macOS; without this USB runs off a 2 s fallback timer (FCHXHCIFix
        # README). Also attaches FCHHubSleep to the internal hub 0438:7900 for sleep.
        kext("FCHXHCIFix.kext", "USB: service the FCH xHCI 1022:7914, whose interrupts are lost"),
        # ---- Intel 8260NGW. AirportItlwm builds are per macOS version: this one is the Ventura build, gated to
        # Darwin 22. It needs IO80211FamilyLegacy, which Apple Secure Boot provides (SecureBootModel below).
        kext("AirportItlwm.kext", "Wi-Fi 8086:24f3 (AirportItlwm 2.3.0, Ventura build)",
             min_kernel="22.0.0", max_kernel="22.99.99", wlan=True),
        # IntelBluetoothFirmware README, macOS 12+: IntelBluetoothFirmware + IntelBTPatcher + BlueToolFixup
        # (not IntelBluetoothInjector, which is for 11 and older). 8087:0a2b loads ibt-11-5 (dump dmesg).
        kext("BlueToolFixup.kext", "Monterey+: Bluetooth host fixup", min_kernel="21.0.0", wlan=True),
        kext("IntelBluetoothFirmware.kext", "Bluetooth 8087:0a2b firmware upload", wlan=True),
        kext("IntelBTPatcher.kext", "Bluetooth: HCI fixes for Intel on macOS 12+", wlan=True),
        # The kext matches the Melfas IOHIDInterface, reads report 0x10, publishes an absolute
        # pointer for one finger, and publishes a Magic Trackpad 2 (USB product 0x0265) for two
        # or more fingers. Userspace cannot publish those virtual HID devices without Apple's
        # restricted entitlement.
        kext("MelfasTrackpad.kext", "Touchscreen: absolute pointer and Magic Trackpad 2"),
    ]
    k["Block"] = []
    k["Force"] = []
    # FCHXHCIFix README Install step 4: AppleUSBXHCI::reset() waits 100 ms for HCRST, this controller needs ~105 ms,
    # so macOS powers it off. Limit 2048: the bytes are 571 bytes into reset() on Sequoia, 1078 on Monterey.
    xhci_reset = {
        "Arch": "x86_64", "Base": "__ZN12AppleUSBXHCI5resetEv", "Comment": "AppleUSBXHCI reset() timeout 100 -> 1000 ms",
        "Count": 1, "Enabled": True, "Find": bytes.fromhex("BF64000000BE40420F00"),
        "Identifier": "com.apple.driver.usb.AppleUSBXHCI", "Limit": 2048, "Mask": b"", "MaxKernel": "",
        "MinKernel": "20.0.0", "Replace": bytes.fromhex("BFE8030000BE40420F00"), "ReplaceMask": b"", "Skip": 0,
    }
    k["Patch"] = amd_vanilla(vanilla) + [xhci_reset]
    k["Emulate"].update({"DummyPowerManagement": True})   # AMD: no AppleIntelCPUPowerManagement (fx.md)
    k["Quirks"].update({
        "DisableIoMapper": False,          # AMD-Vi, not VT-d
        "DisableLinkeditJettison": True,
        "LapicKernelPanic": True,          # Dortania: HP systems
        "PanicNoKextDump": True,
        "PowerTimeoutKernelPanic": True,
        "ProvideCurrentCpuInfo": True,     # AMD: TSC/FSB values for the kernel (fx.md)
        "XhciPortLimit": False,            # 4 + 4 xHCI ports (dump lsusb): under the 15-port limit
    })
    k["Scheme"].update({"FuzzyMatch": True, "KernelArch": "x86_64", "KernelCache": "Auto"})

    # ---------------- Misc ----------------
    m = p["Misc"]
    m["Boot"].update({
        "HideAuxiliary": True, "PickerMode": "External", "PickerVariant": "Acidanthera\\GoldenGate",
        "PickerAttributes": 17, "ShowPicker": True, "Timeout": 5, "PollAppleHotKeys": True,
        "HibernateMode": "None",
    })
    # release = Dortania Post-Install "Fixing Resolution and Verbose": AppleDebug off, Target 3.
    # debug: + DEBUG_INFO so the on-ESP opencore-*.txt log is useful, and SysReport (DEBUG OpenCore only): dumps
    # the ACPI tables, PCI and audio codec info to EFI/SysReport on the first boot. The dump has no DSDT, and every
    # ACPI guess above (_OSI, XHCD/EHCD, _PTS, GHUB, PCI0 _UID) gets checked against it.
    m["Debug"].update({"AppleDebug": debug, "ApplePanic": True, "DisableWatchDog": True,
                       "Target": 67 if debug else 3,
                       "DisplayLevel": 2147483714 if debug else 2147483650,
                       "SysReport": debug})
    m["Security"].update({
        "AllowSetDefault": True,
        "ScanPolicy": 0,
        "Vault": "Optional",
        "DmgLoading": "Signed",
        # Default (= x86legacy on iMac19,1): Apple Secure Boot loads IO80211FamilyLegacy, which AirportItlwm needs
        # on Ventura; with Disabled it would have to be force-loaded (UnifiedRed's build_efi_hp.py, same reason).
        "SecureBootModel": "Default",
    })
    m["Entries"] = []
    m["Tools"] = [{
        "Arguments": "", "Auxiliary": True, "Comment": "OpenShell (dmpstore -all -s fs0:\\nvram.bin for panic text)",
        "Enabled": True, "Flavour": "OpenShell:UEFIShell:Shell", "FullNvramAccess": False, "Name": "UEFI Shell",
        "Path": "OpenShell.efi", "RealPath": False, "TextMode": False,
    }]

    # ---------------- NVRAM ----------------
    nv = p["NVRAM"]["Add"]["7C436110-AB2A-4BBB-A880-FE41995C9F82"]
    nv.pop("#INFO (prev-lang:kbd)", None)
    # npci=0x3000: AMD without an "Above 4G decoding" BIOS option (fx.md; the D509BA and HP Kabini EFIs too).
    # debug: -crdbg = UnifiedRed's debug log, and the per-frame CarrizoRed trace. debug=0x100 keeps a panic on screen.
    common = "keepsyms=1 npci=0x3000"
    nv["boot-args"] = (f"-v {common} debug=0x100 -liludbgall msgbuf=1048576 -crdbg" if debug else common) + \
        "".join(" " + a for a in WLAN_BOOT_ARGS)
    nv["prev-lang:kbd"] = "en-US:0"
    nv["csr-active-config"] = bytes.fromhex("00000000")
    nv.update(WLAN_NVRAM)
    p["NVRAM"]["Delete"]["7C436110-AB2A-4BBB-A880-FE41995C9F82"] = [
        "boot-args", "ForceDisplayRotationInEFI", "csr-active-config", "prev-lang:kbd", *WLAN_NVRAM]

    # ---------------- PlatformInfo ----------------
    # iMac19,1: Ventura-supported, shipped with Polaris. Not MacPro7,1 / iMacPro1,1 / MacPro6,1: AppleIntelMCEReporter
    # matches those board-ids and panics on AMD CPUs (UnifiedRed docs/TEST_MACHINES.md, D509BA attempts 1-2).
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
        # Apple's HFS+ driver (OcBinaryData) instead of OpenHfsPlus: on the D509BA's FCH USB the firmware took 112 s
        # to load the installer's BootKernelExtensions.kc through OpenHfsPlus.
        drv("HfsPlus.efi", "HFS+ (installer USB + Recovery)"),
        drv("OpenCanopy.efi", "GUI picker"),
        drv("ResetNvramEntry.efi", "Reset NVRAM picker entry"),
        drv("AudioDxe.efi", "Boot chime via HDA (ALC236 on 1022:157a)"),
    ]
    # Boot chime, same recipe as the other machines. The WAV is pre-decoded 16-bit PCM: some codecs reject the
    # 32-bit float PCM from OpenCore's MP3 decoder. The analog codec is on the AMD HDA controller 1022:157a,
    # PciRoot(0x0)/Pci(0x9,0x2) (Source/SysReport-20261219/PCIInfo.txt). The GPU's HDMI audio is a different
    # device, Pci(0x1,0x1), and is not the speaker path.
    u["Audio"].update({
        "AudioSupport": True, "AudioDevice": "PciRoot(0x0)/Pci(0x9,0x2)", "AudioCodec": 0,
        "AudioOutMask": -1,          # every output AudioDxe finds on that controller
        "PlayChime": "Enabled", "SetupDelay": 0,
    })
    # Fusion Drive (SSD + HDD, both on the FCH SATA controller). JumpStart loaded apfs.efi, then connected it to one
    # tier's partition only ("OCJS: Connecting normally with disconnection APFS driver on handle ..."); the other tier
    # was connected before apfs.efi existed, so the container never assembled: no APFS volume in "Adding fs", no
    # macOS Installer entry after the installer's first stage. GlobalConnect reconnects every handle once apfs.efi is
    # in (Configuration.pdf: "the only way to access APFS partitions on certain firmware, such as ... older HP").
    u["APFS"].update({"GlobalConnect": True})
    u["Quirks"].update({
        "ReleaseUsbOwnership": True,     # D509BA reference: firmware keeps the FCH USB controllers otherwise
        "RequestBootVarRouting": True,
        "UnblockFsConnect": True,        # HP firmware: drives not connected by default (Dortania HP note)
    })
    u["ReservedMemory"] = []

    p["#Hardware"] = {
        "Machine": MACHINE,
        "macOS": f"{MACOS} (Ventura)",
        "WLAN": WLAN_DESC,
        "WLAN-coupled": [f"Kernel/Add: {e['BundlePath']}" for e in k["Add"] if e["Comment"].startswith("[WLAN]")]
                        + [f"boot-args: {a}" for a in WLAN_BOOT_ARGS]
                        + [f"NVRAM: {key}" for key in WLAN_NVRAM],
        "KnownIssues": KNOWN_ISSUES,
        "Readme": "HP-AIO-24-f0045z/README.md",
    }

    with open(out, "wb") as f:
        plistlib.dump(p, f)
    print(f"config.plist ({flavour}{', +SMBIOS' if smbios_path else ', blank SMBIOS'}) -> {out}")


if __name__ == "__main__":
    if sys.argv[1:] == ["--layout"]:
        print(LAYOUT)
    else:
        main(*sys.argv[1:])
