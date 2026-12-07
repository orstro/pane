# PawnIO components

pane ships these unmodified binaries to read Intel CPU temperature:

| File | Origin | License |
| --- | --- | --- |
| `PawnIOSetup.exe` | https://github.com/namazso/PawnIO (release installer) | GPL-2.0 |
| `IntelMSR.bin` | https://github.com/namazso/PawnIO.Modules | LGPL-2.1-or-later |

`PawnIOSetup.exe` is Authenticode-signed by its author. It installs the
PawnIO kernel driver; pane runs it silently only from its elevated helper
process (`pane.exe --temps-helper <pid>`), and only when the driver is not
already present. The driver is compatible with HVCI / the Windows vulnerable
driver blocklist.

The PawnIO driver is licensed under the GNU General Public License version 2
with the independent-module exception. pane talks to it only through the
public device IO control interface; it does not link against PawnIOLib.

`IntelMSR.bin` is a PawnIO module loaded at runtime through
`IOCTL_PIO_LOAD_BINARY`; it is licensed under the GNU Lesser General Public
License version 2.1 or later.

Source code for the exact binaries:

- https://github.com/namazso/PawnIO
- https://github.com/namazso/PawnIO.Modules
- https://github.com/a1ive/nwinfo (redistributes the same pair; Unlicense)

Full license texts are in `GPL-2.0.txt` and `LGPL-2.1.txt` in this directory.

SHA-256:

```
30a5a302283de1e080dfee99e686eca91d7e53e911095cb91a320fb961f1ce12  IntelMSR.bin
1f519a22e47187f70a1379a48ca604981c4fcf694f4e65b734aaa74a9fba3032  PawnIOSetup.exe
```
