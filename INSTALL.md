# Install

Install [Asset Composition](https://github.com/Neonalig/JC2-Asset-Composition) 0.11.0 or later. Open **Mods** in the main or pause menu, choose this mod, accept changes and restart JC2. For manual installation, extract the game files beside JustCause2.exe, skipping the fomod folder. Settings are saved per profile.

Requires Just Cause 2 for Steam, Win32 executable 1.0.0.2, and a Win32 ASI loader that calls `InitializeASI`. Requires Asset Composition 0.11.0 or later.

1. Exit Just Cause 2.
2. Install and enable Asset Composition.
3. Install the ZIP in Vortex or extract the game files beside `JustCause2.exe`. Include `AssetComposition/mods/independent-tether.jc2mod.json` for manual installs. Back up your existing `JC2IndependentTether.ini` to preserve custom settings.
4. If you are upgrading from an older Tether release, remove the loose frontend and keyboard-map files installed by Tether. See Compatibility below.
5. Start the game. Check for both tether actions under **Settings > Controls > Key Mapping > General**.

# Controls

**Release Tether** defaults to **V**. It releases the completed tether while Rico keeps his player grapple.

Hold **Retract Tether** (B) to pull the anchors together. If the tether stalls, the pull builds to one strong tug. If neither end gives way, the tether snaps. Rebind both tether actions under **Settings > Controls > Key Mapping > General**.

While gripping a wall or hanging, tap Grapple to jump and reel. Hold for 160 ms to place a tether.

**Cancel Reel** uses **Crouch** (**Left Ctrl** by default). Press it during a reel to release Rico's grapple. Rebind Crouch in **Key Mapping**.

## Tether Settings

Change these in the Mods menu. Saved changes apply on resume, or once Rico finishes a reel or retraction. Edits made directly to `[Tether]` in `JC2IndependentTether.ini` apply after a restart.

| Setting | Default | Effect |
| --- | --- | --- |
| `Retraction` | `1` | Set to `0` to disable retraction. |
| `CancelReel` | `1` | Set to `0` to disable Independent Tether's reel cancel and prompt. Also available in the FOMOD. |
| `ReelWeapons` | `1` | Set to `0` to disable the weapon selector during reels. Also available in the FOMOD. |
| `RetractionSpeed` | `12` | Maximum retraction speed in metres per second. Range 1 to 30 in the Mods menu, 0.25 to 40 in the INI. |
| `RetractionStrength` | `1.0` | Pull strength multiplier. Lower values take up tension more gently. Range 0.1 to 4. |
| `InitialTug` | `1` | Set to `0` to skip the initial pull on vehicles, props and other destructibles. Manual retraction still works. |
| `StatueTug` | `0` | Baby Panay statues only. Choose Require Retraction (`0`) or Tug on Attach (`1`). Statues tug on attachment when retraction is disabled. |
| `StructurePull` | `0` | Set to `1` to let a full retraction pull destroy fixed structures such as broadcast towers. |
| `Logging` | `0` | Set to `1` to create `IndependentTether.log` on the next launch. |

Existing profiles keep their bindings. The defaults use **V** and **B** if the keys are free. If either key is taken, use Asset Composition to bind the action in **General**.

When a native HUD interaction uses the same key, the interaction takes priority.

# Compatibility

Use Independent Tether 2.0.13 or newer with the standalone [Wingsuit](https://github.com/Neonalig/JC2-Wingsuit) to keep fixed grapples attached through flight. [Parachute Improvements](https://github.com/Neonalig/JC2-Parachute-Improvements) retains its existing Tether integration, supported from Tether 2.0.12.

Use Wingsuit 1.0.5 or newer for Cancel Reel during wingsuit grapples. Air Brake also releases a wingsuit grapple.

If [UI Tweaks](https://github.com/Neonalig/JC2-UI-Tweaks) is installed, update both mods together. With UI Tweaks 0.1.10 Preview, disable `ReelWeapons` in `JC2UITweaks.ini` to avoid overlapping selectors. With UI Tweaks 0.1.9 or earlier, disable `ReelBuffer` to prevent buffered inputs from replaying.

The manifest at `AssetComposition/mods/independent-tether.jc2mod.json` adds both rows and their default bindings at runtime. Use the same game-relative paths when installing through a mod manager. The reel audio comes from the installed Steam archive.

Older Tether releases installed `dropzone/gui/frontend.blz` and `dropzone/Settings/keymap_keyboard.bin`. Some previews used `frontend.bl` or `frontend.agui`. Remove the copies installed by Tether. Keep other mods' overrides installed. Asset Composition can use supported full-file overrides as the base and logs unsupported layouts in `AssetComposition.log`. The standalone 2.0.8 package uses loose overrides if you play without the framework.

# Playtest

Load a save from the main menu. If diagnostics are enabled, check that the log reports the gameplay callbacks attached. A `Chained to it` or `chained to another mod's hook` line names a hook another mod placed first. Both mods keep running.

1. Tap Grapple at a wall and check that Rico reels in on release.
2. Hold Grapple on a movable prop, aim at a second target, and release. Check that the prop tethers to the second target.
3. With a tether active, tap Grapple at a wall. Check that Rico reels in and the tether stays connected. Repeat by holding on the same spot until the hook lands, then releasing. Open the parachute mid-reel on another grapple and check that the tether survives the slingshot.
4. Hold Grapple on a valid first anchor, then release into empty sky. Check that Rico keeps the first grapple and the old tether stays connected.
5. With a tether active, grapple to a building and hang there. Hold Grapple at a vehicle. Check that the new cable attaches to the vehicle and Rico stays on the wall. Aim at a second vehicle or a world surface and release. Check that the new pair starts at the first vehicle, replaces the old tether, and leaves Rico on the building.
6. While hanging on the building with a tether active, tap Grapple at a car. Check that Rico leaves the wall and reels toward the car without snapping to it. Repeat by holding Grapple on the car and releasing into empty sky. The tether should stay connected in both cases.
7. Press Release Tether once while grounded and again while hanging from a building. Check that the completed tether drops and Rico stays attached to the building.
8. Change both tether binds in Key Mapping and check that the game remembers them after a restart.
9. Tether two free vehicles and hold Retract Tether. Both vehicles should move inward. Release the key midway and check that the tether stops shortening.
10. Tether a vehicle to a wall and retract while hanging from a building. The vehicle should move toward the wall and Rico should stay attached to the building.
11. Reel a box into a wall and keep holding after it wedges. Check that the player grapple reel loop speeds up before the tether snaps. Repeat with a vehicle wedged against a wall and with two fixed anchors.
12. Disable Retract Tether in the Mods menu without restarting and check that Retract Tether has no effect. Enable it again and check that retraction works.
13. Disable Initial Tug in the Mods menu and attach a vehicle to a wall. The second anchor should join without a lurch. Drive away until the rope runs out of slack.
14. Try lower speed and strength settings. Check that retraction takes longer and pulls more gently.
15. Bind a tether action and a contextual interaction to the same key. With a completed tether active, press the key at the interaction prompt, then away from the prompt. Check that the first press performs the interaction and the second uses the tether action. Repeat for both tether actions.
16. Start a regular grapple reel with a completed tether active. Check that Left Ctrl releases Rico's grapple and the completed tether stays connected. Repeat with a moving target and while reeling from a wall.
17. Cancel while the parachute is pulling Rico toward an anchor, then repeat after pressing Reel In. With Parachute Improvements, repeat with Rope Swing enabled.
18. Install Wingsuit 1.0.5 or newer. Grapple a fixed anchor during flight and cancel the reel. Check that the wingsuit stays deployed and the cable stays detached.
19. With [Falling Control](https://github.com/Neonalig/JC2-Falling-Control) 1.0.3 or newer and Speed Based Entry enabled, cancel a roof grapple. Check for an upright drop and normal landing.
20. Rebind Crouch. Check that Cancel Reel shows the new key and clears on release. Disable Cancel Reel in the Mods menu without restarting and check that the mod's reel cancel and prompt are disabled.

21. Hang under a flying helicopter and tap Grapple at the ground. Check that Rico reels toward the ground. Repeat with a completed tether and check that the tether survives.

22. Tap Grapple (under 160 ms) from a wall to a roof, across to another wall and from beneath an awning. Check that the reel continues after the jump. Repeat with a completed tether.
23. Switch weapon slots during a long reel. Repeat with a remapped binding and a controller. Disable Reel Weapons in the Mods menu without restarting and check that stock reel input returns.

23. Choose Require Retraction. Tether a statue's head to the ground. Check that the statue stays upright until you hold Retract Tether, then falls and awards Chaos.
24. Choose Tug on Attach and disable Initial Tug. Tether the ground to another statue. Check for an immediate pull. Try a different destructible and check that you can still pull it down manually.

25. Tether a vehicle or NPC to the ground. Destroy the vehicle or defeat the NPC without retracting. Check the tether releases. Repeat with the anchors reversed and a separate grapple active.

26. Tether a statue to a parked car. Retract until the statue breaks. Check that the tether releases and the car takes no direct statue damage. Repeat with another statue and release the tether before the final pull.

27. Pull a statue down with Retract Tether. Check that it shatters when it lands, clears from the map and awards Chaos and completion. Repeat with Tug on Attach.

28. On a fresh profile, check that Pull Down Structures shows Disabled. Tether a broadcast tower to the ground and hold Retract Tether until the tether snaps. Check that the tower resists and the log reads "Pull Down Structures is disabled". Switch Pull Down Structures to Enabled in the Mods menu without restarting and check that the next tower is destroyed and counts as sabotage.

29. Tether a vehicle, then destroy it. Repeat by tethering an NPC and killing them. Check that the tether snap sound plays as the tether releases.

30. Open the pause menu mid-reel, toggle Cancel Reel and Reel Weapons, save and resume. Check that the reel finishes normally and the new settings apply after it. With Diagnostic Logging on, the log reports `Applied saved settings`.

31. Enable Diagnostic Logging in the Mods menu mid-session and check that `IndependentTether.log` starts recording without a restart.

32. Rebind Release Tether, Retract Tether and Crouch, then resume play. Check that the new bindings take effect within half a second.
33. Tether the detached mission statue head to a vehicle in either order. Drive away and check the head follows. Destroy the vehicle and check the tether releases.

With diagnostics enabled, copy the log before restarting. The next launch with logging enabled rewrites it.

To remove the mod, exit the game and remove `IndependentTether.asi`, `JC2IndependentTether.ini`, and `AssetComposition/mods/independent-tether.jc2mod.json`.

Statue locations adapted from [JC2MapViewer 0.3.6](https://github.com/KarboniteKream/JC2MapViewer/tree/2829f03820fef5a613d9edb61419704f4c6d75a6/JC2Save), copyright 2010 DerPlaya78 and contributors. Coordinates converted to world space. LGPL 2.1 or later. See `IndependentTether-MapViewer-License.txt`.
