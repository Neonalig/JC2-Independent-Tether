# JC2 Independent Tether

Preview for the Win32 Steam executable 1.0.0.2. Use the bound Grapple action for traversal and Dual-Hook. Rico can grapple while one completed tether stays connected. A successful new tether replaces the previous one. F9 releases the completed tether, and F10 opens Independent Tether Settings during play.

The ASI attaches its grapple callbacks on the first update of a live player controller. It changes callback pointers on non-executable pages. During a player grapple, it preserves the completed wire across the game's aim, fire, and impact callbacks. Overlapping callbacks share the active preservation scope without waiting on each other. When Rico starts a replacement from an existing grapple, the ASI suspends the reel while Grapple is held and uses the game's tether aim for the second target.

See [installation and playtest steps](INSTALL.md).

## Capture an exit

Start JC2 to the main menu, then run `tools/Capture-JC2Exit.ps1`. Load the save once ProcDump attaches. The capture folder under `build/captures/` contains mini dumps and plugin logs. ProcDump can capture an unhandled exception or a process exit, including exit code zero.

The script uses Microsoft Sysinternals ProcDump from `build/tools/ProcDump/` or PATH. To use another copy, pass `-ProcDump <path-to-procdump.exe>`.

On first run, review the license in `ProcDump.log`. If you agree, run `& .\build\tools\ProcDump\procdump.exe -accepteula -?` from the project root, then retry the capture.

## Build

```powershell
cmake -S . -B build -A Win32
cmake --build build --config RelWithDebInfo
ctest --test-dir build -C RelWithDebInfo --output-on-failure
cmake --install build --config RelWithDebInfo --prefix releases/0.1.6-preview
```
