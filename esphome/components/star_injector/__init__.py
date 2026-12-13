"""Passive SEN63C sniffer plus STAR temperature offset injector for a bus owned by another MCU.

The bus is driven by bit-banging open-drain GPIOs, not by the i2c component:
that one runs a bus recovery at boot and does not wait for a free bus.
Measured values are decoded from the host's own reads: no extra bus traffic.
The commands that need idle mode (CO2 forced recalibration, automatic
self-calibration, CO2 factory reset, altitude, VOC/NOx tuning, fan cleaning)
run in the gap between two host polls. Option names follow ESPHome's sen6x.
"""

from esphome import pins
import esphome.codegen as cg
from esphome.components import binary_sensor, sensor, text_sensor
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_ALGORITHM_TUNING,
    CONF_ALTITUDE_COMPENSATION,
    CONF_AMBIENT_PRESSURE_COMPENSATION,
    CONF_AMBIENT_PRESSURE_COMPENSATION_SOURCE,
    CONF_GAIN_FACTOR,
    CONF_GATING_MAX_DURATION_MINUTES,
    CONF_INDEX_OFFSET,
    CONF_LEARNING_TIME_GAIN_HOURS,
    CONF_LEARNING_TIME_OFFSET_HOURS,
    CONF_STD_INITIAL,
    CONF_CO2,
    CONF_HUMIDITY,
    CONF_ID,
    CONF_PM_1_0,
    CONF_PM_2_5,
    CONF_PM_4_0,
    CONF_PM_10_0,
    CONF_TEMPERATURE,
    DEVICE_CLASS_CARBON_DIOXIDE,
    DEVICE_CLASS_HUMIDITY,
    DEVICE_CLASS_PM1,
    DEVICE_CLASS_PM10,
    DEVICE_CLASS_PM25,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    ICON_CHEMICAL_WEAPON,
    ICON_COUNTER,
    ICON_MOLECULE_CO2,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
    UNIT_CELSIUS,
    UNIT_MICROGRAMS_PER_CUBIC_METER,
    UNIT_PARTS_PER_MILLION,
    UNIT_PERCENT,
)

AUTO_LOAD = ["binary_sensor", "sensor", "text_sensor"]

CONF_SDA_PIN = "sda_pin"
CONF_SCL_PIN = "scl_pin"
CONF_OFFSET = "offset"
CONF_SLOPE = "slope"
CONF_TIME_CONSTANT = "time_constant"
CONF_SLOT = "slot"
CONF_INITIAL_DELAY = "initial_delay"
CONF_REWRITE_INTERVAL = "rewrite_interval"
CONF_IDLE_TIME = "idle_time"
CONF_HOST_RESETS = "host_resets"
CONF_FRAME_ERRORS = "frame_errors"
CONF_BUS_TRANSACTIONS = "bus_transactions"
CONF_LOG_TRAFFIC = "log_traffic"
CONF_WRITES = "writes"
CONF_WRITTEN_OFFSET = "written_offset"
CONF_WRITE_FAILURES = "write_failures"
CONF_LAST_RESULT = "last_result"
CONF_CO2_FRC_CORRECTION = "co2_frc_correction"
CONF_CO2_AUTOMATIC_SELF_CALIBRATION = "co2_automatic_self_calibration"
CONF_CO2_LAST_RESULT = "co2_last_result"
CONF_VOC_INDEX = "voc_index"
CONF_NOX_INDEX = "nox_index"
CONF_MODEL = "model"
CONF_SEN66_BRIDGE = "sen66_bridge"
CONF_ALGORITHM_STATE_BACKUP = "algorithm_state_backup"
CONF_VOC_LEARNING = "voc_learning"
CONF_FAN_CLEANING_INTERVAL = "fan_cleaning_interval"
CONF_FAN_CLEANING_HOURS = "fan_cleaning_hours"
HOST_OFFSET_SLOTS = {f"host_offset_slot_{i}": i for i in range(5)}

star_ns = cg.esphome_ns.namespace("star_injector")
StarInjector = star_ns.class_("StarInjector", cg.Component)


def _pm_schema(device_class):
    return sensor.sensor_schema(
        unit_of_measurement=UNIT_MICROGRAMS_PER_CUBIC_METER,
        icon=ICON_CHEMICAL_WEAPON,
        accuracy_decimals=1,
        device_class=device_class,
        state_class=STATE_CLASS_MEASUREMENT,
    )


def _counter_schema():
    return sensor.sensor_schema(
        icon=ICON_COUNTER,
        accuracy_decimals=0,
        state_class=STATE_CLASS_TOTAL_INCREASING,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    )


def _gas_index_schema(*, index_offset, gating_max_duration, std_initial, extra=None):
    """Like sen6x: optional algorithm tuning, defaults as in the sensor. std_initial for VOC only."""
    tuning = {
        cv.Optional(CONF_INDEX_OFFSET, default=index_offset): cv.int_range(1, 250),
        cv.Optional(CONF_LEARNING_TIME_OFFSET_HOURS, default=12): cv.int_range(1, 1000),
        cv.Optional(CONF_LEARNING_TIME_GAIN_HOURS, default=12): cv.int_range(1, 1000),
        cv.Optional(
            CONF_GATING_MAX_DURATION_MINUTES, default=gating_max_duration
        ): cv.int_range(0, 3000),
        cv.Optional(CONF_GAIN_FACTOR, default=230): cv.int_range(1, 1000),
    }
    if std_initial is not None:
        tuning[cv.Optional(CONF_STD_INITIAL, default=std_initial)] = cv.int_range(10, 5000)
    return sensor.sensor_schema(
        icon="mdi:radiator",
        accuracy_decimals=0,
        state_class=STATE_CLASS_MEASUREMENT,
    ).extend({cv.Optional(CONF_ALGORITHM_TUNING): cv.Schema(tuning), **(extra or {})})


SENSORS = {
    CONF_PM_1_0: _pm_schema(DEVICE_CLASS_PM1),
    CONF_PM_2_5: _pm_schema(DEVICE_CLASS_PM25),
    CONF_PM_4_0: _pm_schema(cv.UNDEFINED),
    CONF_PM_10_0: _pm_schema(DEVICE_CLASS_PM10),
    CONF_HUMIDITY: sensor.sensor_schema(
        unit_of_measurement=UNIT_PERCENT,
        accuracy_decimals=2,
        device_class=DEVICE_CLASS_HUMIDITY,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    CONF_TEMPERATURE: sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        accuracy_decimals=2,
        device_class=DEVICE_CLASS_TEMPERATURE,
        state_class=STATE_CLASS_MEASUREMENT,
    ),
    CONF_CO2: sensor.sensor_schema(
        unit_of_measurement=UNIT_PARTS_PER_MILLION,
        icon=ICON_MOLECULE_CO2,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_CARBON_DIOXIDE,
        state_class=STATE_CLASS_MEASUREMENT,
    ).extend(
        {
            # Pressure compensation of the CO2 reading. Altitude needs a stop of the
            # measurement; pressure doesn't and overrides the altitude
            cv.Optional(CONF_ALTITUDE_COMPENSATION): cv.All(
                cv.float_with_unit("altitude", "(m|m a.s.l.|MAMSL|MASL)", optional_unit=True),
                cv.int_range(min=0, max=3000),
            ),
            cv.Optional(CONF_AMBIENT_PRESSURE_COMPENSATION): cv.int_range(min=700, max=1200),
            cv.Optional(CONF_AMBIENT_PRESSURE_COMPENSATION_SOURCE): cv.use_id(sensor.Sensor),
        }
    ),
    # SEN66 only
    CONF_VOC_INDEX: _gas_index_schema(
        index_offset=100,
        gating_max_duration=180,
        std_initial=50,
        # Keep the VOC learning in flash and put it back after the host resets the sensor
        extra={cv.Optional(CONF_ALGORITHM_STATE_BACKUP, default=True): cv.boolean},
    ),
    CONF_NOX_INDEX: _gas_index_schema(index_offset=1, gating_max_duration=720, std_initial=None),
    **{
        key: sensor.sensor_schema(
            unit_of_measurement=UNIT_CELSIUS,
            icon="mdi:thermometer-minus",
            accuracy_decimals=3,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        )
        for key in HOST_OFFSET_SLOTS
    },
    CONF_HOST_RESETS: _counter_schema(),
    CONF_FRAME_ERRORS: _counter_schema(),
    CONF_BUS_TRANSACTIONS: _counter_schema(),
    CONF_WRITES: _counter_schema(),
    # The offset the sensor acknowledged in our slot
    CONF_WRITTEN_OFFSET: sensor.sensor_schema(
        unit_of_measurement=UNIT_CELSIUS,
        icon="mdi:thermometer-check",
        accuracy_decimals=2,
    ),
    CONF_WRITE_FAILURES: _counter_schema(),
    # Operating hours since the last fan cleaning, the XIAO's or IKEA's
    CONF_FAN_CLEANING_HOURS: sensor.sensor_schema(
        unit_of_measurement="h",
        icon="mdi:fan-clock",
        accuracy_decimals=0,
        state_class=STATE_CLASS_MEASUREMENT,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
    # Correction the sensor reported for the last forced recalibration
    CONF_CO2_FRC_CORRECTION: sensor.sensor_schema(
        unit_of_measurement=UNIT_PARTS_PER_MILLION,
        icon="mdi:molecule-co2",
        accuracy_decimals=0,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
}

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(StarInjector),
            cv.Required(CONF_SDA_PIN): pins.internal_gpio_output_pin_schema,
            cv.Required(CONF_SCL_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_ADDRESS, default=0x6B): cv.i2c_address,
            cv.Optional(CONF_OFFSET, default=0.0): cv.float_range(-163.0, 163.0),
            cv.Optional(CONF_SLOPE, default=0.0): cv.float_range(-3.2, 3.2),
            cv.Optional(CONF_TIME_CONSTANT, default="0s"): cv.All(
                cv.positive_time_period_seconds,
                cv.Range(max=cv.TimePeriod(seconds=65535)),
            ),
            cv.Optional(CONF_SLOT, default=2): cv.int_range(0, 4),
            # The MG24 resets the sensor about 5 s after power-on: write after that
            cv.Optional(
                CONF_INITIAL_DELAY, default="30s"
            ): cv.positive_time_period_milliseconds,
            # Safety net: host resets (0xD304) already trigger a write. 0s: never
            cv.Optional(
                CONF_REWRITE_INTERVAL, default="60min"
            ): cv.positive_time_period_milliseconds,
            # Quiet time after bus traffic before writing (> 22 ms poll gap)
            cv.Optional(
                CONF_IDLE_TIME, default="300ms"
            ): cv.positive_time_period_milliseconds,
            # Log every sniffed transaction in hex (debug level)
            cv.Optional(CONF_LOG_TRAFFIC, default=False): cv.boolean,
            # A SEN66 in place of the SEN63C: read it with 0x0300 and answer the
            # host's SEN63C reads (0x0471) on the bus
            cv.Optional(CONF_SEN66_BRIDGE, default=False): cv.boolean,
            # The SEN6x has no automatic fan cleaning (the SEN5x cleaned weekly):
            # the XIAO starts one after this many operating hours. 0s: never
            cv.Optional(CONF_FAN_CLEANING_INTERVAL, default="168h"): cv.All(
                cv.positive_time_period_seconds,
                cv.Any(
                    cv.Range(max=cv.TimePeriod(seconds=0)),
                    cv.Range(min=cv.TimePeriod(hours=1)),
                ),
            ),
            **{cv.Optional(key): schema for key, schema in SENSORS.items()},
            cv.Optional(CONF_LAST_RESULT): text_sensor.text_sensor_schema(
                icon="mdi:information-outline",
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            # ASC as read back from the sensor after each change
            cv.Optional(
                CONF_CO2_AUTOMATIC_SELF_CALIBRATION
            ): binary_sensor.binary_sensor_schema(
                icon="mdi:auto-fix",
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            # The sensor model the host reads: SEN63C or SEN66
            cv.Optional(CONF_MODEL): text_sensor.text_sensor_schema(
                icon="mdi:chip",
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_CO2_LAST_RESULT): text_sensor.text_sensor_schema(
                icon="mdi:molecule-co2",
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            # SEN66: whether the VOC learning is backed up / was restored
            cv.Optional(CONF_VOC_LEARNING): text_sensor.text_sensor_schema(
                icon="mdi:school-outline",
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_sda_pin(await cg.gpio_pin_expression(config[CONF_SDA_PIN])))
    cg.add(var.set_scl_pin(await cg.gpio_pin_expression(config[CONF_SCL_PIN])))
    cg.add(var.set_address(config[CONF_ADDRESS]))
    cg.add(var.set_offset(config[CONF_OFFSET]))
    cg.add(var.set_slope(config[CONF_SLOPE]))
    cg.add(var.set_time_constant(config[CONF_TIME_CONSTANT].total_seconds))
    cg.add(var.set_slot(config[CONF_SLOT]))
    cg.add(var.set_initial_delay(config[CONF_INITIAL_DELAY].total_milliseconds))
    cg.add(var.set_rewrite_interval(config[CONF_REWRITE_INTERVAL].total_milliseconds))
    cg.add(var.set_idle_time(config[CONF_IDLE_TIME].total_milliseconds))
    cg.add(var.set_log_traffic(config[CONF_LOG_TRAFFIC]))
    cg.add(var.set_sen66_bridge(config[CONF_SEN66_BRIDGE]))
    cg.add(
        var.set_fan_cleaning_interval_hours(
            int(config[CONF_FAN_CLEANING_INTERVAL].total_seconds // 3600)
        )
    )

    if voc := config.get(CONF_VOC_INDEX):
        cg.add(var.set_voc_state_backup(voc[CONF_ALGORITHM_STATE_BACKUP]))
    for key, setter, has_std in (
        (CONF_VOC_INDEX, var.set_voc_algorithm_tuning, True),
        (CONF_NOX_INDEX, var.set_nox_algorithm_tuning, False),
    ):
        if (tuning := config.get(key, {}).get(CONF_ALGORITHM_TUNING)) is not None:
            args = [
                tuning[CONF_INDEX_OFFSET],
                tuning[CONF_LEARNING_TIME_OFFSET_HOURS],
                tuning[CONF_LEARNING_TIME_GAIN_HOURS],
                tuning[CONF_GATING_MAX_DURATION_MINUTES],
            ]
            if has_std:
                args.append(tuning[CONF_STD_INITIAL])
            args.append(tuning[CONF_GAIN_FACTOR])
            cg.add(setter(*args))
    if co2 := config.get(CONF_CO2):
        if (altitude := co2.get(CONF_ALTITUDE_COMPENSATION)) is not None:
            cg.add(var.set_altitude_compensation(altitude))
        if (pressure := co2.get(CONF_AMBIENT_PRESSURE_COMPENSATION)) is not None:
            cg.add(var.set_ambient_pressure_compensation(pressure))
        if (source := co2.get(CONF_AMBIENT_PRESSURE_COMPENSATION_SOURCE)) is not None:
            cg.add(var.set_ambient_pressure_source_sensor(await cg.get_variable(source)))

    setters = {
        CONF_PM_1_0: var.set_pm_1_0_sensor,
        CONF_PM_2_5: var.set_pm_2_5_sensor,
        CONF_PM_4_0: var.set_pm_4_0_sensor,
        CONF_PM_10_0: var.set_pm_10_0_sensor,
        CONF_HUMIDITY: var.set_humidity_sensor,
        CONF_TEMPERATURE: var.set_temperature_sensor,
        CONF_CO2: var.set_co2_sensor,
        CONF_VOC_INDEX: var.set_voc_index_sensor,
        CONF_NOX_INDEX: var.set_nox_index_sensor,
        CONF_HOST_RESETS: var.set_host_resets_sensor,
        CONF_FRAME_ERRORS: var.set_frame_errors_sensor,
        CONF_BUS_TRANSACTIONS: var.set_bus_transactions_sensor,
        CONF_WRITES: var.set_writes_sensor,
        CONF_WRITTEN_OFFSET: var.set_written_offset_sensor,
        CONF_WRITE_FAILURES: var.set_write_failures_sensor,
        CONF_CO2_FRC_CORRECTION: var.set_co2_frc_correction_sensor,
        CONF_FAN_CLEANING_HOURS: var.set_fan_cleaning_hours_sensor,
    }
    for key, setter in setters.items():
        if key in config:
            cg.add(setter(await sensor.new_sensor(config[key])))
    if CONF_LAST_RESULT in config:
        cg.add(var.set_last_result_text_sensor(await text_sensor.new_text_sensor(config[CONF_LAST_RESULT])))
    if CONF_VOC_LEARNING in config:
        cg.add(var.set_voc_learning_text_sensor(await text_sensor.new_text_sensor(config[CONF_VOC_LEARNING])))
    if CONF_MODEL in config:
        cg.add(var.set_model_text_sensor(await text_sensor.new_text_sensor(config[CONF_MODEL])))
    if CONF_CO2_LAST_RESULT in config:
        cg.add(
            var.set_co2_last_result_text_sensor(
                await text_sensor.new_text_sensor(config[CONF_CO2_LAST_RESULT])
            )
        )
    if CONF_CO2_AUTOMATIC_SELF_CALIBRATION in config:
        cg.add(
            var.set_co2_asc_binary_sensor(
                await binary_sensor.new_binary_sensor(
                    config[CONF_CO2_AUTOMATIC_SELF_CALIBRATION]
                )
            )
        )
    for key, slot in HOST_OFFSET_SLOTS.items():
        if key in config:
            cg.add(var.set_host_offset_sensor(slot, await sensor.new_sensor(config[key])))
