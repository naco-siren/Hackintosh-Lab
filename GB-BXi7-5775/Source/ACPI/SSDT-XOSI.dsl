// XOSI answers the DSDT _OSI queries after the DSDT-only _OSI -> XOSI patch.
// PCI0._INI sets OSYS from Windows 2009/2012/2013. PCI0._OSC calls XHC.XSEL only
// when OSYS >= 0x07DC (Windows 8). XSEL writes PR2/PR3 and routes USB2 pins to XHC.
// macOS _OSI("Windows 2012") is false, so without this USB2 stays on EHCI.
//
// The patch is DSDT-only, so SSDT-PLUG and SSDT-EC-USBX still call the real _OSI.
// This method does not call _OSI, so a later all-table rename cannot recurse.
DefinitionBlock ("", "SSDT", 2, "GBBRIX", "XOSI", 0x00001000)
{
    Method (XOSI, 1, NotSerialized)
    {
        If (LEqual (Arg0, "Darwin"))
        {
            Return (Ones)
        }

        If (LEqual (Arg0, "Processor Aggregator Device"))
        {
            Return (Ones)
        }

        Store (Package ()
        {
            "Windows 2009",
            "Windows 2012",
            "Windows 2013"
        }, Local0)
        Return (LNotEqual (Match (Local0, MEQ, Arg0, MTR, Zero, Zero), Ones))
    }
}
