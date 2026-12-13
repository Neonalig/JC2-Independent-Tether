# Install

1. Exit Just Cause 2.
2. Copy `JC2IndependentTether.asi` and `JC2IndependentTether.ini` next to `JustCause2.exe`. Use a Win32 ASI loader that calls `InitializeASI`.
3. For the first playtest, move `JC2AdvancedConfigurator.asi` out of the game folder if it is installed. Keep the ASI loader in place.
4. Start the game and check that `JC2IndependentTether.log` reports that the preview is waiting for a live player controller.

# Playtest

Load the same save from the main menu. Check that the log reports gameplay callbacks attached before testing the grapple. To capture another exit during loading, use the ProcDump steps in the project README.

1. Tap Grapple at a wall and check that Rico reels in.
2. Hold Grapple on a movable prop, aim at a second target, and release. Check that the prop tethers to the second target.
3. Grapple past the tether and open the parachute mid-reel. Check that the tether survives the grapple and the slingshot.
4. Hold Grapple on a valid first anchor, then release into empty sky. Check that Rico keeps the first grapple and the old tether stays connected.
5. Attach a new tether. Check that the old tether clears only after the new pair joins.
6. Try releasing on the first anchor again or firing at a second target that moves out of reach. Check both the current grapple and the existing tether.
7. Break a tether naturally and repeat with the controller. Load a save after placing a tether to check cleanup.

Set `Logging=0` under `[Tether]` in the INI to disable logging on the next launch. The preview enables logging by default and rewrites `JC2IndependentTether.log` each launch. Copy the log before restarting if a check fails.

To remove the mod, exit the game and remove `JC2IndependentTether.asi` and `JC2IndependentTether.ini`.
