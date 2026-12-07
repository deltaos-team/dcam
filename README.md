# ΔCam 0.9.3 beta for Nokia 808 PureView

**Beta, tested on one phone** (Nokia 808 PureView, Symbian Belle). It may misbehave on yours. Please report what you see.

ΔCam is a camera app for the 808 plus an optional pack of colour "looks" that run inside the camera's own image processor, so they apply to full-resolution photos and to video at no extra cost.

By ΔOS team.

## What is in the release

| File | What it is | Phone needed |
|---|---|---|
| `DCam_v0.9.3_beta.sis` | **ΔCam**, the camera app | any 808 on Belle (self-signed, user capabilities only) |
| `DCam_Looks_v0.9_beta.sis` | **ΔCam Looks**: 29 colour looks, the component that loads them, the "ΔCam Look" menu switcher, start-up after a reboot | **hacked Install Server required** (see Requirements) |

You can install ΔCam alone. Without the Looks pack it uses the phone's own colour (the look picker shows only "Nokia").

## ΔCam features

- Photo up to 38 MP (4:3) / 34 MP (16:9) from the 41 MP sensor, plus 5 MP.
- Modes: Photo, Video, Night, Burst, Timelapse, PureView (5 MP with lossless crop zoom).
- Manual: ISO, exposure program (auto / short / long / very long), EV compensation, white balance, focus (touch / macro / hyperfocal / infinity), shutter sound (off by default).
- Video: 1080p at 24 / 25 / 30 fps, 720p, and a **4:3 mode, 1440×1080** (experimental), bitrate 12 / 20 / 30 Mbit/s, LED light, sound on/off.
- Video shutter (needs the Looks pack): auto, fixed 1/50 (25 fps), 1/48 (24 fps), **1/500** (crisp motion).
- Files: photos `E:\DCIM\DCam\DCM_nnnn.jpg`, videos `E:\DCIM\DCam\DCM_Vnnnn.mp4`.
- No logs, no background service. Network: off. An optional remote-control server for a companion app can be switched on with `server=1` in `E:DCamdcam.ini` (local network only, off by default).

## ΔCam Looks

29 looks, all with calmer auto exposure for video (adaptive contrast and backlight boost off, slower and steadier exposure):

Natural, Cine A, Cine A Full, Cine Reference, Cine Reference Soft, Cine Warm, Super 8, Super 8 Clean, Classic, Contemporary, Timeless, Nordic Natural, Warm, Shadows+, Flat, Log, Night, B&W, B&W Red, B&W Yellow, B&W Green, Mono, Mono Contrast, Selenium, Sepia, Cine A 25 (1/50), Cine A 24 (1/48), Cine Reference 25 (1/50), Shutter 1/500.

"Nokia" in the list = the phone's own colour, nothing changed.

How it works: the camera's colour and exposure tables live in ROM (`Z:\dcc\`). The pack installs a small file-server plugin that, while a look is active, serves four of those tables from `E:\DCam\looks\<look>\` instead. Nothing in ROM or firmware is modified. If a file is missing or unreadable, the phone's own table is used.

Pick a look inside ΔCam (LOOK button), or with **ΔCam Look** in the menu (each tap = next look). A new look applies the next time a camera opens; it works for the stock camera app too.

## Requirements

- Nokia 808 PureView, Symbian Belle (Belle FP1 / Refresh), Qt 4.7.4 or newer (built into the phone).
- Mass memory `E:` (the internal 16 GB drive).
- **ΔCam**: nothing else. It is self-signed and asks only for user capabilities: LocalServices, NetworkServices (only for the optional remote server, off by default), ReadUserData, WriteUserData, UserEnvironment. If the installer refuses it, set App. mgr > Settings > Software installation to **All**.
- **ΔCam Looks**: a file-server plugin needs the TCB capability, which no certificate can grant to a self-signed package. The phone must have the **Install Server capability check disabled**: RomPatcher+ with the Install Server patch applied (keep it on while installing), or a custom firmware that already includes it. Without that the installer stops with a certificate/capability error, and nothing is installed.
  Capabilities in the pack: plugin TCB, CommDD, PowerMgmt, ProtServ, DiskAdmin, AllFiles (the minimum the file server demands of a plugin); controller TCB, DiskAdmin; start-up item and menu switcher none.

## Install

1. Copy both `.sis` files to the phone.
2. Install `DCam_v0.9.3_beta.sis` (any drive).
3. Optional: install `DCam_Looks_v0.9_beta.sis`. It always goes to `C:` (executables) and `E:\DCam\looks\` (looks, about 8 MB).
4. Open ΔCam. With the Looks pack: LOOK > pick one; the camera restarts with it.

## Back to stock (rollback)

- **Stock colour:** App. mgr > ΔCam Looks > Uninstall. The pack switches its plugin off during removal, so the next camera start uses the phone's own tables. A reboot clears the last trace of it from memory.
- **Remove the app:** App. mgr > ΔCam > Uninstall. Your photos and videos in `E:\DCIM\DCam\` stay.
- Quick switch-off without uninstalling: pick "Nokia" as the look. To stop the plugin loading at start-up, create an empty file `E:\DCam\noboot.txt` and reboot.
- Safety: if the phone ever fails to finish starting with the pack installed, the next start skips the plugin automatically.

## Known limits

- 4:3 video is recorded as 1440×1088 by the phone's encoder; the preview stays 16:9. Whether it shows more of the scene than 16:9 has not been measured yet.
- Fixed video shutters keep exposure with gain (and the ND filter for 1/50, 1/48): 1/500 in dim light is noisy.
- The looks only change the camera's own processing; they do not grade existing files.
- A look switch takes about a second because the camera has to restart.
- No HDR in this release.

## Feedback

Tell us: phone firmware version, which package, what you did, what happened. Screenshots or a sample file help.

## Source

- `src/app` — the camera app (Qt 4.7 / Symbian^3, ECam).
- `looks/` — names and descriptions of the looks. The Looks pack (look data and its loader) ships as a ready package only, for now.
- The UI font is not included: put any TrueType font as `DeltaGrid-Vector-Regular.ttf` / `-Bold.ttf` next to `src/app` before building.

Build: a Symbian^3 SDK with Qt 4.7.x, then `qmake ICON=../../assets/DCam_icon.svg dcam.pro && make`, and package with `makesis` / `signsis` (a self-signed certificate is enough). `src/app/inner_app.sh` is the script we use.

License: GPLv3 (see `LICENSE`). The ΔCam name and icon are ours; please use a different name for forks.
