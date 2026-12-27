# TRMNL Firmware

created for the [TRMNL](https://trmnl.com) e-ink display.

> [!IMPORTANT]
> the `main` branch is under constant development and may contain breaking changes. flash at your own risk.
>
> to access production-ready firmware, check out the [tagged releases](https://github.com/usetrmnl/trmnl-firmware/releases/)
 or use the [Flash Assistant](https://trmnl.com/flash).
## **Wake cycle**

Each wake the device connects to Wi-Fi, fetches its screen from `/api/display`, draws it, checks for a reset or firmware update and goes back to deep sleep.

<details>
<summary>Show the full flowchart</summary>

```mermaid
flowchart TD
    Wake(["Wake: power-on, button or timer"]) --> Init("Init board, pins, preferences")
    Init --> IsButton{"Woken by<br/>the button?"}

    %% Button wake (the TRMNL X reads its touch bar instead)
    IsButton -->|"Yes"| Press{"How was it<br/>pressed?"}
    Press -->|"Hold ≥ 15 s"| Wipe1(["Wipe credentials, reboot"])
    Press -->|"Hold 5–15 s"| ForgetWifi("Forget Wi-Fi")
    Press -->|"Double-click"| SpecialFn("Run special function")
    Press -->|"Short press"| Hardware
    ForgetWifi --> Hardware
    SpecialFn --> Hardware
    IsButton -->|"No"| Hardware("Read battery, init display<br/>and filesystem<br/>(wake logo unless timer wake)")

    %% Wi-Fi
    Hardware --> IsWifiSaved{"Wi-Fi<br/>saved?"}
    IsWifiSaved -->|"No"| Portal{"Captive portal"}
    Portal -->|"Reset device"| Wipe2(["Wipe credentials, reboot"])
    Portal -->|"Timed out"| WifiError(["Show Wi-Fi error, sleep"])
    Portal -->|"Connected"| Clock
    IsWifiSaved -->|"Yes"| Connect{"Connected?<br/>(3 attempts)"}
    Connect -->|"No"| WifiRetry(["Sleep with backoff<br/>(error shown on button wake<br/>or 12th failed wake)"])
    Connect -->|"Yes"| Clock("Sync clock (NTP)")

    %% Setup
    Clock --> HasKeys{"API key and<br/>friendly ID saved?"}
    HasKeys -->|"No"| Setup{"GET /api/setup"}
    Setup -->|"404 MAC unknown"| NotRegistered(["Show not-registered<br/>screen, sleep"])
    Setup -->|"200"| SetupOk("Save credentials, show<br/>friendly ID screen")
    Setup -->|"Other error"| SetupError("Show setup error")
    SetupOk --> Fetch
    SetupError --> Fetch
    HasKeys -->|"Yes"| Fetch

    %% Display
    Fetch("Send stored logs, GET /api/display,<br/>download and draw the image") --> StayQuiet{"Failed on a timer<br/>wake, < 12 tries?"}
    StayQuiet -->|"Yes"| QuietSleep(["Sleep with backoff"])
    StayQuiet -->|"No"| ResetAsked{"Server asked<br/>for a reset?"}
    ResetAsked -->|"Yes"| Wipe3(["Wipe credentials, reboot"])
    ResetAsked -->|"No"| UpdateDue{"Firmware<br/>update due?"}
    UpdateDue -->|"Yes"| Update{"Download and<br/>flash, success?"}
    Update -->|"Yes"| Reboot(["Reboot"])
    Update -->|"No"| ShowResult
    UpdateDue -->|"No"| ShowResult("Show error screen, if any")
    ShowResult --> MoreTaps{"TRMNL X:<br/>touch bar tapped?"}
    MoreTaps -->|"Yes"| Fetch
    MoreTaps -->|"No"| Sleep(["Sleep until the refresh<br/>interval or a button press"])
```

</details>

## **Web Server Endpoints**

The standard firmware talks to its server through three endpoints: `GET /api/setup`, `GET /api/display` and `POST /api/log`. The [BYOS guide](https://docs.trmnl.com/go/diy/byos#api) documents the request headers, every field the firmware reads, the filename rules and the image size + format for each model.

With `TRMNL_LOCAL_SERVER`, firmware skips log uploads on every radio. It also
omits the optional `Diagnostics` and `Log-Level` headers and does not read or
write the flash log queue. Standard firmware may still send older entries when
restored. Serial logging and normal display telemetry stay available.

Pass local environment names to `python3 scripts/check_local_logging.py` to
check the built application images. With no arguments it checks the local presets.

## **Power consumption**

A bit of background first. The ESP32-C3 inside the TRMNL OG is one of Espressif's newer, more efficient microcontrollers. For battery powered applications, it's designed to be put to sleep to conserve power when your project doesn't need it to be active. There are two sleep modes - light and deep. Deep sleep conserves the most power, but at the cost of losing the contents of the main memory. The lowest possible power consumption is about 4uA @ 3V with a timed wakeup, but TRMNL needs to be able to wake up with a button press. Keeping the GPIO active during deep sleep (to detect the button press) uses about 100uA on average (see power profile below). This means that a 2500mAh battery could theoretically keep the TRMNL powered in this state for approximately 25,000 hours.

![TRMNL deep sleep power consumption](/pics/deep-sleep-power-consumption.png)

Of course its not very useful to have a device that's permanently sleeping, so shown below is the power profile of TRMNL doing a normal display update (timed wake up, send device status, fetch new image, show it on the e-paper display):

![TRMNL device full cycle power consumption](/pics/full-cycle.png)

The peaks and valleys you see above represent the variation in electrical current (power) drawn by the ESP32-C3 at different points during the ~10.5 second update cycle. The majority of energy is used while WiFi is active (between the 3 and 9 second marks). The last portion of the graph with higher frequency peaks is from the e-paper display cycling through its update (average power is quite low). The total electrical charge needed for the update is shown in the lower right corner (0.67c). This value is in Coulombs and represents the number of electrons that have moved through the circuit.

0.67 C = 0.186111 mAh

If we ignore the ESP32 sleep periods, the energy used in each display update would allow 2500/0.186111 = 13433 updates. If we configure our TRMNL account to update the information every 15 minutes, we'll be requesting 96 updates per day and the battery charge could last for 140 days (13433 / 96). This isn't too far off from real world results. The battery voltage will drop below a safe threshold before it has released its full energy and in the equation above, we haven't counted the energy used during the sleep periods nor the energy lost in the TRMNL's power supply (between the battery and the ESP32). The real world result will be closer to 120 days on a full charge.

We can extend the battery life further by disabling updates during our sleeping hours. In the TRMNL web portal there is a setting for “Sleep Mode” (see screenshot below):

![TRMNL sleep mode](/pics/sleep-mode.png)

For example - by reducing the total active time each day by 8 hours, the number of updates per day (set to a 15-minute interval like above) changes from 96 to 64. With sleep mode set to 8 hours, our battery life is extended:

13433 / 64 = 210 days (theoretical maximum)

**Designed for Efficiency**

Lithium batteries deliver between 3.7 and 4.2 volts depending on their charge state. The ESP32 operates between 2.8V and 3.3V. In order to power the ESP32 from the battery, the voltage needs to be reduced.

There are two main types of power regulators - [buck](https://en.wikipedia.org/wiki/Buck_converter) converters, and [linear](https://en.wikipedia.org/wiki/Linear_regulator) regulators. Many ESP32 products use linear regulators since they are less expensive. This savings comes at a cost - they throw away up to 20% of the battery's energy as waste heat. Your TRMNL was designed with a buck converter to safely and efficiently power the ESP32. This ensures the best use of the battery's energy. At TRMNL we are always looking for additional software optimizations that improve battery life.

### Rejoining saved Wi-Fi networks

On Arduino-ESP32 3.x, a locally managed device remembers the last access point
and channel for a saved 2.4 GHz personal network in RTC memory.
On the next wake it tries that access point first for up to 3.5 seconds. If the attempt fails, the signal is weaker than −75 dBm
or the saved hint is unusable, it scans all channels for the strongest match.
A successful rejoin learns the actual channel. After 24 successful fast joins
the device scans again. A cold boot needs to learn the access point anew. The hint
contains no password. Setup, enterprise authentication and the 5 GHz modem
use their ordinary connection paths.

## **Low Battery Level**

Lithium ion batteries are ubiquitous in our lives; they're in nearly everyone's pocket/purse and many other devices you use daily. They bring a host of benefits, some risks and require care to keep them working at their best. Your TRMNL protects the battery against overcharging, but your help is needed to prevent problems when the battery is low. There are two main problems that arise with dead Li-Ion batteries:

1. If they pass below a certain voltage, they need to be recharged with a special trickle charger; the charging circuit of the TRMNL won't be able to charge them.
2. Batteries that are left uncharged for an extended period of time can “outgas”. This means that the electrolyte goes through a chemical reaction and releases hydrogen gas. You may have seen batteries in this state - the metal envelope puffs up like a balloon.

The conditions above are to be avoided, but `#2` can be dangerous as well. If your battery is puffy, dispose of it safely at a local recycling spot and contact TRMNL support to get a new one.

Even when your TRMNL is disconnected (power switch in the off position), its battery will slowly self-discharge. To keep your TRMNL's battery running at peak performance:
1. Charge your device immediately when the low battery image is shown.
2. If you've switched off your TRMNL for storage/moving, ensure the battery is not already low.

### Scheduled retries with a local server

When built with `TRMNL_LOCAL_SERVER`, the device tracks Wi-Fi, display API and
image failures together. Retry sleeps start at 5 minutes, then 10, and cap at
20 minutes. A stable per-device offset staggers retries after the first failure
without exceeding the cap. The fifth failure can show a warning about 55 minutes
into an outage. A successful refresh clears the count. A manual refresh can retry
immediately. Retry delays never replace the saved healthy refresh interval.

## **Version Log**

See [releases](https://github.com/usetrmnl/firmware/releases). For older versions go [here](https://github.com/usetrmnl/firmware/issues/95).

## **Compilation guide**

There are technical and non-technical options to flashing firmware.

### **No code required**

* Flash directly from a web browser: https://trmnl.com/flash
* Enable OTA updates from your TRMNL dashboard > Device settings (native hardware only)


### **Via CLI**
1. To build the binary run `pio run -e TRMNL_X_dev`
2. To upload the binary to the device `pio run -e TRMNL_X_dev -t upload`
3. To fully flash the device (full flash) `pio run -e TRMNL_X_dev -t erase`
4. If PlatformIO uses the wrong port use this
```bash
pio device list # make sure JTAG device is visible
pio run -e TRMNL_X_dev -t upload --upload-port /dev/cu.usbmodem1234
```
4. view serial monitor by
```bash
pio device monitor -e TRMNL_X_dev
pio device monitor -e trmnl
```

When switching between TRMNL X and OG/BWRY, run `pio pkg install` once for the environment you are about to build (use the same `-e` value as `pio run`):

```bash
pio pkg install -e TRMNL_X_dev   # TRMNL X
pio pkg install -e trmnl         # TRMNL OG
pio pkg install -e trmnl_4clr    # TRMNL BWRY
```

If you skip this step, the build may fail with `Error: Missing Arduino framework directory 'None'`.


### Content-addressed PNG files on LittleFS

When the server returns a filename of exactly 64 hexadecimal digits followed by
`.png`, builds using `PARALLEL_EPD` verify the SHA-256 of the encoded file before displaying or caching
it. They repeat the check when reading a cached image, including the previous frame
for a partial refresh. Ordinary filenames retain their existing behavior.

The firmware stores the whole digest in a shorter base64url form to fit LittleFS.
Previously shortened names cannot identify a digest, so a hash-named image is
downloaded once under its new key. An unchanged, verified image already on the
panel can still skip both download and cache read. The digest detects mismatched
bytes. It does not authenticate the server supplying the filename.

### Experimental partial refresh on direct-drive FastEPD panels

This feature is off by default. To build it, add `-D TRMNL_PARTIAL_REFRESH` under
`build_flags` in a direct-drive FastEPD environment in `platformio.ini`, such as
`TRMNL_X` or `TRMNL_X_PAPERS3`. Rebuild without the flag to restore full updates.
Serial displays and the IT8951 controller keep their existing refresh paths.
The panel width must be divisible by 16 and the height must fit in 4096 rows.

On timer wakes, an unrotated, panel-sized 1-bit grayscale PNG can reuse the last visible
image. The firmware checks the cached PNG against the checksum saved after the last
successful draw and decodes it into FastEPD's previous buffer. Identical pixels
skip the panel drive. The default limit for differential updates is 10% of pixels.
Set `TRMNL_PARTIAL_PERCENT` to an integer from 1 through 15 to adjust it.
After seven partial updates, the next changed frame gets a slow full clear.

Missing or invalid history, overlays, other orientations, compatibility mode,
non-default temperature profiles, other image formats and larger changes fall
back to a full update. A panel failure invalidates the baseline for the next wake.
Keep serving an unchanged filename for unchanged content to avoid downloading it.

The thresholds are conservative starting points. Test contrast and ghosting on
your panel, especially after repeated changes in one area. The driver still scans
rows and the firmware reads and decodes an extra file. Measure energy per wake
before estimating battery savings.

#### Verified partial refresh

Add `-D TRMNL_VERIFIED_PARTIAL_REFRESH` alongside `-D TRMNL_PARTIAL_REFRESH`.
The server still sends complete PNGs. Both images must have SHA-256 filenames
and pass verification. This mode uses a separate change limit. Serial logs
report pixels changed, pixels erased and prior partials without logging the image.

- Identical pixels skip the panel drive, including a PNG with different encoding.
- A partial refresh requires less than 1% of all pixels to change and less
  than 0.5% of all pixels to go from black to white. Either limit triggers
  a slow full clear. This keeps small clock and temperature edits eligible
  while clearing old lettering and artwork on larger replacements.
- After two consecutive partials the next changed frame gets a slow full
  clear. Identical frames neither advance nor reset this count.
- A reset, overlay, failed update, missing or corrupt previous image, or incompatible
  panel profile forces a full redraw. A bad download never becomes the baseline.

Compare a repeated frame, edits across many rows, a large inversion, and the third
change against the source images. Also check recovery after a menu overlay and an
interrupted update. If old text remains visible or a frame is wrong, return to
a full-refresh build. The driver still scans rows, so time and energy
savings require separate measurements.

### **Using VSCode plugin**

1. Install VS Code: https://code.visualstudio.com
2. Install PlatformIO: https://platformio.org/install/ide?install=vscode
3. Install Git: https://git-scm.com/book/en/v2/Appendix-A%3A-Git-in-Other-Environments-Git-in-Visual-Studio-Code
4. Clone this repository: https://github.com/usetrmnl/trmnl-firmware
5. Open project in VS Code workspace
6. After configuring the project, click the PlatformIO -> Build button located at the bottom of the screen

![Image Alt text](/pics/build_icon.JPG "Build")

7. After the compilation process is complete, you should expect to see a message in the console.

![Image Alt text](/pics/console.JPG "Console")

8. You can find the compiled file in the folder shown in the picture.

![Image Alt text](/pics/bin_folder.png "Bin")

## **Uploading guide (PlatformIO)**

1. Put the TRMNL into flashing mode.

    1. **TRMNL OG and BWRY**: Turn off PCB. Connect PCB to PC using USB-C cable. While holding down the boot button, turn on PCB. Let go of boot button. This puts board in flashing mode.
    2. **TRMNL X**: [See these instructions](https://help.trmnl.com/en/articles/11936721-put-your-trmnl-in-flashing-mode#h_96e07a072e)

2. Mac/Windows: Select the proper COM port from drop-down list (or leave on "Auto"). Ubuntu: Look for something like "/dev/ttyACMO USB JTAG/serial debug unit" or "Espressif USB JTAG/serial debug unit" via lsusb.

![Image Alt text](/pics/fs.jpg "FS")

3. Click on "PlatformIO: Upload" button.

## **Uploading guide (ESP32 Flash Download Tool)**

Tools required:

1. Windows OS
2. Flash Tool 3.9.5
3. Binaries to merge - `bootloader.bin`, `firmware.bin`, `partitions.bin` (see Compilation Guide above)
4. Bootloader binary file (`boot_app0.bin`, found in ~/.platformio/packages/framework-arduinoespressif32/tools/partitions/)

### Step 1 - Configure flash tool
open the Flash Tool (executable file), select these parameters, then click OK:

![Image Alt text](/pics/select_screen.jpg "select screen")

### Step 2 - Add binaries
1. Beside the top blank space, click “...” dots and select the bootloader binary file then input
> “0x00000000”
in the far right space and check the box.

2. Click “...” dots and select the partitions binary file then input
> “0x00008000”
in the far right space and check the box.

3. Click “...” dots and select the boot_app0 binary file then input
> “0x0000e000”
in the far right space and check the box.

4. Click “...” dots and select the firmware binary file then input
> “0x00010000”
in the far right space and check the box.

![Image Alt text](/pics/binaries.jpg "binaries")

finally, set the following parameters at the bottom of the Flash Tool interface:

![Image Alt text](/pics/settings.jpg "settings")

### Step 3 - Connect and flash device
1. Open the Windows “Device Manager” program and scroll to the bottom where the USB devices can be found. each machine will have different available devices, but look for a section like this:

![Image Alt text](/pics/devices.jpg "devices")

2. Next, connect the PCB to the Windows machine with a USB-C cable. make sure the USB port is on the right, and that the PCB’s on/off switch is toggled DOWN for “off.”

3. While holding the BOOT button (below the on/off toggle), toggle the device ON by flipping the above switch UP. you may hear a sound from your Windows machine Inspect the Device Manager connections at the bottom of the interface, and a new device should appear. it may be “USB Component {{ Num }},” or something like below:

![Image Alt text](/pics/select_device.jpg "select_device")

4. Take note of this device’s name, that is our TRMNL PCB. then back inside the Flash Tool, click to open the “COM” dropdown in the bottom right and choose the TRMNL PCB. finally, click the “START” button.

![Image Alt text](/pics/start.jpg "start")

### Step 4 - Prepare for new device flashing
Inside the Flash Tool click the “STOP” button.

![Image Alt text](/pics/stop.jpg "stop")

Next turn off (toggle DOWN) and unplug the PCB. you are now ready to flash another device - see Step 1.

## **Hacking guide**

### Local unit tests

If you would like to run local tests, you'll need to have g++/gcc installed (f.e., as part of MinGW) in PATH:

- Get MinGW online installer from https://github.com/niXman/mingw-builds-binaries/
- Add path to `bin` from installed folder (f.e. `c:\mingw64\bin`) to your PATH
- Restart Visual Studio Code

Now you can switch from "env:esp32..." to "esp:native" clicking at the bottom of the studio (point 1):

![](pics/vscode-footer.png)

And then run platformio tests by clicking test button (point 2).

### Hardware integration tests

There is a suite of on-device hardware tests written with the [Unity](https://registry.platformio.org/libraries/throwtheswitch/Unity) test framework, defined in `test/integration/test_all`. They compile into a single firmware image that is uploaded to the device, runs the tests sequentially in `setup()`, and prints results over the serial port.

To run the test suite (currently only on OG):

1. Make a copy of `test/integration/test_config.h.example` to `test/integration/test_config.h` and modify the file as needed to set up the WiFi network and other values. This file is ignored by Git and will not be checked in.
2. Select the `env:trmnl_test` environment.
3. Plug in the device and run the "PlatformIO: Test" action.
    1. If the upload fails, retry the Test action once.
    2. If the upload still fails, ensure the device is on.
    3. If the upload still fails, put the device into flashing mode - see "Uploading guide (PlatformIO)" above, and retry.


You should see terminal output like:

```
test/integration/test_all/all.test.cpp:33: connect_to_wifi      [PASSED]
test/integration/test_all/all.test.cpp:75: test_setup_succeeds_with_registered_mac      [PASSED]
test/integration/test_all/all.test.cpp:76: test_setup_returns_status_error_for_unknown_mac      [PASSED]
test/integration/test_all/all.test.cpp:77: test_setup_fails_with_unreachable_host       [PASSED]
test/integration/test_all/all.test.cpp:97: test_low_battery_returns_low_battery_image   [PASSED]
test/integration/test_all/all.test.cpp:63: test_wifi_connects_with_valid_credentials    [PASSED]
test/integration/test_all/all.test.cpp:64: test_wifi_fails_with_wrong_password  [PASSED]
test/integration/test_all/all.test.cpp:65: test_wifi_fails_with_wrong_ssid      [PASSED]
---------------------------------------------------------------------------- trmnl_test:integration/test_all [PASSED] Took 56.49 seconds ----------------------------------------------------------------------------

====================================================================================================== SUMMARY ======================================================================================================
Environment    Test                  Status    Duration
-------------  --------------------  --------  ------------
trmnl_test     integration/test_all  PASSED    00:00:56.488
```

### Debugging in the simulator

[trmnl-sim](https://github.com/usetrmnl/trmnl-sim) runs firmware builds without a device, and
GDB can debug them there: breakpoints, stepping, watchpoints and backtraces, and a crash stops
at the faulting instruction. The debug script downloads the latest trmnl-sim release for you
(macOS arm64 or Linux x86_64) and caches it in `.pio/sim-debug/trmnl-sim`; set
`TRMNL_SIM_VERSION` (e.g. `v0.3.1`) to pin a release.

1. Open `trmnl.code-workspace` in VS Code and select the env in PlatformIO's status bar.
2. In the Run and Debug view, start **Debug in simulator**. It builds the env, opens the
   simulator held at reset, and attaches the debugger, so breakpoints catch the boot.
   Stopping the debug session stops the simulator.

From a terminal, `scripts/debug_sim.sh <env>` builds and runs the simulator, waiting for GDB on
127.0.0.1:3333 (`scripts/debug_sim.sh --help`). To just run a build there, without the debugger,
use `scripts/sim.sh <env>` (`scripts/sim.sh --help`).

## Code Formatting

We use `clang-format` for formatting C/C++ source files. You can install it [via Homebrew](https://formulae.brew.sh/formula/clang-format) or your package manager of choice - it's part of `llvm`.

Two ways to format files:

1. Run `./scripts/format.sh` to format the entire repository.
2. VS Code users: install [the C/C++ extension](https://marketplace.visualstudio.com/items?itemName=ms-vscode.cpptools) which will automatically format-on-save using clang-format.

## Locally managed builds

Use a preset to add compile-time flags without editing a production environment.
Each preset inherits the board, partition table and SDK settings of its production build.

| PlatformIO environment | Flags added |
| --- | --- |
| `trmnl_local`, `trmnl_4clr_local`, `TRMNL_X_local` | `TRMNL_LOCAL_SERVER` |
| `TRMNL_X_local_partial` | Local server plus `TRMNL_PARTIAL_REFRESH` and `TRMNL_PARTIAL_PERCENT=15` |
| `TRMNL_X_local_verified` | Local server plus `TRMNL_PARTIAL_REFRESH` and `TRMNL_VERIFIED_PARTIAL_REFRESH` |

For example, run `pio run -e TRMNL_X_local` for the full-refresh X build.
For other boards, add `-D TRMNL_LOCAL_SERVER` to the existing `build_flags`.
Flags only select features implemented in the revision being built. Confirm the
expected behavior on one powered device before deploying a custom build.

Select the server during provisioning. Configure a reachable time server on
the LAN. A local build still needs a valid clock and certificate for HTTPS.

Keep a recovery image available. Check a
repeated image, small edits, a large change, a touch overlay, an AP outage,
a slow server and recovery to the previous image. Confirm that each wake
returns to sleep. Compare panel clearing and supply current with the full
refresh build before testing on battery. Automatic rollback is disabled in
the production X configuration. A merged image includes the filesystem, so
treat it as a provisioning artifact and protect existing device data.

### Alternate view on a touch

The verified X profile enables `TRMNL_TOUCH_ALTERNATE_VIEW`. A tap on any of the
three touch bar zones requests an alternate image with `TRMNL-View: alternate`.
The display holds it for 30 seconds from the successful draw, ignores additional
touches and defers any scheduled refresh. It then restores the regular image
from cache and requests the latest regular screen. The next refresh interval
starts after that request. If a finger is still down when the device sleeps,
the next timer wake checks for release before rearming touch.

Return distinct filenames for distinct images using the usual display response.
A server that ignores the header serves its usual image.

### Recovering a verified X display

A configured X checks in before its first draw. A signed update that is due
gets the first full refresh for its notice. If the power-good check times out,
the driver requests shutdown. When the cooldown permits, it waits two seconds
and checks for a safe restart. A second attempt allows up to the factory
60 seconds per check, limited by the remaining wake time. A recovered panel
gets a clean full refresh. A failed transfer ends drawing for that wake.
Panel failures back off independently
of network failures, without changing the saved healthy interval or marking
an undrawn image as visible. If the temporary view cannot be restored, the
next ordinary refresh gets a fresh power budget after a five-second sleep.

On an attached USB data connection, look for a line such as
`TRMNL panel=power-timeout startup_ms=64000`. This diagnostic contains no
device identifier or image data. It leaves verbose logging and uploads off.
The USB port normally disappears during deep sleep.

During a managed draw, the panel has exclusive use of the shared touch
controller bus until the driver finishes shutdown. Initialization checks
the control latches before enabling outputs, preserves the battery pin and
keeps the two status pins as inputs. A second USB line reports the retry
stage and decimal register readings. A value of `-1` means unavailable.
For a timeout, `pin` means the power-good input stayed low and `register`
means the supply status check timed out. `retained` means the controller
reported active supplies in standby. `pending` means the firmware left
the panel controls low. No diagnostic reading authorizes a refresh.

The verified profile instruments a build-local copy of the pinned FastEPD
driver. Guarded starts include incomplete shutdowns, cooldown and cold retries.
A healthy USB-connected display uses the normal startup sequence. A high
open-drain status pin during sleep is not proof of readiness or a fault.
Both power-good waits require successful I²C reads after power-up. Guarded
starts check the control pins before waking the supply and verify
standby before raising PWRUP. On a cold retry with a known TPS65185 in
standby, factory defaults and inactive supplies, the firmware temporarily
spaces startup steps 12 ms apart. SLEEP resets this timing. The sequence order,
voltage settings and both power-good checks are unchanged. Review
`scripts/extra/panel_timeout.py` when changing the FastEPD revision.

After a successful transfer, the driver holds WAKEUP high for 200 ms after
the other controls fall to allow discharge. Static messages, including OTA
success, finish this sequence before returning. The USB `down` line reports
initial pin levels, final ENABLE and PG in standby, and whether the next
wake must recheck an incomplete shutdown. Skipped images do not pay this delay.

After a failed start, the driver keeps WAKEUP high for 260 ms after the
other controls drop. If a known controller still shows enabled rails, a
single masked STANDBY request is allowed after verifying the controls
and the ENABLE register again. A pending transition blocks further writes.
See [TI's power sequencing and standby description](https://www.ti.com/lit/ds/symlink/tps65185.pdf#page=19).
The X firmware has no documented control to disconnect the panel supply input.

USB `pre` logs input pins, I²C probe result (0 for ACK, 2 for address NACK),
ENABLE and PG with WAKEUP low, then ENABLE and PG at each standby check.
`off` and `end` report each shutdown's ENABLE and PG before and after the
standby request, with the request result in the middle, then the four sleep
readings. `late` gives the second sleep probe and the first fault snapshot.
`prior` gives the preceding attempt's draw success, confirmed external power
on failure, initial ENABLE and PG, passive check flag and elapsed startup
milliseconds. The previous result lives in RTC memory across deep sleep.

USB `start` records revision, standby ENABLE, four sequence registers, input
and polarity bytes, whether the spacing change was verified and active ENABLE.
`trace` samples PG during startup. `load` reports Wi-Fi mode, expander port 0
input and direction, then battery mV and signed average mA before and under
load. Zero mV means unavailable. A fuel gauge cannot detect very short dips.

After a sustained timeout, short probes replace repeated long waits. The RTC
permits a long retry again after one hour on external power or six hours on
battery or unknown power. A successful draw clears this state. A manual probe
preserves the next scheduled refresh. A full restart allows a new long test.

An ESP32-S3 held in ROM download mode cannot run the application or receive
an update. Return the dock to its normal position. On Linux with esptool 5.x,
close serial monitors and check the port against the display's full MAC.
The operator needs permission to check open file descriptors in `/proc`.

```sh
python3 scripts/recover_x.py --port /dev/ttyACM0 --mac "$DISPLAY_MAC"
```

Only after the check confirms ROM mode with the boot pin released, repeat
the command with `--watchdog-reset --confirm-mac "$DISPLAY_MAC"`. This asks
the chip to sample the boot pin again and leaves flash untouched. Verify
the next two check-ins and the physical screen. A persistent power timeout
after a cold restart warrants checking the panel hardware and power supply.

### Signed OTA for the verified X profile

Set both environment variables when building the application. Use the same P-256
public key on every release and increase the positive 32-bit release number even
when the upstream version is unchanged. Keep the signing key off the device.

```sh
TRMNL_OTA_PUBLIC_KEY=/path/to/public.pem TRMNL_OTA_RELEASE=1 pio run -e TRMNL_X_local_verified
```

The public key must be a PEM SubjectPublicKeyInfo file. The display reports
`FW-OTA: TRMNL_X_local_verified:<release>:<sha256-of-public-pem>` on display
requests. The PEM uses LF and exactly one final newline. Without the build
variables, local builds ignore remote maintenance commands as before.

For a normal successful display reply, send `update_firmware: true`, a numeric
`firmware_release`, and a same-origin `firmware_url` ending in
`/api/trmnl/firmware/<sha256>.bin`. Use the application `firmware.bin` only.
Sign the ASCII text `TRMNL_X_local_verified:<release>:<sha256>` (no newline)
with ECDSA P-256 and SHA-256. Send the DER signature as lowercase hex in
`firmware_signature`. Both digests use lowercase hex.

The device rejects unsigned, older and equal releases. It fully refreshes the
update notice before writing the inactive slot and checks the received bytes
against the signed digest before selecting that slot. Remote reset and verbose
logging stay disabled. Firmware already on a device determines the security
of its first installation. Use a trusted connection for that step.
