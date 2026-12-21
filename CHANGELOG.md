Changes (2026-12-21):
- New `block` attribute (`block 1` or `@block 1`): while fingers touch the selected device, it no longer drives the system pointer (cursor, clicks, scroll, gestures). Other trackpads and mice keep working. Needs Max in System Settings > Privacy & Security > Accessibility.
- New `blockinfo` message: prints the blocked device and the event senders seen, for debugging.

Changes (2026-01-16):
- Added CMake-based build system
- Disable DEBUG_INSTANCE_MAP messages