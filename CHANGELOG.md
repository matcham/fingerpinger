Changes (2026-12-21):
- New `block` attribute (`block 1` or `@block 1`): while fingers touch the selected device, it no longer drives the system pointer (cursor, clicks, scroll, gestures). Other trackpads and mice keep working. Needs Max in System Settings > Privacy & Security > Accessibility.
- Finger list now has 14 values: added `pressure` (13th, Force Touch trackpads only: about 10 light to 1000 very hard, 0 on others) and `density` (14th, capacitance per area). Field names from OpenMultitouchSupport; `pressure` was read as an int ("zero1") before.
- New `getdevices` message: outputs `clear`, `append off`, then `append <name>` for each multitouch device from a new right outlet, to fill a umenu (item index = number for the inlet).
- New `device <name>` message: opens the first device whose name contains <name>. The Max window now shows the name of the opened device.
- New `blockinfo` message: prints the blocked device and the event senders seen, for debugging.

Changes (2026-01-16):
- Added CMake-based build system
- Disable DEBUG_INSTANCE_MAP messages