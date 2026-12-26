# Switch controller test

**0.6.4-rc1** starts with the existing save. Replace only `switch/rein-nx/rein-nx.nro`. Keep your working copy of the previous NRO on the PC. No Setup run or content update is needed.

| Control | Field | Menus and messages | Battle |
| --- | --- | --- | --- |
| Left stick | Move, tilt gently to walk | Move focus | Move only where the game enables free movement |
| D-pad | Move | Move focus, left/right adjust sliders | Up toggles auto, right toggles speed |
| Right stick | Look where the scene enables camera pan | Move the cyan pointer | Use manual pointer mode for aiming at UI |
| A | Use a visible interaction prompt | Confirm, advance text or activate focus. Hold for long press where available | Confirm prompts |
| B | Back | Back or dismiss pointer | Back |
| X / Y | Auto-run / skip when available | Y skips where supported | Weapon skills 1 / 2. Y prioritizes an available skip |
| L / R | | Previous / next tab where supported | Previous / next living ally |
| ZL / ZR | | Scroll up / down | Companion / character skill |
| X / Y / ZR in companion selection | | | Choose companion 1 / 2 / 3 |
| Stick clicks | Left toggles walk, right cycles normal, high, low camera range | | Right selects next target |
| Minus | Tap to open the menu | Hold for cursor | Tap for battle menu |
| Plus | Exit | Exit | Exit |

Gold marks focus or the selected ally. Press a direction first if nothing is selected. Navigation repeats after 360 ms, then every 110 ms. In a paused battle, directions navigate the dialog. A visible control can still be disabled by the game.

**Manual pointer** works for custom tutorials, swipes and unrecognized controls. Hold Minus for 450 ms, move with the right stick, hold A to drag and release to lift. Hold ZL for precision. B or Minus exits pointer mode. Moving the right stick in a menu also enables the pointer. A direction returns to focus there. Physical touch takes priority. Let go of held controls after touching the screen, using the system keyboard or returning from HOME.

The camera uses the game's own spring-back gesture. Fixed cameras and cutscenes keep their original behavior. Sensitivity resets at launch. No camera, combat or tutorial lock is overridden. The touch bridge carries one contact. Individual layouts need verification on a real console.

## Reproduce

Run `bash tests/test_gamepad.sh` on a host with a C11 and C++17 compiler. The tests exercise real routing and directional ranking with a simulated game port. They also feed a mock EventSystem into Bunker and check the movement, camera and battle calls at a simulated IL2CPP boundary. To check a local Global 3.7.1 client, run `python3 tests/check_pad_metadata.py /path/to/global-metadata.dat`. This validates metadata signatures without executing Unity.

On Switch test title, movement at two tilts, a door, Yes/No, a scrolled menu, story advance, ally selection and skills. Try touch during motion and HOME while holding a direction. The newest `/rein-nx/logs/run-*.log` contains PAD entries for the resolved game classes, screen changes and actions. Report the screen and button with the log if anything fails.
