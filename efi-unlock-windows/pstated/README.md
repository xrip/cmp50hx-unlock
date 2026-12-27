# nvidia-pstated.exe (idle power daemon)

Prebuilt Windows daemon (NVAPI `SetForcePstate` + NVML utilization
polling) that pins the CMP 50HX to its low-power P-state at idle and
releases it under load (options: `--help` — sleep interval, utilization
and temperature thresholds, fan scripts). Default run (no arguments)
matches the maintainer's previous per-user autostart setup.

The installer embeds this binary (`embed/nvidia-pstated.exe`, synced
from this directory by `tools/build-windows.ps1` / CI), extracts it to
`%ProgramData%\50HXUnlock\nvidia-pstated.exe` and starts it right after
a successful PCIe Gen3/Gen2 training run (logon task included) — so the
card idles at P8 instead of ~60 W, and the daemon is no longer tied to
the per-user Run-key autostart entry. Uninstall stops the process and
removes the extracted copy.

SHA-256 (as committed): `fc6ef96ebf84046dcff5771543e04ce72779e1ffc56bd027340bc786f1a1675d`
