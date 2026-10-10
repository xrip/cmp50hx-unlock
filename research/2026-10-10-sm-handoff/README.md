# Final SM research sources, 2026-10-10

These are copies of the last local probe scripts, preserved for review. They
are experiments, not supported unlock installers. They did not activate extra
SMs. See ../../HANDOFF.md and ../../findings.md for results and recovery state.

- `159-*`: native SEC2 mailbox write/read positive-control attempt.
- `160-*`: raw GPC0 TPC-mask write before owner release.
- `161-*`: reconfiguration-window, raw-mask, and gate sequence.
- `162-read-handoff-registers.py`: host BAR0 snapshots; requires Linux/root.
- `163-restore-vendor-modules.py`: exact-hash recovery of the normal modules.
- `smid-census.py`: CUDA Driver API/PTX census of actually dispatched SM IDs.

The prepare/manage/recovery scripts write source or installed module files.
They are tied to the original host, kernel, BDF and SHA256 hashes. The `stage`
mode replaces modules on disk; it does not replace the running driver. A reboot
was needed in this session. Do not run these as a generic setup command.

Preparation depends on an existing research source tree at
`/home/xrip/tmp/cmp50-sec2-fresh-meta-gpc2-readback-20261010/source`.
That tree and the probe build logs, generated patches, manifests and backup
modules remain on the original host under `/home/xrip/tmp`. This directory alone
is not a standalone reproduction package. The normal restored driver hashes
differ from the research baseline hashes expected by the manage scripts.

The census does launch GPU work. BAR0 snapshots only read register values but
still use a mapped hardware aperture. The machine was released for other tasks;
coordinate access before any further checks or experiments.
