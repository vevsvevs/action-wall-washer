"""Action / LSC Wall Washer (3225769, BK7238)."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, number, socket, switch, text_sensor
from esphome.const import CONF_ID

CODEOWNERS = ["@vevsvevs"]
DEPENDENCIES = ["wifi"]
AUTO_LOAD = ["socket"]

wall_washer_ns = cg.esphome_ns.namespace("wall_washer")
WallWasher = wall_washer_ns.class_("WallWasher", cg.Component)
CONF_WALL_WASHER_ID = "wall_washer_id"

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WallWasher),
            cv.Optional("udp_port", default=5568): cv.port,
            cv.Optional("udp_from"): cv.ipv4address,
            cv.Optional("udp_timeout", default="1s"): cv.positive_time_period_milliseconds,
            cv.Optional("source_transition", default="250ms"): cv.positive_time_period_milliseconds,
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
    socket.consume_sockets(1, "wall_washer_udp", socket.SocketType.UDP),
)


async def to_code(config):
    hub = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(hub, config)
    cg.add(hub.set_udp(config["udp_port"], config["udp_timeout"], config["source_transition"]))
    if "udp_from" in config:
        cg.add(hub.set_udp_from(str(config["udp_from"])))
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
