# Remote Mouse 3DS - Lightshifter

[![QR code for FBI Remote Install](qr/fbi-cia.png)](https://github.com/Lightshifter/3ds-remote-mouse/releases/download/v1.0/Lightshifter-Remote-Mouse-3DS-v1.0.cia)

**Install on your 3DS:** in FBI choose *Remote Install*, then *Scan QR Code*, and scan the code above. Or download [Lightshifter-Remote-Mouse-3DS-v1.0.cia](https://github.com/Lightshifter/3ds-remote-mouse/releases/download/v1.0/Lightshifter-Remote-Mouse-3DS-v1.0.cia) from the [v1.0 release](https://github.com/Lightshifter/3ds-remote-mouse/releases/tag/v1.0) and install it with FBI.

Turns the New Nintendo 3DS into a wireless trackpad and keyboard for a PC running the Remote Mouse desktop helper.

- **Version:** 1.0
- **Title ID:** `000400000F3B7800`
- **Console:** New Nintendo 3DS only. Confirmed working on a New Nintendo 3DS XL.
- **Author:** Lightshifter
- **License:** MIT

## Setup

No address is built into the app. The app finds the PC automatically on your local network.

1. Install Remote Mouse on the PC and start it. Connect the PC and the 3DS to the same network.
2. Install the CIA and open Remote Mouse 3DS.
3. If discovery does not work, tap IP and enter your PC's IPv4 address. It is saved in sdmc:/3ds/remote-mouse/config.txt.
4. If Remote Mouse on the PC uses a password, enter it on the 3DS.

## Screenshots

![Remote Mouse 3DS](screenshots/screenshot.png)

Screenshots are rendered from the app with sample data.

---

Connects directly to the official Remote Mouse desktop helper (remotemouse.net).
No companion script is required on the PC.

## Setup

1. Install Remote-Mouse-3DS.cia with FBI over the existing app. The Title ID is unchanged: 000400000F3B7800.
2. Start Remote Mouse on the PC and connect both devices to the same local network.
3. Open Remote Mouse 3DS. It listens for the PC's discovery announcements.
4. If discovery does not work, tap IP and enter the IPv4 address shown by Remote Mouse on the PC.
   The address is saved in sdmc:/3ds/remote-mouse/config.txt. Clear the field to return to automatic discovery.
5. If Remote Mouse asks for a password, enter it on the 3DS. Tap the status label at the top left
   of the bottom screen to change or clear the saved password.

Allow Remote Mouse through Windows Firewall on private networks: TCP and UDP 1978.
Discovery announcements are sent by the PC to UDP 2007 and 2008.

## Controls

| Control | Action |
| --- | --- |
| Drag on bottom screen | Move cursor |
| Quick tap | Left click |
| L / A or L-CLK | Left click; hold to drag |
| R / B or R-CLK | Right click |
| MIDDLE CLICK | Middle click |
| Circle Pad | Fine cursor movement |
| SELECT or CIRCLE button | Switch Circle Pad between fine movement and scrolling |
| ZL / ZR | Scroll up / down using arrow keys |
| C-Stick up / down | Scroll using arrow keys |
| D-Pad | Arrow keys |
| X or KB | Type text on PC |
| Y | Enter |
| Sensitivity button | Cycle LOW / MED / HIGH |
| IP | Set manual PC address |
| Top-left status on bottom screen | Set or clear password |
| START + SELECT | Exit |

## Compatibility

The app implements the published plaintext Remote Mouse protocol documented for versions
3.x and 4.x. Remote Mouse announced a new encryption mechanism in January 2026 and
connection codes later in 2026. Compatibility with those newer servers is not confirmed.

The official mouse-wheel command could not be verified from public sources, so the
scrolling controls send Up and Down arrow keys instead.

## Protocol

- UDP 2007 / 2008: passive discovery, for example BC 15DESKTOP-EXAMPLE.
- TCP 1978: server greeting SIN 15win nop nop 300, or pwd pwd when a password is required.
- TCP 1978: optional password authentication with cin036 + MD5(reverse(MD5(password))) + space + 240.
- TCP 1978: hb1 heartbeat, echoed by the server.
- UDP 1978: length-prefixed mouse and keyboard commands, for example mos  5m 1 0,
  mos  5R l d, mos  5R l u, key  2UP. Password-protected servers require the
  32-character MD5 hash of the password before each UDP command.

Sources:
- https://www.remotemouse.net/onlyforapp
- https://axelp.io/MouseTrap
- https://www.exploit-db.com/raw/46697
- https://github.com/CuckooEXE/MouseTrap

## Previous custom receiver

remote_mouse_pc.py and Start-Remote-Mouse.bat are retained from the previous version.
The updated 3DS app no longer connects to that custom receiver.

## Build and verify

    make clean
    make
    make screenshots-host
    python3 verify_cia.py
    python3 -m unittest -v check_official.py

## Third-party notices

The app code is MIT licensed (see LICENSE). It is built with devkitARM and libctru (zlib license). The bitmap fonts are rasterised from Barlow (and, where used, Rajdhani or Marcellus), which are licensed under the SIL Open Font License 1.1; see licenses/OFL-1.1.txt.

## Disclaimer

Unofficial homebrew, use at your own risk. Not affiliated with Nintendo.
