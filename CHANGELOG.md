Changes (2027-01-01):
- Fixed `device <name>` when the name contains a number: `device Magic Trackpad 2` without quotes ignored the 2 and could open another trackpad.

Changes (2026-12-21):
- `block` renamed `exclusive` (`exclusive 1` or `@exclusive 1`); `block` still works as a hidden alias.
- Several fingerpinger objects on the same trackpad now share one device connection, so `exclusive` on one of them no longer cuts the others off; the trackpad stays exclusive while at least one of them asks for it.
- `exclusive` now survives switching devices: a device is started directly in the exclusive mode instead of being restarted right after opening.
- Fixed `MTDeviceStart` declaration: it takes a mode argument, which was missing, so a random mode was passed (this is why the cursor sometimes stopped responding to the trackpad).
- New `exclusive` attribute: the selected device no longer drives the system pointer (cursor, clicks, scroll, gestures), using MTDeviceStart mode 0x40000000 plus an event tap. Other trackpads and mice keep working. The event tap needs Max in System Settings > Privacy & Security > Accessibility.
- Finger list now has 14 values: added `pressure` (13th, Force Touch trackpads only: about 10 light to 1000 very hard, 0 on others) and `density` (14th, capacitance per area). Field names from OpenMultitouchSupport; `pressure` was read as an int ("zero1") before.
- New `getdevices` message: outputs `clear`, `append off`, then `append <name>` for each multitouch device from a new right outlet, to fill a umenu (item index = number for the inlet).
- New `device <name>` message: opens the first device whose name contains <name>. The Max window now shows the name of the opened device.

Changes (2026-01-16):
- Added CMake-based build system
- Disable DEBUG_INSTANCE_MAP messages