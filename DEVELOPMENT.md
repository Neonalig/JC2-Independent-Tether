# Tether mechanics

Detached parts such as the mission statue head can be tethered in either order. Destroying an intact anchor still releases the rope.

The ASI attaches its grapple callbacks on the first update of a live player controller. Gameplay hooks install through the game's callback tables. The stock hook projectile can land while Grapple is held. Its reel events wait for release. With two anchors, the stock dual-hook action handles the second shot and completes the tether. The optional initial-tug setting adjusts the grapple device's impulse while the second anchor attaches.

Retraction builds tension while the anchors resist. A final pulse at 1.75 seconds gives the object a quarter second to move before the tether snaps. Fixed breakable parts receive the pulse through JC2's impact handler.

Statue Tug checks the rigid object's origin and hook contact against the 90 stock statue locations in `src/Statues.h`. After the final pull, the statue shatters through its linked damage control when it lands. Pull Down Structures, off by default, gives fixed destructible parts, such as broadcast towers, lethal damage on the final pull. Destroyed anchors release the tether with the stock snap sound. Destroying either anchor releases the tether. Coordinates use JC2MapViewer's map X and Y minus 16384. Relocated statues may use the ordinary Initial Tug setting.

## Capture an exit

Set `Logging=1` in the game's `JC2IndependentTether.ini` before launching. Start JC2 to the main menu, then run `tools/Capture-JC2Exit.ps1`. Load the save once ProcDump attaches. The capture folder under `build/captures/` contains mini dumps and plugin logs. ProcDump can capture an unhandled exception or a process exit, including exit code zero.

The script uses Microsoft Sysinternals ProcDump from `build/tools/ProcDump/` or PATH. To use another copy, pass `-ProcDump <path-to-procdump.exe>`.

On first run, review the license in `ProcDump.log`. If you agree, run `& .\build\tools\ProcDump\procdump.exe -accepteula -?` from the project root, then retry the capture.

## Build

Check out [Asset Composition](https://github.com/Neonalig/JC2-Asset-Composition) beside Independent Tether or set `JC2_COMPOSITION_SDK` to its `sdk` directory.

```powershell
cmake -S . -B build -A Win32
cmake --build build --config RelWithDebInfo
ctest --test-dir build -C RelWithDebInfo --output-on-failure
cmake --install build --config RelWithDebInfo --prefix build/stage
```

The install target stages the runtime Controls manifest with the ASI and INI. Use `Build-NativeControls.py` to reproduce the 2.0.8 loose overrides or for standalone diagnostics. Stage those files in a separate directory.

```powershell
python tools/Build-NativeControls.py "<Just Cause 2 install directory>" build/legacy-controls
```

Add `--probe` and use an empty staging folder to generate a diagnostic override. It prefixes the existing Grappling Hook row with `[PC4 BLZ]` for a visual check.

For legacy installs that modified the stock archive, close JC2 before restoring it.

```powershell
python tools/Build-NativeControls.py "<Just Cause 2 install directory>" --restore-archive
```
