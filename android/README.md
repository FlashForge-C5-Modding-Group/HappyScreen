# HappyScreen for Android

HappyScreen on a phone or tablet, upright or sideways, talking to your printer's
Moonraker over the network. It is the same code as on the printer: only
`src/main.cpp` is replaced, by `app/src/main/cpp/happy_android.cpp`.

## Using it

Download `happyscreen.apk` from the
[latest release](https://github.com/FlashForge-C5-Modding-Group/HappyScreen/releases/latest)
and open it on your phone.

* The first start searches the network. Tap your printer, or **Add printer** and type
  its address (`host`, `host:port` or a pasted link) and a name for it.
* Every printer is kept, as many as you like, each with its own settings. Tap one to
  switch to it; **Edit** changes its name or address, or removes it.
* The app starts with the printer you used last. If that one is off, it connects as
  soon as it is back.
* **Back**, or **Settings, Network, Change**, opens the list again.
* **If the printer has a `happyscreen.cfg`** in its config folder, the app looks and
  works as its screen does. What you change in the app stays in the app: it
  never writes to the printer's file. It reads the file again every time you connect.
* **If it has none**, a short setup asks what it needs to know, once.
* The phone looks after the brightness, the screen timeout and the Wi-Fi, so those
  settings are not in the app.
* It looks for a new version at every start, and tells you once about each. The list of
  printers has it too, and opens the page to download it from. Your printers and
  settings are kept.
* It can also be a tablet's home screen, for one that belongs to a printer.

## Building

With JDK 17 and the Android SDK (`ANDROID_HOME`):

```
cd android
./gradlew assembleRelease                        # every kind of phone
./gradlew assembleRelease -PhappyAbis=arm64-v8a  # one kind, faster
```

It is signed with `KEYSTORE`, `KEYSTORE_PASSWORD`, `KEY_ALIAS` and `KEY_PASSWORD` from
the environment, or with a debug key without them.

GitHub builds an APK of every push (under **Actions**) and attaches
`happyscreen.apk` to every release, both signed with the key in the repository's
secrets: `ANDROID_KEYSTORE` (base64), `ANDROID_KEYSTORE_PASSWORD`,
`ANDROID_KEY_ALIAS` and `ANDROID_KEY_PASSWORD`. Keep a copy of that key. An update
signed with another one is refused by every phone that has the app.

## Good to know

* Icons are drawn from `assets/material_svg` and text from Montserrat at the size the
  screen needs, so both are sharp on any screen. Letters neither has, such as
  Japanese, come from the phone's own fonts.
* The phone's GPU draws (OpenGL ES 3), or the processor where that does not work or
  **Settings**, **Display**, **Draw with the GPU** is off. `adb logcat -s happyscreen` says which.
* The same GPU drawing runs on a Linux PC, to test and profile it without a phone:
  `make GUPPY_SDL=true GUPPY_GPU=true BUILD_DIR=build/gpu`. `GPU_OFF=1` draws with the
  processor there, to compare.
* `bash android/tools/test-printer-config.sh` tests how the app reads a printer's
  config. `python3 tools/fake_moonraker.py --host 0.0.0.0` is a printer to try it with.
* `adb logcat -s happyscreen` shows the log, `android/tools/measure.sh` the memory and
  processor use.
