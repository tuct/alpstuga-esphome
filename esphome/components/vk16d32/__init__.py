"""VINKA VK16D32 LED driver as wired on the IKEA ALPSTUGA front display.

Datasheet: https://www.szvinka.com/uploadfile/Datasheet/LED/VK16D32/VK16D32_V1.2-EN%20.pdf
Plain I2C at 0x42 (0x84 write), register pointer, then data with auto-increment.
  0x00-0x0B  display RAM, one byte per GRID, bit0-7 = SEG1-8
  0x10       LED current, level 0-7 = 4.37-35 mA
  0x11       number of scanned GRIDs - 1
  0x12       bit0 normal mode (0 = shutdown, the power-up state), bit1 display on
The chip forgets everything when it loses power, so every update rewrites it all.
Which LED sits on which RAM bit on the ALPSTUGA is in vk16d32-probe.yaml.

The LEDs also need the former MG24 enable lines A-E high; that is done in YAML
with outputs, not here.
"""

import esphome.codegen as cg
from esphome.components import i2c
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_LAMBDA

DEPENDENCIES = ["i2c"]

CONF_BRIGHTNESS = "brightness"
CONF_GRIDS = "grids"

vk16d32_ns = cg.esphome_ns.namespace("vk16d32")
VK16D32 = vk16d32_ns.class_("VK16D32", cg.PollingComponent, i2c.I2CDevice)
VK16D32Ref = VK16D32.operator("ref")

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(VK16D32),
            cv.Optional(CONF_LAMBDA): cv.lambda_,
            # LED current level 0-7 (4.37 mA steps up to 35 mA). Default 4 (21.9 mA):
            # the chip's own default 7 is a lot for these small LEDs.
            cv.Optional(CONF_BRIGHTNESS, default=4): cv.int_range(min=0, max=7),
            cv.Optional(CONF_GRIDS, default=12): cv.int_range(min=1, max=12),
        }
    )
    .extend(cv.polling_component_schema("1s"))
    .extend(i2c.i2c_device_schema(0x42))
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await i2c.register_i2c_device(var, config)
    cg.add(var.set_brightness(config[CONF_BRIGHTNESS]))
    cg.add(var.set_grids(config[CONF_GRIDS]))
    if CONF_LAMBDA in config:
        lambda_ = await cg.process_lambda(
            config[CONF_LAMBDA], [(VK16D32Ref, "it")], return_type=cg.void
        )
        cg.add(var.set_writer(lambda_))
