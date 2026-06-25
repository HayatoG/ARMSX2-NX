#!/usr/bin/env bash
# ARMSX2-NX → Switch netload + live log capture (nxlink).
#
# On the Switch: open Sphaira (or hbmenu) and start the netloader / "netload" so it
# listens for an incoming NRO. Then run this from the host.
#
# Usage:
#   ./switch/deploy.sh                 # auto-discover the Switch via UDP broadcast
#   ./switch/deploy.sh 192.168.1.42    # target a specific IP
#
# Requires a Windows Firewall INBOUND rule for nxlink.exe (UDP 28280) — already present
# on this machine. nxlink streams the app's stdout/stderr back over the link (-s).

set -e

NXLINK="/c/devkitPro/tools/bin/nxlink.exe"
NRO="${ARMSX2_NRO:-/d/armsx2-build/switch-app/armsx2nx.nro}"
IP="$1"
LOG="/d/armsx2-build/nxlink_live.log"

[ -x "$NXLINK" ] || { echo "ERROR: nxlink not found at $NXLINK" >&2; exit 1; }
[ -f "$NRO" ]   || { echo "ERROR: nro not found at $NRO (build first: ./switch/build-docker.sh build)" >&2; exit 1; }

echo "=== ARMSX2-NX deploy ==="
echo "NRO: $NRO ($(du -h "$NRO" | cut -f1))"
echo "Log: $LOG"

# -s : server/stdio mode (keep connection, stream the app's logs)
# -r : retry count while waiting for the Switch to accept
ARGS=(-s -r 20)
if [ -n "$IP" ]; then
    echo "Target: $IP (explicit)"
    ARGS+=(-a "$IP")
else
    echo "Target: UDP broadcast auto-discovery (Switch must be in netload listen mode)"
fi

echo ""
echo ">>> Make sure the Switch is showing the netloader 'waiting' screen, then this will push."
echo ">>> Live logs stream below; Ctrl-C to stop."
echo ""

# Tee the live log so we can read the full output afterwards (heuristic: read the WHOLE log).
"$NXLINK" "${ARGS[@]}" "$NRO" 2>&1 | tee "$LOG"
