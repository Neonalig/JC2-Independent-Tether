# Install

1. Exit Just Cause 2.
2. Copy `JC2IndependentTether.asi` and `JC2IndependentTether.ini` next to `JustCause2.exe`. Use a Win32 ASI loader that calls `InitializeASI`.
3. Run the archive install command in the project README to add the native Release Tether row. The tool backs up the original archive bytes. Remove any Independent Tether `dropzone/gui/frontend.bl` from an older preview before installing.
4. Start the game and check that `JC2IndependentTether.log` reports that the preview is waiting for a live player controller.

# Controls

Open **Settings > Controls > Key Mapping > General** and bind **Release Tether**. The row is directly below **Grappling Hook**. It releases the completed tether while Rico keeps his player grapple.

# Playtest

Load the same save from the main menu. Check that the log reports gameplay callbacks attached before testing the grapple. To capture another exit during loading, use the ProcDump steps in the project README.

1. Tap Grapple at a wall and check that Rico reels in on release.
2. Hold Grapple on a movable prop, aim at a second target, and release. Check that the prop tethers to the second target.
3. Grapple past the tether and open the parachute mid-reel. Check that the tether survives the grapple and the slingshot.
4. Hold Grapple on a valid first anchor, then release into empty sky. Check that Rico keeps the first grapple and the old tether stays connected.
5. With a tether active, grapple to a building and hang there. Hold Grapple at a new first anchor. Check that Rico stays put. Aim at the second anchor and release. Check that the old tether clears when the new pair joins and Rico stays on the building.
6. Repeat from the building and release into empty sky. Check that Rico starts reeling toward the first anchor on release and the old tether stays connected.
7. Press Release Tether once while grounded and again while hanging from a building. Check that the completed tether drops and Rico stays attached to the building.
8. Change the Release Tether bind in Key Mapping and check that the game remembers it after a restart.

Set `Logging=0` under `[Tether]` in the INI to disable logging on the next launch. The preview enables logging by default and rewrites `JC2IndependentTether.log` each launch. Copy the log before restarting if a check fails.

To remove the mod, exit the game, run the archive restore command in the project README, and remove `JC2IndependentTether.asi` and `JC2IndependentTether.ini`.
