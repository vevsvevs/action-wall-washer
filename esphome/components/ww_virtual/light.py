import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import light
from esphome.components.light.effects import register_addressable_effect
from esphome.components.light.types import AddressableRainbowLightEffect
from esphome.const import CONF_NAME, CONF_OUTPUT_ID, CONF_SPEED, CONF_WIDTH

AUTO_LOAD = ["socket"]
DEPENDENCIES = ["network"]

ww_ns = cg.esphome_ns.namespace("ww_virtual")
VirtualOutput = ww_ns.class_("VirtualOutput", light.AddressableLight)
RainbowEffect = ww_ns.class_("RainbowEffect", AddressableRainbowLightEffect)
CONFIG_SCHEMA = light.ADDRESSABLE_LIGHT_SCHEMA.extend(
    {cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(VirtualOutput)}
)


@register_addressable_effect(
    "ww_rainbow",
    RainbowEffect,
    "Rainbow",
    {
        cv.Required(CONF_OUTPUT_ID): cv.use_id(VirtualOutput),
        cv.Optional(CONF_SPEED, default=10): cv.uint32_t,
        cv.Optional(CONF_WIDTH, default=3): cv.int_range(min=1, max=65535),
    },
)
async def rainbow_to_code(config, effect_id):
    output = await cg.get_variable(config[CONF_OUTPUT_ID])
    return cg.new_Pvariable(
        effect_id, config[CONF_NAME], output, config[CONF_SPEED], config[CONF_WIDTH]
    )


async def to_code(config):
    output = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await cg.register_component(output, config)
    await light.register_light(output, config)
