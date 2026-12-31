<a name="readme-top"></a>

<div align="center">

<img src="./images/logo/alpstuga-esphome.svg" width="112" alt="ALPSTUGA ESPHome logo: a teal, pill-shaped ALPSTUGA with a thermometer, a minus sign and Wi-Fi waves">

# ALPSTUGA ESPHome

**Correct the temperature of the IKEA ALPSTUGA, calibrate its CO₂ sensor if necessary, and get all its values through Wi-Fi.**

<sub>I damaged only one IKEA ALPSTUGA during this project (my mistake 😉).</sub>

[![ESPHome 2026.11 or newer](https://img.shields.io/badge/ESPHome-%E2%89%A5%202026.11-16232C)](#software)
[![Home Assistant](https://img.shields.io/badge/Home%20Assistant-ESPHome%20API-18BCF2?logo=homeassistant&logoColor=white)](#home-assistant-entities)
[![Board: Seeed XIAO ESP32-C3](https://img.shields.io/badge/board-XIAO%20ESP32--C3-0E8F8A)](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link)
[![Docs](https://img.shields.io/badge/docs-tuct.github.io%2Falpstuga--esphome-0E8F8A)](https://tuct.github.io/alpstuga-esphome/)
[![License](https://img.shields.io/github/license/tuct/alpstuga-esphome?color=6B7A83)](./LICENSE)

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/P4P721ETB5)

[Why](#why) · [How it works](#how-it-works) · [Hardware](#hardware) · [Wiring](#wiring) · [Software](#software) · [Tuning the offset](#tuning-the-offset) · [Using a SEN66](#using-a-sen66) · [Full control with ESP32](#full-control-with-esp32) · [More projects](#more-projects)

<img src="./images/xiao-fitted.jpg" width="720" alt="The ALPSTUGA opened with the XIAO fitted: the main board in one half of the case, the SEN63C in the other, the XIAO wrapped in tape at the rounded end above the sensor, and its wires looped beside the sensor">

</div>

> [!TIP]
> **Is the CO₂ value too high?** Calibrate the sensor with outdoor air (approximately
> 430 ppm). You do not need a reference meter. Refer to [Calibrating CO₂](#calibrating-co₂).
>
> For a more accurate CO₂ value, replace the SEN63C with a SEN66. The SEN66 also gives a
> VOC index and a NOx index. Refer to [Using a SEN66](#using-a-sen66).

> [!NOTE]
> **Is the MCU of your ALPSTUGA defective?** You can use the display with an ESP32-S3. The
> display then shows the time, the values of the SEN63C or a game. Refer to
> [Full control with ESP32](#full-control-with-esp32).
>
> <a href="https://youtu.be/5HMRz7VVfkw"><img src="https://img.youtube.com/vi/5HMRz7VVfkw/hqdefault.jpg" width="360" alt="Video: Rock Dodge on the ALPSTUGA display"></a>

## Why

My ALPSTUGA showed a temperature approximately 1.7 °C higher than a reference thermometer.
IKEA gives no procedure to correct this. Some owners also get CO₂ values that are some
hundred ppm too high. The Sensirion SEN63C sensor in the ALPSTUGA has settings for these
two problems. This project connects a
[Seeed XIAO ESP32-C3](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link)
to the I²C bus of the sensor. You change the settings from Home Assistant:

- **Temperature offset.** You set the offset in Home Assistant, and the sensor applies it.
  Thus, the display, Matter and Home Assistant all show the corrected value.
- **CO₂ calibration, if necessary.** If the CO₂ values of your unit are too high, calibrate
  the sensor with outdoor air (approximately 430 ppm). You do not need a reference meter.
  You can also set the automatic self-calibration of the sensor to on or off.
- **Values through Wi-Fi.** ESPHome sends PM1.0 to PM10, humidity, temperature and CO₂ to
  Home Assistant. Matter over Thread continues to operate. The XIAO decodes the read
  commands that the IKEA MCU sends. Thus, the XIAO adds no traffic on the bus.
- **Sensor maintenance.** The XIAO cleans the fan of the sensor one time each week. The
  SEN6x does not do this automatically. The XIAO can also correct the CO₂ value for your
  altitude or for the air pressure.
- **Optional: a SEN66 in place of the SEN63C.** The SEN66 measures CO₂ more accurately. It
  also gives a VOC index and a NOx index. The XIAO keeps the VOC learning state after a
  reset. The IKEA display and Matter continue to operate. Refer to
  [Using a SEN66](#using-a-sen66).

**Not possible:**

- You cannot set the offset on the device. You can set it only from Home Assistant.
- You cannot turn the display on or off. The IKEA MCU controls the display. The XIAO only
  shares the sensor bus with the MCU.

**The XIAO also makes the case warmer.** An ESP32-C3 with Wi-Fi on adds heat in the
ALPSTUGA. Thus, after this modification, the raw temperature is even higher than the
initial error of 1.7 °C. The offset also compensates for this heat. In the unit shown, the
correct offset is **−5 °C**. Thus, the XIAO adds approximately 3.3 °C to the 1.7 °C error
from IKEA. The default offset is −5 °C. Do a check of the offset for your unit. Refer to
[Tuning the offset](#tuning-the-offset).

## How it works

The ALPSTUGA has an EFR32MG24 MCU. The MCU operates Matter over Thread. It communicates
with a Sensirion SEN63C sensor at I²C address `0x6B`.

The SEN6x sensors have five temperature offset slots, numbered 0 to 4. The command
`0x60B2` sets them. The sensor adds the offsets of all slots. Captures of the bus show how
the IKEA firmware (1.0.26) uses the slots:

| Slot | Written by | Value |
|---|---|---|
| 0 | IKEA, one time at start-up | −0.99 °C, time constant 1560 s |
| 1 | IKEA, when the display state changes | 0 / −0.565 / −0.85 °C, time constant 1320 s |
| 2 | **this project** | your offset, −5 °C by default |
| 3, 4 | not used | |

The sensor erases these settings after a reset or a power loss. Thus, the XIAO stays
connected all the time and does these tasks:

1. **It monitors the bus.** An interrupt detects each START condition on the bus. The XIAO
   then follows the full transfer. A transfer takes approximately 2.6 ms and occurs
   approximately every 10 s. The firmware decodes:
   - the read commands for measured values from the MCU (`0x0471`), into sensors;
   - the offset writes from IKEA (`0x60B2`);
   - the sensor resets (`0xD304`). After a reset, the XIAO sets again all the settings that
     the sensor erased;
   - the fan cleanings from IKEA (`0x5607`). Refer to [Fan cleaning](#fan-cleaning).
2. **It writes slot 2.** It waits until a poll is complete and the bus has no traffic for
   300 ms. Then it writes the offset as a second I²C controller, with arbitration
   detection.
3. **It writes slot 2 again** after each sensor reset, 30 s after start-up, and every
   60 min as a safety measure.

The pins of the XIAO stay at high impedance. They change only during the frames of the
XIAO.

### CO₂ commands

The CO₂ commands (forced recalibration, automatic self-calibration and CO₂ factory reset)
operate only when the sensor is idle. But the IKEA MCU keeps the sensor in measurement
mode. This is also true for the altitude, the VOC and NOx tuning of the SEN66, and the fan
cleaning. Thus, when you start one of these commands, the XIAO waits for the next poll from
the MCU. Then, in the approximately 10 s before the subsequent poll, the XIAO does these
steps:

1. It stops the measurement (`0x0104`) and waits 1.4 s, as the datasheet specifies.
2. It sends the commands: CO₂ factory reset (`0x6754`), automatic self-calibration
   (`0x6711`, then it reads the setting back), forced recalibration (`0x6707`, then it reads
   the correction), altitude (`0x6736`), VOC and NOx tuning (`0x60D0`, `0x60E1`), VOC
   algorithm state (`0x6181`), fan cleaning (`0x5607`).
3. It starts the measurement again (`0x0021`) and writes slot 2 again.

The XIAO does not do this in the first 30 s after a measurement start, from the XIAO or
from IKEA. The SEN63C conditions its CO₂ sensor during the first 24 s. If a command stops
the sensor during this time, the sensor sets a CO₂ sensor error (datasheet section 4.8.1).

This procedure takes 2 to 3.5 s. Thus, at the next poll from the MCU, the sensor is in
measurement mode again. A stop is not a reset, thus the temperature offsets in all slots
stay. As a safety measure, the XIAO writes slot 2 again after the stop. After a restart,
the CO₂ value can take up to approximately 25 s to return. Thus, the display can show no
CO₂ value for one or two polls.

The fan cleaning has a different timing. The fan operates for 10 s, and the sensor must
stay idle for this time. Thus, the IKEA MCU does not get one poll. In tests, the display
and Matter kept their last values.

In the [capture](i2c_start.txt), the IKEA firmware sends none of these commands. It sends
only the reset, the start, the offset writes and the reads.

## Hardware

- IKEA ALPSTUGA
- [Seeed XIAO ESP32-C3](https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link)
- 4 thin wires
- 4 iFixit Opening Picks, or equivalent thin, flexible plastic picks

<table>
<tr><th><a href="https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link">Seeed XIAO ESP32-C3</a></th></tr>
<tr>
<td align="center"><a href="https://www.seeedstudio.com/Seeed-XIAO-ESP32C3-p-5431.html?sensecap_affiliate=3gGMlPv&referring_service=link"><img src="./images/xiao/xiao-esp32c3.jpg" width="150" alt="Seeed XIAO ESP32-C3, top"></a></td>
</tr>
</table>

### Opening the case

Only clips hold the cover. This video shows how to open the case:

[<img src="https://img.youtube.com/vi/h0l0PaoOuWk/hqdefault.jpg" width="480" alt="Video: opening the IKEA ALPSTUGA (opens on YouTube)">](https://youtu.be/h0l0PaoOuWk)

*Click the picture to watch the video on YouTube.*

1. **Start at the bottom edge.** Push an opening pick into the gap between the cover and
   the housing.
2. **Put in 3 more picks** along the two sides, 4 picks in total. Put in each pick
   separately. Do not move one pick along the gap. When all four picks are in, the clips
   release.

The main board and the SEN63C module are below the cover.

![Where the 4 opening picks go: start at the bottom edge, then 3 more along both sides](images/opening-the-case-annotated.png)

**Important: put the picks in directly at the clips.** The circles below show the clip
positions on the housing and on the cover. Push the picks in at these positions with a
firm force, but push smoothly. This releases the clips and does not break them.

![Clip positions on the housing and the cover](images/case-clips.png)

### Wiring

| XIAO pin | GPIO | Connects to |
|---|---|---|
| D5 | GPIO7 | I²C **SDA** between the MCU and the SEN63C |
| D4 | GPIO6 | I²C **SCL** between the MCU and the SEN63C |
| GND | | ALPSTUGA GND |
| 5V | | 5 V from the USB-C input of the ALPSTUGA |

Connect SDA, SCL and GND to the 6-wire cable between the main board and the sensor. Count
the wires from the red wire:

| Wire | Signal | XIAO pin |
|---|---|---|
| 1 (red) | VDD | not connected |
| 2 | GND | GND |
| 3 | SDA | D5 (GPIO7) |
| 4 | SCL | D4 (GPIO6) |
| 5, 6 | not connected | |

> **Connect the cable to the sensor with the red wire on the left**, as the photo shows.
> The cable also fits in the opposite direction, with the red wire on the right. The sensor
> then also operates, but the signals on the wires are in a different sequence.

![Sensor cable: wires 2, 3 and 4 are tapped](images/sen63c-cable-wires.png)

The XIAO gets +5 V from the solder point on the USB-C input board.

![Wiring: SDA, SCL, GND at the sensor cable, +5V at the USB-C board](images/alpstuga-xiao-wiring-annotated.png)

The same photo without labels: [alpstuga-xiao-wiring.png](images/alpstuga-xiao-wiring.png)

Notes:

- **Connect GND.** Also connect GND when you test the XIAO on the USB port of your PC.
  Without GND, the ground of the ALPSTUGA floats against the ground of your PC at mains
  frequency. Then the two bus lines change at 50 Hz on the side of the XIAO, and nothing
  operates.
- **Do not add pull-up resistors.** The ALPSTUGA has them. The bus operates at 3.3 V and
  approximately 78 kHz.
- **Make sure that SDA and SCL are not interchanged.** If the "Bus transactions seen"
  counter increases by approximately 40 in 10 s (not by 2), interchange `sda_pin` and
  `scl_pin` in the YAML. Also examine the direction of the cable at the sensor (refer to
  the instruction above).
- **Do not supply power to the XIAO from USB and 5V at the same time** without a diode.
  To flash the XIAO through USB, disconnect the ALPSTUGA first. Or update the XIAO over
  the air.

### Fitting the XIAO inside

1. Put the XIAO into the gap between the sensor module and the housing wall, at the
   rounded end.
2. Turn the XIAO until its USB-C port points to the top of the ALPSTUGA.
3. Close the case carefully. Make sure that the case does not pinch the wires. Make sure
   that the wires do not lie on the 5 buttons: 4 buttons along the top edge of the board
   and 1 button in the middle. Make the wires only as long as necessary, shorter than in
   the photos.

![Where the XIAO goes, and the buttons to keep clear when closing](images/xiao-placement.png)

The photo at the top shows the installed XIAO before you close the case. The XIAO is in
tape at the rounded end, above the sensor.

## Software

The configuration is [esphome/alpstuga-star.yaml](esphome/alpstuga-star.yaml). The custom
component is in [esphome/components/star_injector/](esphome/components/star_injector/).
It is tested with ESPHome 2026.11 and ESP-IDF.

1. Copy [esphome/secrets.example.yaml](esphome/secrets.example.yaml) to
   `esphome/secrets.yaml`. Fill in your values. Git ignores `secrets.yaml`.
2. In the `esphome/` folder, run `esphome run alpstuga-star.yaml` to flash the XIAO.
3. Add the device in Home Assistant.

### Home Assistant entities

![The device in Home Assistant: sensors with CO₂, humidity, PM, temperature, VOC and NOx index, and the activity log with a fan cleaning and the self-calibration read back](images/home-assistant-device.png)

<p>
<img src="./images/ha-config.png" width="320" alt="The Configuration card in Home Assistant: Calibrate CO2, Clean fan, CO2 calibration reference, CO2 factory reset, CO2 self-calibration, Fan cleaning interval, Offset time constant, Read CO2 self-calibration, Reset VOC learning, Restart, Temperature offset, Write offset now">
<img src="./images/ha-diagnostic.png" width="320" alt="The Diagnostic card in Home Assistant: bus transactions, CO2 calibration correction, CO2 last result, CO2 self-calibration in sensor, hours since fan cleaning, IKEA offset slots 0 and 1, sensor model SEN66 (bridged), sensor resets, sniffer frame errors, STAR last result, writes and failures, VOC learning backed up, WiFi signal">
</p>

*These screenshots show the [SEN66 configuration](#software-for-the-sen66). With the
standard SEN63C, these entities are not available: VOC index, NOx index, VOC learning,
Reset VOC learning and Sensor model. All other entities are the same.*

| Entity | Function |
|---|---|
| Temperature, Humidity, CO2, PM1.0 / 2.5 / 4.0 / 10 | The values that the ALPSTUGA measures, after all offsets |
| **Temperature offset** (config) | Your offset for slot 2. The XIAO saves it. |
| **Offset time constant** (config) | Sets how gradually a new offset applies, in seconds |
| Write offset now (button) | Writes slot 2 when the bus is idle again |
| **Offset in sensor** | The offset in slot 2, as the sensor confirms it |
| STAR last result | `ok`, or the cause of the last write failure |
| STAR writes / STAR write failures | Counters |
| IKEA offset slot 0 / 1 | The offsets from IKEA, when IKEA writes them |
| Sensor resets by MG24 | The number of sensor resets from the MCU. After each reset, the XIAO writes slot 2 again. |
| Bus transactions seen, Sniffer frame errors | Bus status |
| **CO2 calibration reference** (config) | The CO₂ value for **Calibrate CO2**. The default is 420 ppm. |
| Calibrate CO2 (button) | Starts a forced recalibration to the reference at the next poll |
| **CO2 self-calibration** (config) | The automatic self-calibration of the sensor. The default is on. |
| CO2 factory reset (button) | Erases the CO₂ calibration history and settings |
| CO2 self-calibration in sensor | The setting that the XIAO reads from the sensor: with the first CO₂ command after start-up, after each change, and when you push **Read CO2 self-calibration** |
| CO2 calibration correction | The change that the last recalibration made to the value, in ppm |
| CO2 last result | `FRC ok: …`, `ASC on/off`, or the cause of a CO₂ command failure |
| Clean fan (button) | Operates the fan at full speed for 10 s. The XIAO also does this automatically. Refer to [Fan cleaning](#fan-cleaning). |
| **Fan cleaning interval** (config) | The days of operation between two automatic cleanings. The default is 7. 0 sets the automatic cleaning to off. |
| Hours since fan cleaning | The hours of operation since the last cleaning, from the XIAO or from IKEA |

### Tuning the offset

The sensor applies a new offset gradually, as the time constant specifies. At the default
of 1500 s, a new offset gets to 63 % after approximately 25 min. It applies almost fully
after approximately 75 min.

To do a quick check of an offset:

1. Set **Offset time constant** to 0.
2. Change **Temperature offset**.
3. Make sure that **Offset in sensor** changes after the next poll (maximum approximately
   10 s). The temperature changes at the same time.
4. Set the time constant back to approximately 1500 s. This prevents sudden changes of the
   value after subsequent offset changes.

To find the correct offset:

1. Install the XIAO and close the case.
2. Put a reference thermometer adjacent to the ALPSTUGA.
3. Wait at least one hour, until the two values are stable.
4. Set **Temperature offset** so that the ALPSTUGA shows the same value as the reference
   thermometer.

The heat from the XIAO adds to the IKEA error. In the unit shown, the result was −5 °C.

### Calibrating CO₂

The SEN63C has a CO₂ accuracy of ±(100 ppm + 10 % of the value). The sensor corrects
itself over time with its automatic self-calibration (ASC). ASC assumes that the ALPSTUGA
gets fresh air (approximately 400 ppm) at least one time each week. If your unit shows
values that are too high and does not recover, do a manual recalibration (forced
recalibration, FRC). You do not need a reference meter. Fresh outdoor air is the
reference.

**1. Find the outdoor CO₂ value.** Find the current value for your region. In 2026, the
background value is approximately 430 ppm (431 ppm in Vienna in December 2026). Near roads
with much traffic or in a city center, the outdoor value is frequently 10 to 30 ppm
higher.

**2. Put the ALPSTUGA in outdoor air, in its operation range.** The datasheet recommends
10 to 40 °C and 20 to 80 % RH, without condensation. In summer, you can put the ALPSTUGA
outside, in the shade and protected from rain. In winter, put fresh air into the room:

- Fully open the windows on opposite sides of the room for a through-draught. Put the
  ALPSTUGA near an open window, but not in the cold air flow.
- Go out of the room. One person near the unit is sufficient to increase the value.
- Wait 20 to 30 minutes until the value is stable. **CO2** must stop decreasing and stay
  constant for at least the last 5 minutes.
- Do not bring a cold unit from outside directly into a warm room. First, let the unit
  become warm in its box. This prevents condensation in the unit.

**3. Calibrate.**

1. Set **CO2 calibration reference** (1) to the outdoor value, for example 431 ppm.
2. Push **Calibrate CO2** (2) while the value is constant.
3. Make sure that **CO2 last result** shows `FRC ok` with the correction. This usually
   occurs in 15 s.

<img src="./images/ha-config-co2.png" width="320" alt="The Configuration card with CO2 calibration reference marked 1 and Calibrate CO2 marked 2">

The XIAO does not calibrate outside the recommended range of the datasheet:

- At 10 °C or lower: `FRC refused: temperature not above 10 °C`.
- At a humidity below 20 % or above 80 %: `FRC refused: humidity not 20 to 80 %`.

If the room air does not get to the outdoor value, the calibration is slightly too low.
Use a long, strong draught, not a short one. If the constant value is clearly above the
outdoor value with a full draught, wait longer. Do not calibrate too early.

The sensor stores the recalibration. The recalibration stays after a power loss. The XIAO
starts the recalibration at the next poll after you push the button. If the sensor started
less than 3 minutes before (power-up, reset or another CO₂ command), the XIAO waits until
3 minutes are complete, as the datasheet specifies. **CO2 last result** shows the remaining
time. For the best accuracy, operate the ALPSTUGA for at least 12 hours before the
calibration. The datasheet specifies the accuracy of the SEN63C after 12 hours of
operation.

After the calibration, keep **CO2 self-calibration** on. Put fresh air into the room
regularly. ASC then keeps the calibration correct. Set ASC to off only if the ALPSTUGA
never gets fresh air, for example in a room that always has persons in it. The sensor sets
ASC to on after each reset. If you set ASC to off, the XIAO sets it to off again after each
reset. **CO2 factory reset** erases the calibration history. The sensor then starts its
self-calibration again from zero.

### Fan cleaning

The fan pulls dust through the particle sensor. Over time, some dust stays in the sensor.
A fan cleaning operates the fan at full speed for 10 s to blow out the dust. The older
SEN5x sensors did this automatically one time each week. The SEN6x has no automatic
cleaning. Thus, the XIAO starts a cleaning after the number of operation days in
**Fan cleaning interval**. The default is 7 days. With 0, only the **Clean fan** button
starts a cleaning. **Hours since fan cleaning** shows the time since the last cleaning.
The XIAO keeps this count in flash memory, thus a restart does not reset it.

If the IKEA firmware cleans the fan (`0x5607`), the XIAO detects the command on the bus.
It then starts the count at zero again. Thus, the fan does not get two cleanings. The
[capture](i2c_start.txt) has no such command, but it is only 6 minutes long.

During the cleaning, the IKEA MCU does not get one poll. With the SEN63C, the CO₂ value is
unknown for one or two polls after the cleaning, as after each restart.

### Pressure compensation for CO₂

The CO₂ value changes with the air pressure. The sensor assumes sea level (1013 hPa) if you
do not set a different value. At an altitude of some hundred meters, the value is some
percent too low. Under `co2:` in the YAML, set one of these options. The names are the same
as in the ESPHome `sen6x` component.

- `altitude_compensation: 200m`: your altitude. The sensor must be idle for this setting.
  Thus, the XIAO stops the measurement for a short time, one time after each sensor reset.
- `ambient_pressure_compensation_source:` the id of a pressure sensor, for example a
  sensor from Home Assistant. The sensor accepts this setting during measurement, thus no
  stop is necessary. The value follows the weather. This option overrides the altitude.
- `ambient_pressure_compensation: 1000`: a fixed pressure in hPa.

The sensor erases all of these settings after a reset. The XIAO sets them again.

### Debugging

- Set `log_traffic: true` in the YAML. The log then shows each bus transaction, for
  example `Bus: D6 04 71` for a write and `Bus: D7 …` with 21 more bytes for a read. When
  all functions operate correctly, set it to `false` again.
- To see the values and the live log in a browser at `http://alpstuga-star.local`, add
  `web_server:` with `version: 3` to the YAML. The configuration does not include it, to
  save memory.
- [decode_sen6x.py](decode_sen6x.py) decodes a Saleae Logic 2 I²C export (TSV or CSV) into
  SEN6x commands. It also checks the CRCs:
  `python decode_sen6x.py i2c_start.txt`.
  [i2c_start.txt](i2c_start.txt) is a capture from the original firmware: one start-up and
  approximately 6 minutes of normal operation.

## Using a SEN66

The SEN66 can replace the SEN63C in the ALPSTUGA. It has the same dimensions and the same
connector. It measures CO₂ with a photoacoustic NDIR sensor. The SEN63C uses a
thermal-conductivity sensor. The SEN66 also measures VOC and NOx:

| | SEN63C (standard) | SEN66 |
|---|---|---|
| CO₂ accuracy | ±(100 ppm + 10 %) | ±(50 ppm + 2.5 %) up to 1000 ppm |
| CO₂ range | 380 to 32,000 ppm | 0 to 40,000 ppm |
| Accurate after | 12 h of operation and fresh air | a calibration, or 2 days with fresh air |
| VOC index, NOx index | no | yes |
| PM, humidity, temperature | yes | yes, the same |

In my test, the difference was large. At an open window, the SEN66 showed **444 ppm**.
This is near the outdoor value. The standard SEN63C showed **1240 ppm**, approximately
800 ppm too high. This is far outside the specification of the SEN63C. Other owners also
report 800 ppm and more outdoors. A part of the error can come from the warm-up: after more
than 3 hours off, the SEN63C needs up to one hour of measurement to get its accuracy. If
your unit stays far off after this time, a [forced recalibration](#calibrating-co₂)
corrects the offset. It does not correct the spread.

The IKEA firmware cannot read a SEN66. With the bridge (refer to the subsequent sections),
the XIAO answers for the SEN66. Thus, the display and Matter of the ALPSTUGA continue to
operate. Test results:

- Each IKEA poll gets the SEN66 values with valid checksums.
- The display and Matter show these values.
- Outdoors, the SEN66 showed correct outdoor values without a calibration.
- The fan cleaning and the VOC backup after a power cycle also operate correctly.

<img src="./images/sen66-test-setup.jpg" width="480" alt="Test setup: a SEN66 module, label SEN66-SIN-T, plugged into the ALPSTUGA's sensor cable next to the opened front with the XIAO wired to the board and a Saleae logic analyzer clipped on, while the display shows a reading">

*Test of the bridge: the SEN66 on the sensor cable of the ALPSTUGA, the XIAO connected to
the board, a logic analyzer on the bus, and the IKEA display with the value from the
bridge.*

### Swapping the sensor

Open the case first. Refer to [Opening the case](#opening-the-case) (with a video). A soft
adhesive pad holds the SEN63C in the housing.

1. Carefully make the pad warm, for example with a hair dryer, until it releases. Then
   lift the SEN63C out. Do not make the sensor hotter than 70 °C. This is the absolute
   maximum storage temperature of the sensor.
2. Move the pad to the SEN66. Push it into the same position.
3. Connect the 6-wire cable to the SEN66. The SEN66 has the same connector.

<img src="./images/sensor-swap.jpg" width="720" alt="Two halves of the ALPSTUGA case and a sensor taken out of it: on the left a SEN63C lies in one half, label side up; in the middle the removed sensor, its front still covered in the white adhesive; on the right the case half it was glued to, with the air holes and glue residue">

*Left: a SEN63C in one half of the case. Center: a removed sensor, with the soft adhesive
on its front. Right: the case half that held the sensor, behind the air holes.*

### Software for the SEN66

Flash [esphome/alpstuga-star-sen66.yaml](esphome/alpstuga-star-sen66.yaml) in place of
`alpstuga-star.yaml`: `esphome run alpstuga-star-sen66.yaml`. It is the same
configuration, with `sen66_bridge: true` and these entities:

| Entity | Function |
|---|---|
| VOC index | Volatile organic compounds, 1 to 500. 100 is the average of the last 24 h. |
| NOx index | Nitrogen oxides, 1 to 500. 1 is normal. |
| VOC learning | Shows if the XIAO has a backup of the VOC learning state, or restored it after a reset |
| Reset VOC learning (button) | Erases the backup. Refer to the subsequent section. |
| Sensor model | `SEN66 (bridged)` when the bridge reads the SEN66 |

The temperature offset, the CO₂ commands, the fan cleaning and the pressure compensation
operate the same as with the SEN63C. Do a check of the offset again with a reference
thermometer. The SEN66 can make the case warmer or cooler than the SEN63C.

### VOC learning and tuning

You cannot calibrate the VOC index against a reference, as with CO₂. The VOC index is
relative. The sensor learns the normal value for the room (default learning time 12 h) and
shows 100 for this value. It shows a higher value when the air is worse than usual. The
IKEA firmware resets the sensor at each power-up. A reset erases the learning state.

Thus, the XIAO reads the learning state every 10 minutes (`0x6181`, possible during
measurement). It saves the state in flash memory every hour and before an update. After a
sensor reset, from the IKEA MCU or from a power cycle, the XIAO writes the state back
before the next measurement start. The VOC index then continues from its last state. To
set this function to off, set `algorithm_state_backup: false` under `voc_index:`.

If you move the ALPSTUGA to a different room, or after a power loss of some days:

1. Push **Reset VOC learning**.
2. Disconnect the ALPSTUGA from power for a short time.

The sensor then starts to learn again from zero.

The VOC and NOx algorithms accept the same `algorithm_tuning:` options as the ESPHome
`sen6x` component (index offset, learning times, gating, gain). Refer to the example in the
comments of [alpstuga-star-sen66.yaml](esphome/alpstuga-star-sen66.yaml) and to the
Sensirion application notes for the VOC index and the NOx index. The sensor erases these
options at each reset, thus the XIAO sets them again. The XIAO keeps the learned VOC state
during this change.

### Why IKEA's firmware needs a bridge

In the [capture](i2c_start.txt), the IKEA firmware sends only four commands. Only one of
these commands is specific to the SEN63C:

| Command | Function | On a SEN66 |
|---|---|---|
| `0xD304` | Device reset, at start-up | The same |
| `0x0021` | Start continuous measurement, at start-up | The same |
| `0x60B2` | Temperature offset, slots 0 and 1 | The same |
| **`0x0471`** | **Read measured values, approximately every 10 s** | **Not available**: the SEN66 uses `0x0300` |

The IKEA firmware does not identify the installed sensor (Get Product Name, `0xD014`).
Thus, on a SEN66, it resets, starts and configures the sensor correctly, but it gets no
values.

The two read replies are also different:

| Word | SEN63C `0x0471` (7 words) | SEN66 `0x0300` (9 words) |
|---|---|---|
| 1 to 4 | PM1.0, PM2.5, PM4.0, PM10 (uint16, ÷10) | The same |
| 5 | Humidity (int16, ÷100) | The same |
| 6 | Temperature (int16, ÷200) | The same |
| 7 | **CO₂ (int16, unknown = `0x7FFF`)** | VOC index (int16, ÷10) |
| 8 | | NOx index (int16, ÷10) |
| 9 | | **CO₂ (uint16, unknown = `0xFFFF`)** |

Thus, the XIAO cannot simply send `0x0300` for IKEA. IKEA reads 7 words and gets the VOC
index in the position of the CO₂ value. Also, on the shared open-drain bus, the XIAO
cannot change the IKEA command. It can only pull bits low.

But the SEN66 acknowledges the unknown read from IKEA and then sends only ones
(`D7 FF FF … FF`). Thus, the SEN66 never pulls SDA low. On the wired-AND bus, the XIAO can
pull SDA low for its own 0 bits, and IKEA reads the answer from the XIAO. This is the
bridge:

1. Approximately 7 s after each IKEA poll, the XIAO reads the SEN66 with `0x0300`.
2. It keeps the values in the SEN63C format: the first 6 words without change, then CO₂
   as int16 (`0xFFFF` becomes `0x7FFF`).
3. When IKEA sends `0x0471` and reads, the XIAO pulls SDA low for each 0 bit of this
   answer. It changes SDA only when SCL is low, thus it never makes a START or a STOP. It
   releases SDA for each ACK clock.

The XIAO does not send values that are older than 30 s. IKEA then gets only ones from the
SEN66, as without the bridge.

## The debug header

Adjacent to the MG24 chip, the main board has a row of pads with the labels GND, VCC,
SWDIO and SWCLK, and a separate RST pad. These are the Serial Wire Debug (SWD) pins of the
chip. They are for programming and debugging the chip. They are not related to the
sensor: during a measurement on an operating ALPSTUGA, SWDIO and SWCLK had no traffic. The
I²C bus of the sensor is on the cable to the sensor. Refer to [Wiring](#wiring).

<img src="./images/mg24-debug-header.jpg" width="480" alt="The ALPSTUGA main board close up: the MG24 chip with a 39 MHz crystal, and to its left a row of round pads labelled GND, VCC, SWDIO and SWCLK, with a RST pad next to the crystal">

## Full control with ESP32

I damaged the MCU (MG24) of my first ALPSTUGA. The display was still good, thus I
connected a [Seeed XIAO ESP32-S3](https://www.seeedstudio.com/XIAO-ESP32S3-p-5627.html) to
the main board. The XIAO ESP32-S3 controls the display, the status LED and the top button
directly. It also reads the SEN63C. The display shows the time, the values of the SEN63C or
a game.

This modification is different from the modification above. It replaces the IKEA firmware
completely, and Matter does not operate. Do this modification only on a unit with a
defective MCU.

[![Video: Rock Dodge on the ALPSTUGA display](https://img.youtube.com/vi/5HMRz7VVfkw/hqdefault.jpg)](https://youtu.be/5HMRz7VVfkw)

### Parts on the main board

| Part | Function | Status |
|---|---|---|
| Display | Shows four digits and icons. A VINKA VK16D32 (U3) controls the display through I²C, address `0x42`. | Connected |
| Enable lines A to E | Five transistor stages. They supply power to the display LEDs. Before, the MG24 controlled them. | Connected |
| Status LED (LED_RGB) | A red, green and blue LED. Each color has its own resistor. | Connected |
| Top button (K5) | A push button. | Connected |
| SEN63C | The air quality sensor. It is on the same I²C bus as the display, address `0x6B`. | Connected |
| Bottom buttons (K1 to K4) | Four push buttons. | Not connected |
| LED_Pair | The LED below the status LED. The VK16D32 does not control it. | Not connected |
| Light sensor | Possibly the part below the black foam, at the top center of the LED board. | Not found on the main board |
| LED_PMA | The blue LED adjacent to the PM2.5 label. The VK16D32 controls it. | Defective on my unit. Refer to [Brightness](#brightness). |

### ESP32 wiring

![Wiring diagram: the XIAO ESP32-S3, seen from below, with a wire to each point on the ALPSTUGA main board, to the USB-C input of the ALPSTUGA and to the SEN63C](images/esp32-s3-wiring.jpg)

The board points in detail:

<img src="./images/esp32-display-wiring.jpg" width="720" alt="The ALPSTUGA main board with the MG24 removed: markers for the five enable lines A to E and their transistors, the I2C pads R14 and R15 and the pins 11 and 12 of the VK16D32 (U3), the status LED resistors R3, R4 and R5, R23 for LED_Pair, the buttons K1 to K5, and a legend with the XIAO ESP32-S3 pins">

All connection points are on the MG24 side of the resistors.

| Signal | Connection point | XIAO ESP32-S3 pin |
|---|---|---|
| +5 V | +5 V solder point of the USB-C input of the ALPSTUGA | 5V |
| SEN63C VDD | SEN63C cable, wire 1 (red) | 3V3 |
| SDA | R14, or U3 pin 11, and SEN63C cable wire 3 | D4 (GPIO5) |
| SCL | R15, or U3 pin 12, and SEN63C cable wire 4 | D3 (GPIO4) |
| Enable lines A, B, C, E | R19 (A, Q9), R26 (B, Q10), R16 (C, Q1 to Q3), R28 (E, Q4) | D5 (GPIO6), PWM |
| Enable line D | R20, R21 or R22 (Q5 to Q8), MG24 side | D1 (GPIO2), PWM |
| Status LED, red | Left pad of R4 (820 Ω) | D8 (GPIO7) |
| Status LED, green | Left pad of R3 (510 Ω) | D9 (GPIO8) |
| Status LED, blue | Left pad of R5 (390 Ω) | D10 (GPIO9) |
| Top button (K5) | Right pad of C22 | D2 (GPIO3) |
| GND | GND of the USB-C input, and SEN63C cable wire 2 | GND |

> [!CAUTION]
> Supply power only through the USB-C port of the XIAO ESP32-S3. Do not connect a cable to
> the USB-C port of the ALPSTUGA at the same time. The 5V pin of the XIAO connects to the
> same +5 V line.
>
> Do not connect the enable lines to 3.3 V when the XIAO ESP32-S3 controls them. This can
> cause damage to the GPIO pins.
>
> Do not connect SDA or SCL to 5 V. The XIAO ESP32-S3 is not 5 V tolerant. Make sure that
> the idle voltage on SDA and SCL is 3.6 V or less.

- **I²C:** On my unit, the R14 pad did not operate. Thus, I connected SDA directly to U3
  pin 11. Possibly, my unit has damage near R14.
- **Enable lines:** Each segment needs all five enable lines. Set all five enable lines to
  on.
- **Enable line D:** Enable line D supplies digit 4. Digit 4 has three LEDs in each
  segment, thus it is brighter than digits 1 to 3. Enable line D has a separate PWM output.
  At approximately 50 % of the duty cycle of the other lines, digit 4 has the same
  brightness as digits 1 to 3.
- **Status LED:** The status LED is active high. A high level on a pin turns on that color.

The bottom buttons and LED_Pair are not connected. The XIAO ESP32-S3 has no more free
pins. Only D6 and D7 (the serial pins) are free.

<img src="./images/esp32-buttons-wiring.jpg" width="720" alt="Close-up of the four bottom buttons K1 to K4 with a marker on the signal pad of each button: the left pad of C18, C19 and C20, and the right pad of C21">

| Not connected | Connection point |
|---|---|
| Bottom buttons K1, K2, K3 | Left pad of C18, C19, C20 |
| Bottom button K4 | Right pad of C21 |
| LED_Pair | Bottom pad of R23 (390 Ω), active high |

### Brightness

- **LED current:** Register `0x10` of the VK16D32 sets the LED current. It has eight
  levels, from 4.37 mA to 35 mA. The configuration uses level 4 (21.9 mA).
- **PWM frequency:** The PWM on the enable lines sets the brightness. The frequency is
  25 kHz. At 10 kHz and 20 kHz, the display flickers, because the PWM interferes with the
  multiplexing of the VK16D32.
- **Duty cycle range:** Below 3.4 %, the LEDs stay off. Above 53.5 %, the brightness does
  not increase. The brightness slider uses only this range.

> [!CAUTION]
> Do not operate all LEDs at the default LED current (35 mA) with the enable lines at 3.3 V
> for a long time. On my unit, the blue PM2.5 LED (LED_PMA) became defective after a long
> test with all LEDs on.

### The VK16D32

Data from the [datasheet](https://www.szvinka.com/uploadfile/Datasheet/LED/VK16D32/VK16D32_V1.2-EN%20.pdf):

- I²C bus, maximum 400 kHz.
- Address `0x42` (`0x84` as an 8-bit address).
- At power-up, the chip is in shutdown mode. In shutdown mode, the chip ignores all
  writes. Thus, write the state register first.

| Register | Contents |
|---|---|
| `0x00` to `0x0B` | Display RAM: one byte for each GRID. Bits 0 to 7 are SEG1 to SEG8. |
| `0x10` | LED current, bits 0 to 2: level 0 to 7 is 4.37 mA to 35 mA (default 7). |
| `0x11` | Number of GRIDs minus 1 (default `0x0B`, 12 GRIDs). |
| `0x12` | Bit 0: normal mode (0 = shutdown). Bit 1: display on. |

The ALPSTUGA uses the display RAM as follows:

| Byte | Bits |
|---|---|
| `0x00`, `0x01`, `0x02` | Digits 1 to 3: bits 0 to 6 are segments A to G. Bit 7 is the droplet, the decimal point and the thermometer. |
| `0x03`, `0x04`, `0x05` | Digit 4: one byte for each LED layer. Bits 0 to 6 are segments A to G. |
| `0x06` | CO₂ label: bits 0, 5 and 6. |
| `0x07` | Colon: bits 0 and 1. Bits 2 to 7: the six center dots of digit 4. |
| `0x08` | PM2.5 label: bits 0 and 2 to 5. |
| `0x0B` | AM: bits 0 and 1. PM: bits 2 and 3 (bit 3 is LED_PMA). |

Digit 4 is a grid of 5 × 9 dots. Each segment has three dots, one for each layer. Six more
dots are in the center area. With these dots, digit 4 shows a percent sign and a small
degree sign.

### Software for the ESP32

The configuration is [`esphome/alpstuga-display.yaml`](esphome/alpstuga-display.yaml). It
uses the `vk16d32` component in [`esphome/components/vk16d32/`](esphome/components/vk16d32/).

To install the firmware:

1. Put your `secrets.yaml` in the `esphome` folder.
2. Connect the XIAO ESP32-S3 to your computer with a USB cable.
3. In the `esphome` folder, run this command:

   ```sh
   esphome run alpstuga-display.yaml
   ```

The Home Assistant entities:

| Entity | Function |
|---|---|
| **Display** (light) | Turns the display on and off. Sets the brightness. |
| **Status LED** (RGB light) | Controls the status LED. |
| **Display mode** | Selects the data on the display: Time, Temperature, Humidity, PM2.5, CO2 or Rock Dodge. |
| **Clock format** | Selects 24 h, or 12 h with the AM and PM marks. |
| **Display text** | Shows this text in place of the display mode. When the text is empty, the display shows the display mode. |
| **Top button** | The top button (K5). A short push selects the next display mode. |
| Temperature, Humidity, CO2, PM1.0, PM2.5, PM4.0, PM10 | The values of the SEN63C. |
| **Fan Cleaning** | Cleans the fan of the SEN63C for 10 s. |
| **Fan cleaning interval** | The firmware cleans the fan automatically after this number of days (1 to 30). The default is 7. |
| **Last fan cleaning**, **Next fan cleaning** | The times of the last and the next fan cleaning. |
| **Game left**, **Game right** | Move the ship in Rock Dodge. |
| **Digit 4 brightness** | Sets the duty cycle of enable line D, as a percentage of the other enable lines. The default is 50 %. |
| **Digit 4 test**, **Light all** | Tools to find and compare LEDs. Light all goes off after 5 minutes. |

The display modes show the values of the SEN63C. The configuration uses the ESPHome
`sen6x` component. It reads the sensor every 10 s. After start-up, the first values come
after approximately 60 s.

**Rock Dodge** is a small game. The ship is the bottom segment of a digit. Rocks fall from
the top segment, through the middle segment, to the bottom segment. Move the ship to the
left or to the right to avoid the rocks. You get points for each rock that passes. The game
speed increases with the score.

To use the component in your own configuration, write a lambda:

```yaml
vk16d32:
  id: front
  brightness: 4          # LED current level, 0 to 7
  lambda: |-
    it.printf("%4.0f", id(co2).state);
    it.set_icon(vk16d32::ICON_CO2);
```

- `print`, `printf` and `strftime` show digits, most letters and these characters:
  `- _ = " ' [ ] ? /`.
- A `.` or a `:` after the second digit turns on the decimal point or the colon.
- On digit 4, `%` shows the percent sign. `°` or `*` shows the small degree sign.
- `set_icon` turns on an icon: `ICON_DROPLET`, `ICON_DOT`, `ICON_THERMOMETER`, `ICON_CO2`,
  `ICON_COLON`, `ICON_PM25`, `ICON_AM` or `ICON_PM`.
- `set_raw` and `set_bit` write directly to the bytes of the display RAM.

## Files

| Path | Contents |
|---|---|
| `esphome/alpstuga-star.yaml` | ESPHome config for the XIAO inside the ALPSTUGA |
| `esphome/alpstuga-star-sen66.yaml` | The same, with a SEN66 fitted instead of the SEN63C |
| `esphome/components/star_injector/` | The C++ component: bus listener, offset writer, CO₂ and sensor commands, SEN66 bridge |
| `esphome/alpstuga-display.yaml` | ESPHome config for an ESP32-S3 driving the display on a unit without its MCU |
| `esphome/components/vk16d32/` | The C++ component for the VK16D32 display driver |
| `esphome/rock_dodge.h` | The Rock Dodge game for the display |
| `esphome/vk16d32-probe.yaml`, `esphome/vk_probe.h` | The probe used to map the display's registers |
| `esphome/secrets.example.yaml` | Template for `secrets.yaml` |
| `decode_sen6x.py`, `i2c_start.txt` | Capture decoder and the original capture |
| `images/` | Photos and the logo |
| `site/` | The documentation site, [tuct.github.io/alpstuga-esphome](https://tuct.github.io/alpstuga-esphome/). Its build uses this README. |

## More projects

My other projects with ESPHome and Home Assistant:

- [tuct/levoit](https://github.com/tuct/levoit): local ESPHome firmware for Levoit air purifiers and humidifiers
- [tuct/levoit-esphome-ha](https://github.com/tuct/levoit-esphome-ha): adds Levoit devices step by step and keeps their firmware up to date
- [tuct/room-climate-ha](https://github.com/tuct/room-climate-ha): shows the climate and air quality of a room, with its purifiers, humidifiers and thermostat
- [tuct/group-manager-ha](https://github.com/tuct/group-manager-ha): shows what controls your lights, and puts Zigbee, Matter and Wi-Fi lights in one group

## Disclaimer

If you open the ALPSTUGA, its warranty is void. You do this modification at your own risk.
This project is not affiliated with IKEA or Sensirion.

## License

[MIT](LICENSE)

<sub>[↑ Back to top](#readme-top)</sub>
