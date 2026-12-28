# Installing the Teensy grblHAL library

The Teensy side of the controller is a **grblHAL Teensy 4.x** driver library, customised
for this machine by the two base patches in `patches/` and the `plugin_t41_display` plugin.
Optional backlash patches compile in native backlash compensation and add the local
stop/abort direction-resync fix.
Arduino IDE builds the example sketch that ships with the driver
(`examples/grblHAL_Teensy4_Upload`) — that is the program you upload to the Teensy 4.1.

This machine's library is installed under the name **`RP-2415_T41U5XBB`**, so its example
shows up in the IDE as
**File → Examples → RP-2415_T41U5XBB → grblHAL_Teensy4_Upload**.

## What you need

- A **grblHAL Teensy 4.x driver checkout**, with submodules populated. If you do not have
  one: `git clone --recursive https://github.com/grblHAL/iMXRT1062.git` — the Arduino
  library is its `grblHAL_Teensy4/` subfolder.
- Arduino IDE 2.x with the **Teensy board package** (Tools → Board → Teensy → Teensy 4.1).
- In the Arduino sketchbook's `libraries` folder, the two extra libraries the Teensy build
  uses: **`uSDFS-master`** (uSDFS) and **`teensy41_ethernet-master`** (lwIP). They are
  needed because the configuration enables the SD card (`SDCARD_ENABLE 2`) and Ethernet.
  `Wire` comes with the Teensy core.
- On Windows: Git for Windows — its `git apply` is used to apply the patches.

## Windows: the script (PowerShell 5.1)

From this project's root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File firmware\grblhal\install_arduino_library.ps1
```

The script prompts for:

1. **Driver repository path** — the `iMXRT1062` checkout (the folder that contains
   `grblHAL_Teensy4\src\my_machine.h`), or the `grblHAL_Teensy4` folder itself;
2. **Arduino libraries folder** — press Enter for
   `%USERPROFILE%\Documents\Arduino\libraries`;
3. **Library name** — press Enter for `RP-2415_T41U5XBB`.

Then it, **without modifying the driver checkout**:

1. copies `grblHAL_Teensy4` to a temporary folder,
2. applies `patches/my_machine.h.patch` and `patches/T41U5XBB_map.h.patch`,
3. copies `plugin_t41_display/` to `src/plugins/plugin_t41_display/`,
4. sets the library name in `library.properties` and `library.json`,
5. installs the library as `<Arduino libraries>\RP-2415_T41U5XBB`.

With `-EnableBacklashCompensation` it also applies `backlash_compensation.patch` and
`backlash_direction_fix.patch`.

Optional parameters (they skip the corresponding prompt):

```powershell
-DriverRepo <path>   -ArduinoLibraries <path>   -LibraryName <name>   -Force
-EnableBacklashCompensation
```

`-Force` overwrites an existing library of that name without asking.

### Backlash compensation (optional)

`-EnableBacklashCompensation` additionally applies
`patches/backlash_compensation.patch`, which sets
`#define ENABLE_BACKLASH_COMPENSATION On` in the core `grbl/config.h`. The normal build
does **not** include it. With it, grblHAL's native `$160`/`$161`/`$162` settings are
compiled in and default to zero. It also applies `patches/backlash_direction_fix.patch`,
the local fix for the stop/abort direction drift described in
[`docs/servo-and-backlash.md`](../../docs/servo-and-backlash.md).

This is experimental for this machine: compiling it in changes the settings structure, so
the controller will normally reset its settings on the first boot after flashing, and
there are open upstream drift reports. **Back up settings before flashing, restore and
verify them before any motion, and read
[`docs/servo-and-backlash.md`](../../docs/servo-and-backlash.md) first.**

### After the script

1. Open Arduino IDE (restart it if it was already running).
2. **Tools → Board → Teensy → Teensy 4.1**
3. **File → Examples → RP-2415_T41U5XBB → grblHAL_Teensy4_Upload**
4. **Tools → Port** — select the board's port — then **Upload**.

The installed folder is a build copy. Do not edit inside
`%USERPROFILE%\Documents\Arduino\libraries\RP-2415_T41U5XBB`; change the patches or the
driver checkout and install again.

## Several T41U5XBB machines — one grblHAL library per sketchbook

Every machine library provides the same header, `grblHAL_Teensy4.h`. Arduino resolves a
header to **one** library and does not let you choose per sketch: with several grblHAL
libraries present it prints “Multiple libraries were found…” and may use the wrong one
(an old `grblHAL_Teensy4` copy wins over a differently-named library, and two
`RP-…` libraries tie). The script warns when it finds another library in the same
`libraries` folder that provides `grblHAL_Teensy4.h`.

So use one of these:

- **One machine per Arduino sketchbook.** Keep only that machine's grblHAL library in
  `libraries`; move the others out (and back when you change machines). Give each
  machine's library a different `-LibraryName`, e.g. `RP-2415_T41U5XBB`.
- **A separate sketchbook per machine.** For example
  `%USERPROFILE%\Documents\Arduino RP-2415\` with
  `libraries\RP-2415_T41U5XBB` inside; then switch
  **File → Preferences → Sketchbook location** before flashing that machine.
- `arduino-cli` users can name the library explicitly with
  `arduino-cli compile --library <path-to-library> …`.

## Manual method (any OS)

These are the steps the script automates. Work on a **copy** of the driver library so the
checkout stays clean and each machine has its own folder.

Below, `<this-repo>` is the root of this project and `<driver>` is the driver checkout's
`grblHAL_Teensy4` folder. Use `cp` (macOS/Linux) or `Copy-Item` (PowerShell); both are
shown where the syntax differs.

1. **Copy the library** to a scratch name for this machine:

   ```sh
   cp -R <driver> <scratch>/RP-2415_T41U5XBB
   cd <scratch>/RP-2415_T41U5XBB
   ```

   PowerShell: `Copy-Item <driver> $env:TEMP\RP-2415_T41U5XBB -Recurse` then
   `cd $env:TEMP\RP-2415_T41U5XBB`.

   The copy must include the submodule contents (`src/grbl`, `src/sdcard`,
   `src/plugins`, …). If those folders are empty, run
   `git submodule update --init --recursive` in the driver checkout first.

2. **Apply the two patches** from the copy's root:

   ```sh
   git apply -p1 <this-repo>/firmware/grblhal/patches/my_machine.h.patch
   git apply -p1 <this-repo>/firmware/grblhal/patches/T41U5XBB_map.h.patch
   ```

   `patch -p1 < <patch-file>` works too. (If you apply them in the driver repo root
   instead, the paths start with `grblHAL_Teensy4/` — use
   `git apply --directory=grblHAL_Teensy4 <patch>`.)

   For a backlash-compensation build, apply both optional patches as well:

   ```sh
   git apply -p1 <this-repo>/firmware/grblhal/patches/backlash_compensation.patch
   git apply -p1 <this-repo>/firmware/grblhal/patches/backlash_direction_fix.patch
   ```

   Read the settings-reset and upstream-issue warnings in
   [`docs/servo-and-backlash.md`](../../docs/servo-and-backlash.md) before flashing that
   build.

3. **Copy the plugin** into the library:

   ```sh
   cp -R <this-repo>/firmware/grblhal/plugin_t41_display src/plugins/plugin_t41_display
   ```

4. **Name the library for this machine.** In `library.properties` change the
   `name=grblHAL for Teensy 4.x` line to `name=RP-2415_T41U5XBB`. In `library.json`
   change the top-level `"name"` to `"RP-2415_T41U5XBB"` as well — leave the
   `"authors": { "name": "Terje Io" }` entry alone. This is the name Arduino shows in
   its library / Examples list.

5. **Install it** in your Arduino sketchbook's `libraries` folder, as
   `RP-2415_T41U5XBB`:
   - Windows: `%USERPROFILE%\Documents\Arduino\libraries\`
   - macOS/Linux: usually `~/Documents/Arduino/libraries/` — check
     **File → Preferences → Sketchbook location** in the IDE.

6. Restart the Arduino IDE and follow the **After the script** steps above.

Keep the same rules as above: one grblHAL library per sketchbook (or one sketchbook per
machine). The library is a build copy — edit the patches here, then reinstall.
