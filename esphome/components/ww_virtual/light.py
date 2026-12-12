import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import light
from esphome.const import CONF_OUTPUT_ID

AUTO_LOAD = ["socket"]
DEPENDENCIES = ["network"]

ww_ns = cg.esphome_ns.namespace("ww_virtual")
VirtualOutput = ww_ns.class_("VirtualOutput", light.AddressableLight)
CONFIG_SCHEMA = light.ADDRESSABLE_LIGHT_SCHEMA.extend(
    {cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(VirtualOutput)}
)


async def to_code(config):
    output = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await cg.register_component(output, config)
    await light.register_light(output, config)
