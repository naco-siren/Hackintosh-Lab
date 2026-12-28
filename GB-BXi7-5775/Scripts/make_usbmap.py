#!/usr/bin/env python3
"""USBMap.kext for GIGABYTE BRIX GB-BXi7-5775, macOS 12.

The DSDT declares XHC ports HS01-HS14 and SSP1-SSP6. USBInjectAll 0.8.1 names the
8-series SuperSpeed ports SS01-SS06 at addresses 0x10-0x15. This map stays inside
the 15-port limit: HS01-HS09 and SS01-SS06. HS09 is the internal Bluetooth radio
413c:8143.

8-series xHCI 8086:8c31 binds as AppleUSBXHCILPTH. Match the ProDesk map: provider
class plus pcidebug 0:20:0, model = the SMBIOS.

usage: make_usbmap.py <out dir>
"""
import plistlib
import sys
from pathlib import Path

USB3_A = 3
INTERNAL = 255

# name: (port address, UsbConnector, comment)
PORTS = {
    "HS01": (0x01, USB3_A, "HS01"),
    "HS02": (0x02, USB3_A, "HS02"),
    "HS03": (0x03, USB3_A, "HS03"),
    "HS04": (0x04, USB3_A, "HS04"),
    "HS05": (0x05, USB3_A, "HS05"),
    "HS06": (0x06, USB3_A, "HS06"),
    "HS07": (0x07, USB3_A, "HS07"),
    "HS08": (0x08, USB3_A, "HS08"),
    "HS09": (0x09, INTERNAL, "HS09; Bluetooth 413c:8143"),
    "SS01": (0x10, USB3_A, "SS01"),
    "SS02": (0x11, USB3_A, "SS02"),
    "SS03": (0x12, USB3_A, "SS03"),
    "SS04": (0x13, USB3_A, "SS04"),
    "SS05": (0x14, USB3_A, "SS05"),
    "SS06": (0x15, USB3_A, "SS06"),
}


def le32(n: int) -> bytes:
    return n.to_bytes(4, "little")


def main(out_dir: str) -> None:
    assert len(PORTS) <= 15, "15-port limit exceeded"
    kext = Path(out_dir) / "USBMap.kext" / "Contents"
    kext.mkdir(parents=True, exist_ok=True)
    ports = {
        name: {"name": name, "port": le32(addr), "usb-port-number": le32(addr),
               "UsbConnector": conn, "usb-port-type": conn, "Comment": cmt}
        for name, (addr, conn, cmt) in PORTS.items()
    }
    info = {
        "CFBundleDevelopmentRegion": "English",
        "CFBundleIdentifier": "com.hackintosh-lab.USBMap.BXi75775",
        "CFBundleInfoDictionaryVersion": "6.0",
        "CFBundleName": "USBMap",
        "CFBundlePackageType": "KEXT",
        "CFBundleShortVersionString": "1.0",
        "CFBundleSignature": "????",
        "CFBundleVersion": "1.0",
        "IOKitPersonalities": {
            "XHC-8c31": {
                "CFBundleIdentifier": "com.apple.driver.AppleUSBHostMergeProperties",
                "IOClass": "AppleUSBHostMergeProperties",
                "IOProviderClass": "AppleUSBXHCILPTH",
                "IOParentMatch": {"IOPropertyMatch": {"pcidebug": "0:20:0"}},
                "model": "iMac16,2",
                "IOProviderMergeProperties": {
                    "kUSBMuxEnabled": True,
                    "port-count": le32(max(addr for addr, _, _ in PORTS.values())),
                    "ports": ports,
                },
            }
        },
    }
    with open(kext / "Info.plist", "wb") as f:
        plistlib.dump(info, f)
    print(f"USBMap.kext: {len(PORTS)} ports -> {kext.parent}")


if __name__ == "__main__":
    main(sys.argv[1])
