<a name="readme-top"></a>

<div align="center">

<img src="./images/logo/alpstuga-esphome.svg" width="112" alt="ALPSTUGA ESPHome logo: a teal, pill-shaped ALPSTUGA with a thermometer, a minus sign and Wi-Fi waves">

# ALPSTUGA ESPHome

**Fix the IKEA ALPSTUGA's temperature, calibrate its CO₂ if needed, and get all its values over Wi-Fi.**

<sub>Only one IKEA ALPSTUGA was destroyed in the making of this project (because I am stupid 😉).</sub>

[![ESPHome 2026.11 or newer](https://img.shields.io/badge/ESPHome-%E2%89%A5%202026.11-16232C)](#software)
[![Home Assistant](https://img.shields.io/badge/Home%20Assistant-ESPHome%20API-18BCF2?logo=homeassistant&logoColor=white)](#home-assistant-entities)
[![Board: Seeed XIAO ESP32-C3](https://img.shields.io/badge/board-XIAO%20ESP32--C3-0E8F8A)](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link)
[![Docs](https://img.shields.io/badge/docs-tuct.github.io%2Falpstuga--esphome-0E8F8A)](https://tuct.github.io/alpstuga-esphome/)
[![License](https://img.shields.io/github/license/tuct/alpstuga-esphome?color=6B7A83)](./LICENSE)

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/P4P721ETB5)

[Why](#why) · [How it works](#how-it-works) · [Hardware](#hardware) · [Wiring](#wiring) · [Software](#software) · [Tuning the offset](#tuning-the-offset) · [Using a SEN66](#using-a-sen66) · [More projects](#more-projects)

<img src="./images/xiao-fitted.jpg" width="720" alt="The ALPSTUGA opened with the XIAO fitted: the main board in one half of the case, the SEN63C in the other, the XIAO wrapped in tape at the rounded end above the sensor, and its wires looped beside the sensor">

</div>

> [!TIP]
> **CO₂ reads too high?** Calibrate it with an open window: air the room with a
> through-draught, let the reading settle for 20 to 30 minutes, then press **Calibrate CO2**
> with the outdoor value (about 430 ppm). No reference meter needed. My unit read 709 ppm too
> high before. See [Calibrating CO₂](#calibrating-co₂).
>
> **Better: replace the SEN63C with a SEN66.** It costs more and takes more work (open the
> case, swap the sensor), but its CO₂ is far more accurate, and it adds a VOC and a NOx
> index. See [Using a SEN66](#using-a-sen66).

## Why

My ALPSTUGA showed a temperature about 1.7 °C above a reference thermometer, and IKEA
offers no way to correct it. Some owners also see CO₂ readings a few hundred ppm too
high. The Sensirion SEN63C sensor inside has settings for both, so this project connects a
[Seeed XIAO ESP32-C3](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link)
to the sensor's I²C bus and changes them from Home Assistant:

- **Temperature offset.** You set it in Home Assistant and the sensor applies it, so the
  display, Matter and Home Assistant all show the corrected value.
- **CO₂ calibration, if needed.** If your unit reads high, recalibrate it against fresh
  outdoor air (about 430 ppm), no reference meter needed. You can also switch the sensor's
  automatic self-calibration on or off.
- **Values over Wi-Fi.** PM1.0 to PM10, humidity, temperature and CO₂ reach Home Assistant
  through ESPHome, in addition to Matter over Thread. The XIAO decodes the reads that IKEA's
  MCU already makes, so it adds no traffic on the bus.
- **Sensor care.** The XIAO cleans the sensor's fan once a week, which the SEN6x doesn't do
  by itself, and can correct CO₂ for your altitude or the air pressure.
- **Optional: a SEN66 instead of the SEN63C.** It measures CO₂ more accurately and adds a
  VOC and a NOx index, and the XIAO keeps the VOC learning across resets. IKEA's display
  and Matter keep working: see [Using a SEN66](#using-a-sen66).

**Not possible:**

- Setting the offset on the device itself: only from Home Assistant.
- Switching the display on or off. The display belongs to IKEA's MCU, and the XIAO only
  shares the sensor bus with it.

**The XIAO heats the case too.** An ESP32-C3 with Wi-Fi on adds noticeable warmth inside
the ALPSTUGA, so after this mod the raw reading is even higher than the original ~1.7 °C.
The offset compensates for that as well. In the build shown, the right offset turned out
to be **−5 °C**, so the XIAO adds about 3.3 °C on top of IKEA's 1.7 °C. That is the
default. Check it for your own unit (see [Tuning the offset](#tuning-the-offset)).

## How it works

The ALPSTUGA has an EFR32MG24 MCU, which runs Matter over Thread. It talks to a Sensirion
SEN63C sensor at I²C address `0x6B`.

The SEN6x sensors offer five temperature offset slots, numbered 0 to 4. They are set with
the command `0x60B2`, and the offsets of all slots add up. Captures of the bus show how
IKEA's firmware (1.0.26) uses them:

| Slot | Written by | Value |
|---|---|---|
| 0 | IKEA, once at boot | −0.99 °C, time constant 1560 s |
| 1 | IKEA, when the display state changes | 0 / −0.565 / −0.85 °C, time constant 1320 s |
| 2 | **this project** | your offset, −5 °C by default |
| 3, 4 | unused | |

The sensor forgets these settings on reset or power loss. That is why the XIAO stays
connected all the time and does the following:

1. **It listens.** An interrupt catches each START condition on the bus and then follows
   the whole transfer, which takes about 2.6 ms every ~10 s. The firmware decodes:
   - the MCU's measured-value reads (`0x0471`) into sensors;
   - IKEA's own offset writes (`0x60B2`);
   - sensor resets (`0xD304`), after which it sets everything again that the sensor forgot;
   - fan cleanings by IKEA (`0x5607`), see [Fan cleaning](#fan-cleaning).
2. **It writes slot 2.** It waits until a poll has finished and the bus has been quiet
   for 300 ms. Then it writes the offset as a second I²C controller, with arbitration
   detection.
3. **It rewrites slot 2** after every sensor reset, 30 s after boot, and every 60 min as
   a safety net.

The XIAO's pins stay high-impedance except during its own frames.

### CO₂ commands

The CO₂ commands (forced recalibration, automatic self-calibration and the CO₂ factory
reset) only work while the sensor is idle, and IKEA's MCU keeps it measuring. The same
goes for the altitude, the SEN66's VOC and NOx tuning and fan cleaning. So when you
start one, the XIAO waits for the MCU's next poll and then, in the ~10 s before the
following one:

1. stops the measurement (`0x0104`) and waits 1.4 s, as the datasheet requires;
2. sends the commands: CO₂ factory reset (`0x6754`), automatic self-calibration
   (`0x6711`, then reads it back), forced recalibration (`0x6707`, then reads the
   correction), altitude (`0x6736`), VOC and NOx tuning (`0x60D0`, `0x60E1`), VOC
   algorithm state (`0x6181`), fan cleaning (`0x5607`);
3. starts the measurement again (`0x0021`) and rewrites slot 2.

The XIAO never does this within 30 s of a measurement start, its own or IKEA's: the SEN63C
conditions its CO₂ sensor for the first 24 s, and stopping it for these commands in that
time sets a CO₂ sensor error (datasheet section 4.8.1).

This takes 2 to 3.5 s, so the MCU's next poll finds the sensor measuring again. Stopping
is not a reset, so the temperature offsets in all slots should stay; the XIAO rewrites
slot 2 afterwards anyway. The CO₂ value takes up to about 25 s to come back after a
restart, so the display may show no CO₂ for one or two polls.

Fan cleaning is the exception to the timing: the fan runs for 10 s and the sensor must
stay idle that long, so IKEA's MCU misses one poll. In testing, the display and Matter
simply kept their last values.

In the [capture](i2c_start.txt), IKEA's firmware never sends any of these commands: only
the reset, the start, the offset writes and the reads.

## Hardware

- IKEA ALPSTUGA
- [Seeed XIAO ESP32-C3](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link)
- 4 thin wires
- 4 iFixit Opening Picks, or similar thin, flexible plastic picks

<table>
<tr><th><a href="https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link">Seeed XIAO ESP32-C3</a></th></tr>
<tr>
<td align="center"><a href="https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link"><img src="./images/xiao/xiao-esp32c3.jpg" width="150" alt="Seeed XIAO ESP32-C3, top"></a></td>
</tr>
</table>

### Opening the case

The cover is held by clips only. This video shows how to open it:

[<img src="https://img.youtube.com/vi/h0l0PaoOuWk/hqdefault.jpg" width="480" alt="Video: opening the IKEA ALPSTUGA (opens on YouTube)">](https://youtu.be/h0l0PaoOuWk)

*Click the picture to watch the video on YouTube.*

1. **Start at the bottom edge.** Push an opening pick into the seam between the cover and
   the housing.
2. **Then insert 3 more picks** along both sides, 4 in total. Insert each one; don't slide
   a single pick around the seam. Once all four are in, the clips let go.

The main board and the SEN63C module are underneath.

![Where the 4 opening picks go: start at the bottom edge, then 3 more along both sides](images/opening-the-case-annotated.png)

**Important: put the picks in right at the clips.** The circles below show where the clips
sit, on the housing and on the cover. Push the picks in at these spots with quite some
force, but gently, so the clips release without breaking.

![Clip positions on the housing and the cover](images/case-clips.png)

### Wiring

| XIAO pin | GPIO | Connects to |
|---|---|---|
| D5 | GPIO7 | I²C **SDA** between the MCU and the SEN63C |
| D4 | GPIO6 | I²C **SCL** between the MCU and the SEN63C |
| GND | | ALPSTUGA GND |
| 5V | | 5 V from the ALPSTUGA's USB-C input |

SDA, SCL and GND are tapped on the 6-wire cable between the main board and the sensor.
Count the wires from the red one:

| Wire | Signal | XIAO pin |
|---|---|---|
| 1 (red) | VDD | not tapped |
| 2 | GND | GND |
| 3 | SDA | D5 (GPIO7) |
| 4 | SCL | D4 (GPIO6) |
| 5, 6 | not connected | |

> **Plug the cable into the sensor with the red wire on the left**, as in the photo. The
> cable also fits the other way round, with red on the right. The sensor still works then,
> but the wires to tap are swapped.

![Sensor cable: wires 2, 3 and 4 are tapped](images/sen63c-cable-wires.png)

+5 V for the XIAO comes from the solder point at the USB-C input board.

![Wiring: SDA, SCL, GND at the sensor cable, +5V at the USB-C board](images/alpstuga-xiao-wiring-annotated.png)

The same photo without labels: [alpstuga-xiao-wiring.png](images/alpstuga-xiao-wiring.png)

Notes:

- **GND is required**, even while you test with the XIAO on your PC's USB. Without it, the
  ALPSTUGA's ground floats against your PC's at mains frequency. Both bus lines then swing
  at 50 Hz on the XIAO's side, and nothing works.
- **Do not add pull-up resistors.** The ALPSTUGA already has them. The bus runs at 3.3 V
  and about 78 kHz.
- **SDA and SCL are easy to mix up.** If the "Bus transactions seen" counter rises by
  about 40 per 10 s instead of 2, swap `sda_pin` and `scl_pin` in the YAML.
  Also check the cable orientation at the sensor (see above).
- **Do not power the XIAO from USB and 5V at the same time** without a diode. To flash it
  over USB, unplug the ALPSTUGA first, or update it over the air.

### Fitting the XIAO inside

1. Put the XIAO into the gap between the sensor module and the housing wall, at the
   rounded end.
2. Turn it so that its USB-C port faces the top of the ALPSTUGA.
3. Close the case carefully. The wires must not get pinched and must not lie on the 5
   buttons: 4 along the top edge of the board and 1 in the middle. Keep them only as long as needed, shorter than in the photos.

![Where the XIAO goes, and the buttons to keep clear when closing](images/xiao-placement.png)

The photo at the top shows it fitted, before closing: the XIAO in tape at the rounded end
above the sensor.

## Software

The config is [esphome/alpstuga-star.yaml](esphome/alpstuga-star.yaml). The custom
component is in [esphome/components/star_injector/](esphome/components/star_injector/).
It was tested with ESPHome 2026.11 and ESP-IDF.

1. Copy [esphome/secrets.example.yaml](esphome/secrets.example.yaml) to
   `esphome/secrets.yaml` and fill it in. Git ignores `secrets.yaml`.
2. Flash the XIAO: `esphome run alpstuga-star.yaml`, run in the `esphome/` folder.
3. Add the device in Home Assistant.

### Home Assistant entities

![The device in Home Assistant: sensors with CO₂, humidity, PM, temperature, VOC and NOx index, and the activity log with a fan cleaning and the self-calibration read back](images/home-assistant-device.png)

<p>
<img src="./images/ha-config.png" width="320" alt="The Configuration card in Home Assistant: Calibrate CO2, Clean fan, CO2 calibration reference, CO2 factory reset, CO2 self-calibration, Fan cleaning interval, Offset time constant, Read CO2 self-calibration, Reset VOC learning, Restart, Temperature offset, Write offset now">
<img src="./images/ha-diagnostic.png" width="320" alt="The Diagnostic card in Home Assistant: bus transactions, CO2 calibration correction, CO2 last result, CO2 self-calibration in sensor, hours since fan cleaning, IKEA offset slots 0 and 1, sensor model SEN66 (bridged), sensor resets, sniffer frame errors, STAR last result, writes and failures, VOC learning backed up, WiFi signal">
</p>

*These screenshots are from the [SEN66 config](#software-for-the-sen66). With the stock
SEN63C, there is no VOC index, NOx index, VOC learning, Reset VOC learning or Sensor
model; everything else is the same.*

| Entity | Meaning |
|---|---|
| Temperature, Humidity, CO2, PM1.0 / 2.5 / 4.0 / 10 | What the ALPSTUGA measures, after all offsets |
| **Temperature offset** (config) | Your offset for slot 2. It is saved on the XIAO. |
| **Offset time constant** (config) | How gradually a new offset takes effect, in seconds |
| Write offset now (button) | Writes slot 2 at the next quiet moment |
| **Offset in sensor** | The offset the sensor confirmed in slot 2 |
| STAR last result | `ok`, or the reason the last write failed |
| STAR writes / STAR write failures | Counters |
| IKEA offset slot 0 / 1 | IKEA's own offsets, seen when IKEA writes them |
| Sensor resets by MG24 | How often the MCU reset the sensor; each reset triggers a rewrite |
| Bus transactions seen, Sniffer frame errors | Bus health |
| **CO2 calibration reference** (config) | The CO₂ level for **Calibrate CO2**, 420 ppm by default |
| Calibrate CO2 (button) | Forced recalibration to the reference, at the next poll |
| **CO2 self-calibration** (config) | The sensor's automatic self-calibration; on by default |
| CO2 factory reset (button) | Erases the CO₂ calibration history and settings |
| CO2 self-calibration in sensor | The setting as read from the sensor: with the first CO₂ command after boot, after each change, and on **Read CO2 self-calibration** |
| CO2 calibration correction | How far the last recalibration moved the reading, in ppm |
| CO2 last result | `FRC ok: …`, `ASC on/off`, or why a CO₂ command failed |
| Clean fan (button) | Fan at full speed for 10 s; also done automatically, see [Fan cleaning](#fan-cleaning) |
| **Fan cleaning interval** (config) | Days of operation between two automatic cleanings, 7 by default; 0 turns it off |
| Hours since fan cleaning | Operating hours since the last cleaning, the XIAO's or IKEA's |

### Tuning the offset

The sensor applies a new offset gradually, according to the time constant. At the default
1500 s, a new offset takes about 25 min to reach 63 % and about 75 min to apply almost
fully.

To check an offset quickly:

1. Set **Offset time constant** to 0.
2. Change **Temperature offset**.
3. Watch **Offset in sensor** update after the next poll, which is at most about 10 s.
   The temperature jumps at the same time.
4. Set the time constant back to about 1500 s, so that later changes don't make the
   reading jump.

To find the right offset, put a reference thermometer next to the ALPSTUGA and let both
settle for at least an hour. Do this with the XIAO installed and the case closed. The
XIAO's own heat adds to IKEA's error: in the build shown, the result was −5 °C.

### Calibrating CO₂

The SEN63C's CO₂ accuracy is ±(100 ppm + 10 % of the reading), and the sensor corrects
itself over time with its automatic self-calibration (ASC). ASC assumes the ALPSTUGA sees
fresh air (about 400 ppm) at least once a week. If yours reads high and doesn't recover,
recalibrate it by hand (forced recalibration, FRC). You don't need a reference meter:
fresh outdoor air is the reference.

**1. Find the outdoor CO₂ level.** Look up the current value for your region; the
background level is about 430 ppm in 2026 (431 ppm in Vienna in December 2026). Near busy
roads or in a city centre, outdoor air is often 10 to 30 ppm higher.

**2. Get the ALPSTUGA into outdoor air, without leaving its operating range.** The
datasheet recommends 10 to 40 °C and 20 to 80 % RH, never condensing. In summer you can put
it outside, in the shade and out of the rain. In winter, air the room instead:

- open the windows wide on opposite sides for a through-draught, and put the ALPSTUGA
  near an open window, but not in the cold air stream;
- leave the room: one person nearby is enough to raise the reading;
- let the sensor settle for 20 to 30 minutes: **CO2** should have stopped falling and
  stayed flat for at least the last 5 minutes;
- don't bring a unit that has been outside in the cold straight into a warm room: let it
  warm up in its box first, so no condensation forms inside.

**3. Calibrate.** Set **CO2 calibration reference** (1) to the outdoor value, for example
431 ppm, and press **Calibrate CO2** (2) while the reading is still flat. **CO2 last result**
shows `FRC ok` with the correction, usually within 15 s. The XIAO refuses to calibrate
outside the datasheet's recommended range: when the ALPSTUGA reads 10 °C or lower
(`FRC refused: temperature not above 10 °C`), or humidity below 20 % or above 80 %
(`FRC refused: humidity not 20 to 80 %`).

<img src="./images/ha-config-co2.png" width="320" alt="The Configuration card with CO2 calibration reference marked 1 and Calibrate CO2 marked 2">

If the room air doesn't quite reach outdoor level, the calibration ends up slightly low.
Prefer a long, strong draught over a short one, and if the plateau is clearly above the
outdoor value even with a full draught, wait longer instead of calibrating early.

The recalibration is stored in the sensor and survives power cycles. The XIAO runs it on the
next poll after the button press, unless the sensor was started less than 3 minutes ago
(power-up, reset, or another CO₂ command): then it waits until 3 minutes have passed, as
the datasheet asks. **CO2 last result** shows the time left. For best accuracy, run the
ALPSTUGA for at least 12 hours first: the datasheet specifies the SEN63C's accuracy after
12 hours of operation.

Leave **CO2 self-calibration** on afterwards, and air the room now and then; ASC then keeps
the calibration correct. Turn it off only if the ALPSTUGA never sees fresh air, for example
in a room that is always occupied. The sensor turns ASC back on whenever it resets, so the
XIAO turns it off again after every reset. **CO2 factory reset** erases the calibration
history; the sensor then starts its self-calibration from scratch.

### Fan cleaning

The fan pulls dust through the particle sensor, and over time some of it settles. A fan
cleaning runs the fan at full speed for 10 s to blow it out. The older SEN5x sensors did
this by themselves once a week; the SEN6x has no automatic cleaning, so the XIAO starts
one after **Fan cleaning interval** days of operation, 7 by default (0: only with the
**Clean fan** button). **Hours since fan cleaning** shows how far along it is; the XIAO
keeps the count in flash, so reboots don't reset it.

If IKEA's firmware ever cleans the fan itself (`0x5607`), the XIAO sees the command on the
bus and starts counting from zero again, so the fan isn't cleaned twice. The
[capture](i2c_start.txt) has no such command, but it covers only 6 minutes.

IKEA's MCU misses one poll during the cleaning; with the SEN63C, CO₂ is unknown for one or
two polls afterwards, as after any restart.

### Pressure compensation for CO₂

The CO₂ reading depends on air pressure, and the sensor assumes sea level (1013 hPa) unless
told otherwise. At a few hundred metres the reading is a few percent low. Under `co2:` in
the YAML, set one of these (the names are the same as in ESPHome's `sen6x`):

- `altitude_compensation: 200m`: your altitude. This needs the sensor idle, so the XIAO
  stops the measurement briefly once after each sensor reset.
- `ambient_pressure_compensation_source:` the id of a pressure sensor, for example one
  imported from Home Assistant. This works while the sensor measures, so it costs no stop,
  and it follows the weather. It overrides the altitude.
- `ambient_pressure_compensation: 1000`: a fixed pressure in hPa.

The sensor forgets all of these when it resets; the XIAO sets them again.

### Debugging

- Set `log_traffic: true` in the YAML. Every bus transaction then appears in the log, for
  example `Bus: D6 04 71` for a write and `Bus: D7 …` with 21 more bytes for a read.
  Turn it off again once everything works.
- To see the values and the live log in a browser at `http://alpstuga-star.local`, add
  `web_server:` with `version: 3` to the YAML. It is left out to save memory.
- [decode_sen6x.py](decode_sen6x.py) decodes a Saleae Logic 2 I²C export (TSV or CSV)
  into SEN6x commands, and checks the CRCs:
  `python decode_sen6x.py i2c_start.txt`.
  [i2c_start.txt](i2c_start.txt) is a capture from the original firmware: one boot and
  about 6 minutes of normal operation.

## Using a SEN66

The SEN66 fits in place of the ALPSTUGA's SEN63C: same size, same connector. It measures
CO₂ with a photoacoustic NDIR sensor instead of the SEN63C's thermal-conductivity sensor,
and adds VOC and NOx:

| | SEN63C (stock) | SEN66 |
|---|---|---|
| CO₂ accuracy | ±(100 ppm + 10 %) | ±(50 ppm + 2.5 %) up to 1000 ppm |
| CO₂ range | 380 to 32,000 ppm | 0 to 40,000 ppm |
| Accurate after | 12 h of operation and fresh air | a calibration, or 2 days with fresh air |
| VOC index, NOx index | no | yes |
| PM, humidity, temperature | yes | yes, the same |

In my test, the difference was large. At an open window, the SEN66 read **444 ppm**, close
to the outdoor level, while the stock SEN63C read **1240 ppm**, about 800 ppm too high. That
is far outside the SEN63C's spec, and matches other owners who report 800 ppm and more
outdoors. Part of it may be warm-up: after more than 3 hours off, the SEN63C needs up to an
hour of measuring to reach its accuracy. If yours stays far off after that, a
[forced recalibration](#calibrating-co₂) fixes the offset, but not the spread.

IKEA's firmware can't read a SEN66 on its own. With the bridge described below, the XIAO
answers for it, so the ALPSTUGA's display and Matter keep working. Tested: every IKEA poll
gets the SEN66's values with valid checksums, the display and Matter show them, and
outdoors the SEN66 read plausible outdoor values without any calibration. Fan cleaning and
the VOC backup across a power cycle work too.

<img src="./images/sen66-test-setup.jpg" width="480" alt="Test setup: a SEN66 module, label SEN66-SIN-T, plugged into the ALPSTUGA's sensor cable next to the opened front with the XIAO wired to the board and a Saleae logic analyzer clipped on, while the display shows a reading">

*Testing the bridge: the SEN66 on the ALPSTUGA's sensor cable, the XIAO wired to the
board, a logic analyzer on the bus, and IKEA's display showing the value it got through
the bridge.*

### Swapping the sensor

Open the case first, as in [Opening the case](#opening-the-case) (there is a video too).
The SEN63C is held in the housing by a soft adhesive pad.

1. Warm the pad gently, for example with a hair dryer, until it lets go, then lift the
   SEN63C out. Keep it warm, not hot: the sensor's absolute maximum storage temperature
   is 70 °C.
2. Move the pad over to the SEN66 and press it into the same place.
3. Plug the 6-wire cable into the SEN66; it has the same connector.

<img src="./images/sensor-swap.jpg" width="720" alt="Two halves of the ALPSTUGA case and a sensor taken out of it: on the left a SEN63C lies in one half, label side up; in the middle the removed sensor, its front still covered in the white adhesive; on the right the case half it was glued to, with the air holes and glue residue">

*Left: a SEN63C in one half of the case. Middle: a sensor taken out, with the soft
adhesive still on its front. Right: the case half it was glued to, behind the air holes.*

### Software for the SEN66

Flash [esphome/alpstuga-star-sen66.yaml](esphome/alpstuga-star-sen66.yaml) instead of
`alpstuga-star.yaml`: `esphome run alpstuga-star-sen66.yaml`. It is the same config, plus
`sen66_bridge: true` and these entities:

| Entity | Meaning |
|---|---|
| VOC index | Volatile organic compounds, 1 to 500; 100 is the average of the last 24 h |
| NOx index | Nitrogen oxides, 1 to 500; 1 is normal |
| VOC learning | Whether the VOC learning is backed up, or was restored after a reset |
| Reset VOC learning (button) | Forgets the backup; see below |
| Sensor model | `SEN66 (bridged)` once the bridge reads the SEN66 |

The temperature offset, the CO₂ commands, fan cleaning and pressure compensation work the
same as on the SEN63C. Check the offset again with a reference thermometer: the SEN66 may
heat the case differently.

### VOC learning and tuning

The VOC index can't be calibrated against a reference like CO₂. It is relative: the sensor
learns what is normal for the room (with a learning time of 12 h by default) and reports
100 for that, higher when the air is worse than usual. IKEA's firmware resets the sensor
at every power-up, and a reset throws that learning away.

So the XIAO reads the learned state (`0x6181`, works while measuring) every 10 minutes and
saves it to flash every hour and before an update. When the sensor was reset, by IKEA's
MCU or by a power cycle, the XIAO writes the state back before the next measurement start,
and the VOC index continues where it left off. Turn this off with
`algorithm_state_backup: false` under `voc_index:`.

After moving the ALPSTUGA to another room, or after it was unplugged for days, press
**Reset VOC learning** and then unplug it briefly: the sensor then learns from scratch.

The VOC and NOx algorithms take the same `algorithm_tuning:` options as in ESPHome's
`sen6x` (index offset, learning times, gating, gain); see the commented example in
[alpstuga-star-sen66.yaml](esphome/alpstuga-star-sen66.yaml) and Sensirion's VOC and NOx
index application notes. The sensor forgets them at every reset, so the XIAO sets them
again, and keeps the learned VOC state across the change.

### Why IKEA's firmware needs a bridge

In the [capture](i2c_start.txt), IKEA's firmware sends only four commands, and only one of
them is SEN63C-specific:

| Command | What | On a SEN66 |
|---|---|---|
| `0xD304` | Device reset, at boot | the same |
| `0x0021` | Start continuous measurement, at boot | the same |
| `0x60B2` | Temperature offset, slots 0 and 1 | the same |
| **`0x0471`** | **Read measured values, every ~10 s** | **doesn't exist**: the SEN66 uses `0x0300` |

It never checks which sensor is fitted (Get Product Name, `0xD014`). So on a SEN66 it
resets, starts and configures the sensor correctly, and then gets no values.

The two read replies also differ:

| Word | SEN63C `0x0471` (7 words) | SEN66 `0x0300` (9 words) |
|---|---|---|
| 1 to 4 | PM1.0, PM2.5, PM4.0, PM10 (uint16, ÷10) | the same |
| 5 | Humidity (int16, ÷100) | the same |
| 6 | Temperature (int16, ÷200) | the same |
| 7 | **CO₂ (int16, unknown = `0x7FFF`)** | VOC index (int16, ÷10) |
| 8 | | NOx index (int16, ÷10) |
| 9 | | **CO₂ (uint16, unknown = `0xFFFF`)** |

So the XIAO can't just send `0x0300` for IKEA: IKEA reads 7 words and would get the VOC
index where it expects CO₂. On the shared open-drain bus the XIAO also can't rewrite IKEA's
command; it can only pull bits low.

But the SEN66 acknowledges IKEA's unknown read and then sends only ones
(`D7 FF FF … FF`), so it never pulls SDA low. On the wired-AND bus the XIAO can pull SDA
low for its own 0 bits, and IKEA reads the XIAO's answer. That is the bridge:

1. About 7 s after each IKEA poll, the XIAO reads the SEN66 with `0x0300`.
2. It keeps the values in the SEN63C format: the first 6 words as they are, then CO₂ as
   int16 (`0xFFFF` becomes `0x7FFF`).
3. When IKEA sends `0x0471` and reads, the XIAO pulls SDA low for every 0 bit of that
   answer. It changes SDA only while SCL is low, so it never creates a START or STOP, and
   releases it for every ACK clock.

Values older than 30 s are not handed out; IKEA then gets the SEN66's ones, as without the
bridge.

## The debug header

Next to the MG24 chip, the main board has a row of pads labelled GND, VCC, SWDIO and
SWCLK, plus a separate RST pad. These are the chip's Serial Wire Debug (SWD) pins, used to
program and debug it. They have nothing to do with the sensor: probed while the ALPSTUGA
was running, SWDIO and SWCLK showed no traffic. The sensor's I²C bus is on the cable to the
sensor, see [Wiring](#wiring).

<img src="./images/mg24-debug-header.jpg" width="480" alt="The ALPSTUGA main board close up: the MG24 chip with a 39 MHz crystal, and to its left a row of round pads labelled GND, VCC, SWDIO and SWCLK, with a RST pad next to the crystal">

## Files

| Path | Contents |
|---|---|
| `esphome/alpstuga-star.yaml` | ESPHome config for the XIAO inside the ALPSTUGA |
| `esphome/alpstuga-star-sen66.yaml` | The same, with a SEN66 fitted instead of the SEN63C |
| `esphome/components/star_injector/` | The C++ component: bus listener, offset writer, CO₂ and sensor commands, SEN66 bridge |
| `esphome/secrets.example.yaml` | Template for `secrets.yaml` |
| `decode_sen6x.py`, `i2c_start.txt` | Capture decoder and the original capture |
| `images/` | Photos and the logo |
| `site/` | The docs site, [tuct.github.io/alpstuga-esphome](https://tuct.github.io/alpstuga-esphome/), built from this README |

## More projects

Mine, for more air quality devices on ESPHome and Home Assistant:

- [tuct/levoit](https://github.com/tuct/levoit): local ESPHome firmware for Levoit air purifiers and humidifiers
- [tuct/levoit-esphome-ha](https://github.com/tuct/levoit-esphome-ha): adds Levoit devices step by step and keeps their firmware up to date
- [tuct/room-climate-ha](https://github.com/tuct/room-climate-ha): a room's climate and air quality at a glance, with its purifiers, humidifiers and thermostat

## Disclaimer

Opening the ALPSTUGA voids its warranty. You do this at your own risk. This project is not
affiliated with IKEA or Sensirion.

## License

[MIT](LICENSE)

<sub>[↑ Back to top](#readme-top)</sub>
