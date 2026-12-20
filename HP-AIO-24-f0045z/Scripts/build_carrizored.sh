#!/bin/bash
# Build CarrizoRed 0.3.0 with the per-frame trace IOLog left off unless boot-args contain -crdbg.
# Stock 0.3.0 prints every traced display call (fbVBlank, fbVUpdate, fbDequeue, swsubmit, hwsubmit).
# On this machine that is several hundred kernel log lines a second, and logd stays busy.
# The stage wrappers stay installed: they also reload CP microcode, count flips and run the other fixes.
# -crnotrace would skip those wrappers, so it is not the quiet switch.
#
# usage: Scripts/build_carrizored.sh RELEASE|DEBUG <output CarrizoRed.kext>
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
FLAV="${1:-}"
OUT="${2:-}"
case "$FLAV" in RELEASE|DEBUG) ;; *) echo "usage: $0 RELEASE|DEBUG <out.kext>" >&2; exit 1 ;; esac
[ -n "$OUT" ] || { echo "usage: $0 RELEASE|DEBUG <out.kext>" >&2; exit 1; }

REF="${UNIFIEDRED:-$HOME/Projects/Hacktinosh/References/UnifiedRed}"
RES="${RESOURCES:-$HOME/Projects/Hacktinosh/Resources}"
KSDK="${MACKERNELSDK:-$RES/MacKernelSDK}"
LILU_ZIP="$RES/Kexts/acidanthera/Lilu-1.7.2-DEBUG.zip"

[ -d "$REF/.git" ] || { echo "UnifiedRed git tree missing at $REF" >&2; exit 1; }
git -C "$REF" rev-parse -q --verify v0.3.0 >/dev/null || { echo "UnifiedRed tag v0.3.0 missing in $REF" >&2; exit 1; }
[ -f "$KSDK/Library/x86_64/libkmod.a" ] || { echo "MacKernelSDK missing at $KSDK" >&2; exit 1; }
[ -f "$LILU_ZIP" ] || { echo "Lilu DEBUG zip missing at $LILU_ZIP" >&2; exit 1; }

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

git -C "$REF" archive v0.3.0 | tar -x -C "$WORK"
unzip -q "$LILU_ZIP" -d "$WORK/lilu"
ln -s "$WORK/lilu/Lilu.kext" "$WORK/Lilu.kext"
ln -s "$KSDK" "$WORK/MacKernelSDK"

python3 -I - "$WORK/CarrizoRed/kern_cr.cpp" <<'PY'
import pathlib, sys
path = pathlib.Path(sys.argv[1])
text = path.read_text()
old = """\t\t// New trace events (written lock-free by the wrappers).
\t\tuint32_t head = __atomic_load_n(&traceHead, __ATOMIC_RELAXED);
\t\tif (head - printed > TraceRingSize) {
\t\t\tIOLog("CarrizoRed: (%u trace events dropped)\\n", head - printed - static_cast<uint32_t>(TraceRingSize));
\t\t\tprinted = head - static_cast<uint32_t>(TraceRingSize);
\t\t}
\t\tfor (; printed != head; printed++) {
\t\t\tauto &event = traceRing[printed % TraceRingSize];
\t\t\tif (event.exit)
\t\t\t\tIOLog("CarrizoRed: <- %s = 0x%x\\n", event.name, event.value);
\t\t\telse
\t\t\t\tIOLog("CarrizoRed: -> %s\\n", event.name);
\t\t}
"""
new = """\t\t// New trace events (written lock-free by the wrappers). Printing every one
\t\t// floods the kernel log: fbVBlank, fbVUpdate, fbDequeue and the submit calls
\t\t// run every frame. Keep the ring for the watchdog and the disk log, and print
\t\t// only with -crdbg.
\t\tstatic int tracePrint = -1;
\t\tif (tracePrint < 0)
\t\t\ttracePrint = checkKernelArgument("-crdbg") ? 1 : 0;
\t\tuint32_t head = __atomic_load_n(&traceHead, __ATOMIC_RELAXED);
\t\tif (!tracePrint) {
\t\t\tprinted = head;
\t\t} else {
\t\t\tif (head - printed > TraceRingSize) {
\t\t\t\tIOLog("CarrizoRed: (%u trace events dropped)\\n", head - printed - static_cast<uint32_t>(TraceRingSize));
\t\t\t\tprinted = head - static_cast<uint32_t>(TraceRingSize);
\t\t\t}
\t\t\tfor (; printed != head; printed++) {
\t\t\t\tauto &event = traceRing[printed % TraceRingSize];
\t\t\t\tif (event.exit)
\t\t\t\t\tIOLog("CarrizoRed: <- %s = 0x%x\\n", event.name, event.value);
\t\t\t\telse
\t\t\t\t\tIOLog("CarrizoRed: -> %s\\n", event.name);
\t\t\t}
\t\t}
"""
if old not in text:
    raise SystemExit("CarrizoRed 0.3.0 trace print site not found")
path.write_text(text.replace(old, new, 1))
PY

if [ "$FLAV" = DEBUG ]; then
  make -C "$WORK" DEBUG=1 -j"$(sysctl -n hw.ncpu)" GIT_COMMIT=v0.3.0-quiet
else
  make -C "$WORK" -j"$(sysctl -n hw.ncpu)" GIT_COMMIT=v0.3.0-quiet
fi

# DEBUG=1 writes build/Debug; the plain build writes build/Release.
built="$WORK/build/Release/CarrizoRed.kext"
[ "$FLAV" = DEBUG ] && built="$WORK/build/Debug/CarrizoRed.kext"
[ -x "$built/Contents/MacOS/CarrizoRed" ] || { echo "CarrizoRed build produced no binary" >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$(dirname "$OUT")"
cp -R "$built" "$OUT"
echo "built $OUT"
