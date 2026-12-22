# fingerpinger

a max external for tracking fingers on a macbook trackpad   
Copyright (C) 2009 [ a n y m a ] Michael & Max Egger     
Updated Copyright (C) 2026 Joe Steccato [ joe@joesteccato.com ]    
Fork with exclusive mode, device menu, pressure and density (C) 2026 Mathieu Chamagne ([github.com/matcham/fingerpinger](https://github.com/matcham/fingerpinger))    
Code based on https://web.archive.org/web/20150303153449/http://www.steike.com/code/multitouch/   

Notes:    
 - Built and tested with Max 9
 - Mac OSX only   
 - Uses Apple's private MultitouchSupport framework (undocumented, reverse-engineered)

## Output

Left outlet, one list per finger: index, frame, angle, major axis, minor axis, x, y, x velocity, y velocity, identifier, state, size (total capacitance), pressure, density. `pressure` is only measured by Force Touch trackpads (about 10 for a light touch, up to about 1000 pressing very hard; it is shared between fingers by macOS from four corner sensors), 0 on others such as the first Magic Trackpad.

## Choosing the device

`getdevices` sends `clear`, `append off`, then `append <device name>` for each multitouch device out of the right outlet: connect it to a umenu, and the umenu's item index is the number to send to fingerpinger (0 = off). `device <name>` opens the first device whose name contains `<name>`, which survives a change in device order.

## Exclusive mode

`exclusive 1` (or `@exclusive 1`) makes the system ignore the selected trackpad: no cursor motion, clicks, scrolling or gestures, while fingerpinger still receives its touches. Other trackpads and mice keep working, and several fingerpinger objects can still share the same trackpad. Blocking clicks, scrolls and gestures needs Max in System Settings > Privacy & Security > Accessibility (restart Max after allowing it). The old name `block` still works.

How it works: the device is started in a MultitouchSupport mode (`MTDeviceStart(dev, 0x40000000)`) in which it stops driving the cursor while its contacts still reach fingerpinger. This was found by accident: the original header declared `MTDeviceStart` without its mode argument, so a random value was passed and the cursor sometimes stopped. Clicks, scrolls and gestures from that device are also dropped by an event tap that matches each event's (undocumented) sender ID with the device; this part needs Max in Accessibility.

![alt text](/media/image-fingerpinger-maxhelp.png "Image of .maxhelp")

---

## Installation (for Max Users)

1. Download the latest [fingerpinger.zip release](https://github.com/matcham/fingerpinger/releases).
2. Unzip it and move the `fingerpinger` folder into:
    - macOS: `~/Documents/Max 9/Packages`
3. Restart Max.

---

# Development

Clone the repository including submodules into:

-   macOS: `~/Documents/Max 9/Packages`

```bash
git clone --recurse-submodules https://github.com/matcham/fingerpinger.git
cd fingerpinger
```

Setup your environment:

```bash
cp .env.template .env
# edit your .env file to set developer ID and notarization profile
```

Manually build if needed:

#### macOS:

```bash
mkdir build-mac
cd build-mac
cmake ..
cmake --build .
```

---

# License

See [LICENSE](LICENSE).

---

# Website

[Original Post on anyma.com](https://www.anyma.ch/2009/research/multitouch-external-for-maxmsp/)
