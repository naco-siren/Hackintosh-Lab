/*
 * SSDT-EC-USBX for the HP All-in-One 24-f0xx (board 8430, A9-9425).
 *
 * macOS (Catalina and later) expects an ACPI device named "EC" for USB power management. The real embedded controller
 * is EC0 (PNP0C09) under \_SB.PCI0.SBRG (Linux dump: "\_SB_.PCI0.SBRG.EC0_: EC: Used to handle transactions and
 * events", GPE 0x03), so a do-nothing "EC" goes next to it and EC0 stays untouched. USBX supplies the USB power
 * properties macOS normally gets from Apple firmware. Both exist only under macOS (_OSI("Darwin")).
 *
 * Same layout as UnifiedRed's docs/opencore/SSDT-EC-USBX-LAPTOP.dsl for the ASUS D509BA, whose AMI firmware puts
 * EC0 at the same path.
 * Compile: iasl SSDT-EC-USBX.dsl
 */
DefinitionBlock ("", "SSDT", 2, "HACK", "SsdtEC", 0x00001000)
{
    External (_SB_.PCI0.SBRG, DeviceObj)

    Scope (\_SB.PCI0.SBRG)
    {
        Device (EC)
        {
            Name (_HID, "ACID0001")  // _HID: Hardware ID
            Method (_STA, 0, NotSerialized)  // _STA: Status
            {
                If (_OSI ("Darwin"))
                {
                    Return (0x0F)
                }
                Else
                {
                    Return (Zero)
                }
            }
        }
    }

    Scope (\_SB)
    {
        Device (USBX)
        {
            Name (_ADR, Zero)  // _ADR: Address
            Method (_DSM, 4, NotSerialized)  // _DSM: Device-Specific Method
            {
                If ((Arg2 == Zero))
                {
                    Return (Buffer (One)
                    {
                         0x03
                    })
                }

                Return (Package (0x08)
                {
                    "kUSBSleepPowerSupply",
                    0x13EC,
                    "kUSBSleepPortCurrentLimit",
                    0x0834,
                    "kUSBWakePowerSupply",
                    0x13EC,
                    "kUSBWakePortCurrentLimit",
                    0x0834
                })
            }

            Method (_STA, 0, NotSerialized)  // _STA: Status
            {
                If (_OSI ("Darwin"))
                {
                    Return (0x0F)
                }
                Else
                {
                    Return (Zero)
                }
            }
        }
    }
}
