import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import light
from esphome.components.light.effects import register_addressable_effect
from esphome.components.light.types import AddressableLightEffect
from esphome.const import CONF_NAME, CONF_OUTPUT_ID

from . import CONF_WALL_WASHER_ID, WallWasher, wall_washer_ns

DEPENDENCIES = ["wall_washer"]

WallWasherLight = wall_washer_ns.class_("WallWasherLight", light.AddressableLight)
RainbowEffect = wall_washer_ns.class_("RainbowEffect", AddressableLightEffect)
CONFIG_SCHEMA = light.ADDRESSABLE_LIGHT_SCHEMA.extend(
    {
        cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(WallWasherLight),
        cv.GenerateID(CONF_WALL_WASHER_ID): cv.use_id(WallWasher),
    }
)


@register_addressable_effect(
    "wall_washer_rainbow",
    RainbowEffect,
    "Rainbow",
    {cv.Required(CONF_OUTPUT_ID): cv.use_id(WallWasherLight)},
)
async def rainbow_to_code(config, effect_id):
    output = await cg.get_variable(config[CONF_OUTPUT_ID])
    return cg.new_Pvariable(effect_id, config[CONF_NAME], output)


async def to_code(config):
    output = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await cg.register_component(output, config)
    await light.register_light(output, config)
    hub = await cg.get_variable(config[CONF_WALL_WASHER_ID])
    cg.add(hub.set_light(output))
