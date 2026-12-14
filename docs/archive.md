# Archive: the retired Secure mode

The old Secure mode is gone from this tree. It had Texzel's own bootloaders, b0, its own signing keys and a cable flash with a probe.
The SWD and cable flash work, the own bootloaders, b0 and the public keys are kept at the git tag `archive/secure-mode-2026-11` of this repository.
To read a file from the archive, run `git show archive/secure-mode-2026-11:docs/hw-flash-sec11.md`.
To see every file of that tag, run `git ls-tree -r --name-only archive/secure-mode-2026-11`.
The private keys were never in the repository. The owner keeps them offline until no board trusts them (no board does).
