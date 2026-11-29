# RUBY RIDGE

**A two-player, pixel-art, top-down shooter for Android, built in C++ at HackSheffield11.**
**It's fully off the grid: no Wi-Fi, no Bluetooth and no internet. Two phones play together over one USB-C cable.**

### [⬇ Download RubyRidge.apk](https://github.com/jbanks111/HackSheffield11/releases/latest/download/RubyRidge.apk)

Android only, 64-bit (most phones from the last few years).

---

## About

The hackathon theme was going *off the grid*. We went off the grid in two ways:

- **The setting.** The game is inspired by the remote, off-grid cabin at Ruby Ridge in northern Idaho, the site of an 11-day standoff in August 1992. You fight through the Kaniksu forest to hold a log cabin against waves of attackers.
- **The tech.** Multiplayer runs over a single USB-C cable between two Android phones, with no network of any kind.

> This is a fictionalised game inspired by a real and painful event, in which three people lost their lives.
> It is not a documentary or a substitute for the historical record.

## Features

- **Co-op over a USB cable.** Plug two phones together and both players appear on both screens: movement, bullets, enemies, power-ups, music and sound all stay in sync.
- **Three stages.**
  1. **The Forest:** 12 enemies in waves of 3.
  2. **Deeper In:** a sparser forest with less cover, 20 enemies in waves of 5.
  3. **The Cabin:** hold the log cabin while 6 waves march out of the treeline. The walls have windows the enemies can shoot through, and the final wave is tougher.
- **Destructible cover.** Trees and rocks block movement and bullets until you shoot them down to stumps and rubble.
- **Two characters.**
  - **RAY** carries a rifle with a 10-round magazine.
  - **VIK** carries a pistol with 5 rounds that do double damage.
  - Swap skins on the title screen and set your own 3-letter name.
- **Power-ups dropped by enemies.**
  - **Health pack:** refills your health.
  - **Shotgun:** a 5-pellet blast with kickback.
  - **Uzi:** a spinning 360° spray.
- **Scoreboard.** Completed runs are ranked by fastest time. Runs where both players went down show as **DNF** and are ranked by total kills.
- **Soundtrack.** Each stage has its own music, plus stage-clear and death stings and hit and gunshot effects.

## How to install

1. On your phone, tap the **Download** link above.
2. Open `RubyRidge.apk`. Android will ask you to **allow installs from this source** (your browser or Files app). Allow it, then tap **Install**.
3. **For two players:**
   - Install the **same version** on both phones.
   - Connect them with a **USB-C to USB-C cable**.
   - One phone shows a prompt to open Ruby Ridge. Accept it, and tick "always" so it doesn't ask again.
   - The top-left corner shows which phone is the **host** (Player 1, presses Start) and which is the **guest**.

## Controls

| | Phone | Keyboard (desktop) | Gamepad |
| --- | --- | --- | --- |
| Move | Left stick (bottom left) | WASD / arrow keys | Left stick |
| Aim & fire | Drag the right stick | Space (fires the way you're facing) | A / South |
| Auto-aim shot | Tap the centre of the right stick | — | — |
| Use power-up | Tap the shotgun / uzi picture | E | — |
| Menus | Tap | Enter / Space | A / South |

## Building from source

### Android

You need **Android Studio**. In **Settings → Android SDK**, install:

- **Android 15 (API 35)**
- **NDK 28.2.13676358**
- **CMake 3.22.1**

To get the NDK and CMake versions, tick *Show Package Details* on the SDK Tools tab.

```sh
# Clone with submodules, or SDL won't download
git clone --recursive <this-repo-url>
```

1. Copy the root `build.gradle` to **`SDL/android-project/app/build.gradle`**. It goes in the `app/` folder, not the project-level one.
2. Make sure our Android files are in the app:
   - `android/AndroidManifest.xml` → `SDL/android-project/app/src/main/`
   - `android/java/org/libsdl/app/` (`GameActivity.java`, `UsbLink.java`) → `app/src/main/java/org/libsdl/app/`
   - `android/res/xml/accessory_filter.xml` → `app/src/main/res/xml/`
3. In Android Studio, **File → Open → `SDL/android-project`**, let Gradle sync, then **Run**.
4. On the phone, turn on Developer options and **USB debugging**. On Samsung phones, also turn off **Auto Blocker**.

CMake builds `starter/src/` into `libmain.so` and copies these into the app:

- every `starter/assets/*.mp3`
- `starter/assets/weapons/`
- `player_tiles/`
- `scenes/`

After adding new assets, run **File → Sync Project with Gradle Files**.

### Desktop (for quick testing)

```sh
cmake -S . -B build
cmake --build build
```

Then run the **`my_sdl_game`** target. In Visual Studio, set it as the startup project. The desktop build plays single-player with keyboard or gamepad.

## How the USB link works

- **Android Open Accessory (AOA).** One phone acts as the USB host and sends the AOA handshake. The other phone switches into accessory mode, which gives a raw two-way byte stream between the phones. `UsbLink.java` does the Android USB side and passes bytes to C++ over JNI (`usb_link.cpp`).
- **The host is in charge.** The host phone runs the whole game: enemies, bullets, hits, waves, power-ups and the scoreboard. Every frame it sends a snapshot of the world. The guest only sends its own position, aim, name and "fire" presses, so the two screens can never disagree.
- **Our own message format.** Each message is `[0xA5 marker][type][length][payload]`. If bytes ever get out of step, the reader skips forward to the next marker and recovers. The phones exchange a protocol version every second, and the screen warns you if two different builds are plugged together.

## Project layout

```
starter/src/main.cpp        the game
starter/src/usb_link.*      C++ side of the USB link
starter/assets/             music, sound effects, weapons/
player_tiles/               player and enemy sprite frames
scenes/kaniksu/, cabin/     map art (forest, trees, rocks, cabin)
android/                    manifest, GameActivity, UsbLink.java, accessory filter
tools/                      scripts used to generate map art
```

## Built with

C++20 · [SDL3](https://github.com/libsdl-org/SDL) · SDL_image · SDL_mixer · CMake · Android NDK · Java (JNI) · Android Open Accessory

Based on Ravbug's [SDL3 sample project](https://github.com/Ravbug/sdl3-sample).

## Historical references

- [U.S. DOJ Office of the Inspector General](https://oig.justice.gov/sites/default/files/archive/special/0211/chapter5.htm)
- [PBS American Experience: Ruby Ridge](https://www.pbs.org/wgbh/americanexperience/films/ruby-ridge/)

---

Made at **HackSheffield11**.