# JC2 Independent Tether

Preview for the Win32 Steam executable 1.0.0.2. Hold Grapple to mark the first anchor. Release with a second anchor to tether the pair, or release into empty space to grapple Rico to the first anchor. A successful new tether replaces the previous one. Bind Release Tether in the game's Key Mapping menu.

The ASI attaches its grapple callbacks on the first update of a live player controller. It changes callback pointers on non-executable pages. Gameplay callbacks capture the aim samples. The stock fire action launches a player grapple after release. The player controller commits a dual tether when both anchors are valid.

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
cmake --install build --config RelWithDebInfo --prefix releases/0.1.9-preview
```

Close JC2 before installing the key-mapping row. Use the game folder from your Steam library. The tool backs up the affected bytes from the stock archives to `JC2IndependentTether.frontend.bak` in the game folder.

```powershell
python tools/Build-NativeControls.py "<Just Cause 2 install directory>" --install-archive
```

Restore the stock key-mapping screen from that backup with JC2 closed.

```powershell
python tools/Build-NativeControls.py "<Just Cause 2 install directory>" --restore-archive
```
