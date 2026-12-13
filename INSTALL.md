# Install

Requires Just Cause 2 for Steam, Win32 executable 1.0.0.2, and a Win32 ASI loader that calls `InitializeASI`.

1. Exit Just Cause 2.
2. Copy `JC2IndependentTether.asi` and `JC2IndependentTether.ini` next to `JustCause2.exe`. Keep your existing INI if you want to preserve custom settings.
3. Copy the release's `dropzone` folder into the game folder. If either override already exists, check Compatibility below. Remove Independent Tether overrides named `frontend.bl` or `frontend.agui` from older previews.
4. Start the game and check for both tether actions under **Settings > Controls > Key Mapping > General**.

# Controls

**Release Tether** defaults to **V** in the stock keyboard map. It releases the completed tether while Rico keeps his player grapple.

**Retract Tether** defaults to **B**. Hold it to shorten the tether from both ends. If one end is fixed, the free end moves toward it. A stalled tether strains and snaps if you keep holding. Rebind both tether actions below **Grappling Hook** in **Settings > Controls > Key Mapping > General**.

## Tether Settings

Edit `[Tether]` in `JC2IndependentTether.ini` and restart JC2.

| Setting | Default | Effect |
| --- | --- | --- |
| `Retraction` | `1` | Set to `0` to disable retraction. |
| `RetractionSpeed` | `12.0` | Maximum retraction speed in metres per second. Range 0.25 to 40. |
| `RetractionStrength` | `1.0` | Pull strength multiplier. Lower values take up tension more gently. Range 0.1 to 4. |
| `InitialTug` | `1` | Set to `0` to skip the stock impulse on props and vehicles when a dual tether joins. The rope pulls at full extension or when you retract it. |
| `Logging` | `0` | Set to `1` to create `JC2IndependentTether.log` on the next launch. |

Existing profiles without a Retract Tether binding get **B** if that key is free. Choose a different key in **General** if B is already in use.

# Compatibility

The native menu and default bindings use `dropzone/gui/frontend.blz` and `dropzone/Settings/keymap_keyboard.bin`. Another mod that replaces either file needs a merged override. Back up existing files before installing. The release reads its reel audio from the installed Steam archive and ships the menu and keymap as loose overrides.

# Playtest

Load a save from the main menu. If diagnostics are enabled, check that the log reports the gameplay callbacks attached.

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
12. Restart with `Retraction=0` and check that Retract Tether has no effect.
13. Restart with `InitialTug=0` and attach a vehicle to a wall. The second anchor should join without a lurch. Drive away until the rope runs out of slack.
14. Try lower speed and strength settings. Check that retraction takes longer and pulls more gently.

With diagnostics enabled, copy the log before restarting. The next launch with logging enabled rewrites it.

To remove the mod, exit the game and remove `JC2IndependentTether.asi` and `JC2IndependentTether.ini`. Restore any previous menu and keymap overrides, or remove the two files installed by this mod.
