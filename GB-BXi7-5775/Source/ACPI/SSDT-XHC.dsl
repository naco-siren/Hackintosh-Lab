// Route the 8-series USB2 pins to XHC before the macOS USB drivers start.
// DSDT XHC has no _INI. XSEL writes PR2/PR3 when the BIOS XHCI mode is Auto or
// Smart Auto. The _OSI patch is DSDT-only, so this _OSI("Darwin") is the real one.
DefinitionBlock ("", "SSDT", 2, "GBBRIX", "XhcSel", 0x00001000)
{
    External (_SB_.PCI0.XHC_, DeviceObj)
    External (_SB_.PCI0.XHC_.XSEL, MethodObj)

    Scope (\_SB.PCI0.XHC)
    {
        Method (_INI, 0, NotSerialized)
        {
            If (_OSI ("Darwin"))
            {
                XSEL ()
            }
        }
    }
}
