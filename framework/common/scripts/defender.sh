#!/usr/bin/env bash
# defender.sh <file> ...: what this PC's Microsoft Defender says of each file, with today's definitions (Git Bash on Windows). It only looks: -DisableRemediation, nothing is deleted or put away.
# Before a release: our launcher, the translators, the zip. VirusTotal's Microsoft line may say otherwise for the same code (a guess, "!ml"): this is what a player's PC does. framework.md 8.2
M=$(ls -d "/c/ProgramData/Microsoft/Windows Defender/Platform/"*/MpCmdRun.exe 2>/dev/null | tail -1); [ -f "$M" ] || M="/c/Program Files/Windows Defender/MpCmdRun.exe"; [ -f "$M" ] || { echo "no MpCmdRun.exe: is another antivirus in charge?"; exit 1; }
/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe -NoProfile -Command "Get-MpComputerStatus | Select-Object AMRunningMode,RealTimeProtectionEnabled,AntivirusSignatureVersion | Format-List" 2>&1 | tr -d '\r' | grep -v '^$'
bad=0; for f in "$@"; do [ -f "$f" ] || { echo "missing: $f"; bad=1; continue; }
  s=$(MSYS_NO_PATHCONV=1 timeout 300 "$M" -Scan -ScanType 3 -File "$(cygpath -w "$f")" -DisableRemediation 2>&1 | tr -d '\r'); if grep -q "found no threats" <<< "$s"; then echo "clean: $f"; else echo "FLAGGED: $f"; grep -i "threat\|error\|fail" <<< "$s" | head -5; bad=1; fi; done; exit $bad
