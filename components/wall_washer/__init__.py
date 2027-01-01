"""Action / LSC Wall Washer (3225769, BK7238)."""

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components import binary_sensor, libretiny, number, socket, switch, text_sensor
from esphome.const import (
    CONF_BINARY_SENSOR,
    CONF_ID,
    CONF_LIGHT,
    CONF_NUMBER,
    CONF_PIN,
    CONF_PLATFORM,
)
from esphome.core import TimePeriod

CODEOWNERS = ["@vevsvevs"]
DEPENDENCIES = ["wifi"]
AUTO_LOAD = ["socket"]

wall_washer_ns = cg.esphome_ns.namespace("wall_washer")
WallWasher = wall_washer_ns.class_("WallWasher", cg.Component)
CONF_WALL_WASHER_ID = "wall_washer_id"

# Keep a half-cycle margin for elapsed-time checks sampled on separate clocks.
MAX_INTERVAL = 0x7FFFFFFF

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WallWasher),
            cv.Optional("udp_port", default=5568): cv.port,
            cv.Optional("udp_from", default="0.0.0.0"): cv.ipv4address,
            cv.Optional("udp_timeout", default="1s"): cv.All(
                cv.positive_time_period_milliseconds,
                cv.Range(
                    min=TimePeriod(milliseconds=1),
                    max=TimePeriod(milliseconds=MAX_INTERVAL),
                ),
            ),
            cv.Optional("source_transition", default="250ms"): cv.All(
                cv.positive_time_period_milliseconds,
                # The renderer measures this interval in uint32_t microseconds.
                cv.Range(max=TimePeriod(milliseconds=MAX_INTERVAL // 1000)),
            ),
            cv.Required("touch_button"): cv.use_id(binary_sensor.BinarySensor),
            cv.Required("gesture_sensor"): cv.use_id(text_sensor.TextSensor),
            cv.Required("light_dithering_switch"): cv.use_id(switch.Switch),
            cv.Required("ambilight"): cv.Schema(
                {
                    cv.Required("brightness"): cv.use_id(number.Number),
                    cv.Required("smoothing"): cv.use_id(number.Number),
                    cv.Required("interpolation_switch"): cv.use_id(switch.Switch),
                    cv.Required("dithering_switch"): cv.use_id(switch.Switch),
                }
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(["bk72xx"]),
    libretiny.only_on_family(supported=libretiny.const.FAMILY_BK7238),
    socket.consume_sockets(1, "wall_washer_udp", socket.SocketType.UDP),
)


def _validate_hardware(config):
    full = fv.full_config.get()
    lights = full.get(CONF_LIGHT, [])
    if sum(light[CONF_PLATFORM] == "wall_washer" for light in lights) != 1:
        raise cv.Invalid("Configure exactly one light with platform: wall_washer")
    if any(light[CONF_PLATFORM] == "beken_spi_led_strip" for light in lights):
        raise cv.Invalid("Wall Washer already uses the BK7238 SPI output on P16")
    # GFUNC_MODE_SPI_DMA switches the entire four-pin group to SPI.
    for sensor in full.get(CONF_BINARY_SENSOR, []):
        if (
            sensor[CONF_PLATFORM] == "gpio"
            and sensor[CONF_PIN][CONF_NUMBER] in range(14, 18)
        ):
            raise cv.Invalid("P14 through P17 are reserved for the Wall Washer SPI output")
    return config


FINAL_VALIDATE_SCHEMA = _validate_hardware


async def to_code(config):
    hub = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(hub, config)
    cg.add(
        hub.set_udp(
            config["udp_port"],
            config["udp_timeout"],
            config["source_transition"],
            int(config["udp_from"]),
        )
    )
    button = await cg.get_variable(config["touch_button"])
    gesture = await cg.get_variable(config["gesture_sensor"])
    cg.add(hub.set_touch(button, gesture))
    manual = await cg.get_variable(config["light_dithering_switch"])
    cg.add(hub.set_light_dithering(manual))
    video = config["ambilight"]
    brightness = await cg.get_variable(video["brightness"])
    smoothing = await cg.get_variable(video["smoothing"])
    interpolation = await cg.get_variable(video["interpolation_switch"])
    dithering = await cg.get_variable(video["dithering_switch"])
    cg.add(hub.set_ambilight(brightness, smoothing, interpolation, dithering))
