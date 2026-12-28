// plugin-type=1 on the first CPU thread.
// DSDT: Scope (_PR) { Processor (CPU0, ...) }. Cpu0Ist and CpuSsdt use the same path.
DefinitionBlock ("", "SSDT", 2, "GBBRIX", "CpuPlug", 0x00003000)
{
    External (_PR_.CPU0, ProcessorObj)

    Scope (\_PR.CPU0)
    {
        If (_OSI ("Darwin"))
        {
            Method (_DSM, 4, NotSerialized)
            {
                If (LEqual (Arg2, Zero))
                {
                    Return (Buffer (One) { 0x03 })
                }

                Return (Package (0x02)
                {
                    "plugin-type",
                    One
                })
            }
        }
    }
}
