# Action Wall Washer

[Русская документация](README.ru.md) · [Changelog](CHANGELOG.md)

ESPHome firmware for the **Action / LSC Wall Washer** (article **3225769**, BK7238). Use the lamp on its own with the touch button, control it from Home Assistant or a browser, or let HyperHDR or Hyperion.NG match the light on the wall to the picture on your screen.

The lamp has three RGB zones. They share one color in light mode. Effects and UDP RAW can give each zone a different color.

## Preparing the firmware

Use **ESPHome 2026.11.1 or later** on your computer or ESPHome Device Builder in Home Assistant. The [installation guide](https://esphome.io/install/) and [getting started guide](https://esphome.io/install/getting-started/) cover both options.

Download the [project archive](https://github.com/vevsvevs/action-wall-washer/archive/refs/heads/main.zip). Place [wall_washer.yaml](wall_washer.yaml) in your ESPHome configuration directory and keep [components/wall_washer](components/wall_washer) alongside it at the same relative path. Copy [secrets.yaml.example](secrets.yaml.example) to `secrets.yaml` or add the missing entries to your existing file. Fill in the Wi-Fi credentials, API encryption key and separate passwords for the fallback access point and web interface. Replace both `null` entries with different quoted passwords. Keep `secrets.yaml` private.

### First installation

If the lamp still runs the factory firmware, check the model, chip and firmware version before choosing an installation method. This configuration uses the **BK7238** with the `generic-bk7238-tuya` board profile.

For wireless installation through Home Assistant, see the [UnTuyaOS3 app](https://github.com/seb5594/Home-Assistant-UnTuyaOS3-App) and [WiFi App Helper](https://github.com/seb5594/Home-Assistant-WiFi-Helper-App). On Ubuntu or another Linux system, follow the [UnTuyaOS3 guide](https://github.com/tuya-cloudcutter/UnTuyaOS3), which also covers [Docker](https://github.com/tuya-cloudcutter/UnTuyaOS3#docker). Check support for your factory firmware and Wi-Fi adapter first. Wireless installation may vary between production runs.

In Device Builder, choose **Install → Manual download**. Use the image format specified by the installation tool for your chip. Keep a backup of the original firmware if you can.

### Updating and connecting

**Upgrading from 1.0.0** requires one new entry in `secrets.yaml`. Set `ww_web_password` to a unique random password and keep your existing `ww_api_key`. Replace the YAML and the entire `components/wall_washer` folder together. Keep the device name and any changes to the UDP port or touch pin. The default touch pin is P6. SPI uses P14–P17.

In Device Builder choose **Install → Wirelessly**. Native OTA now requires encryption with the API key. The stock 1.0.0 configuration already offers encrypted uploads. For an older or customized build without encrypted OTA, follow the [ESPHome migration steps](https://esphome.io/components/ota/esphome/#enabling-encryption-on-an-existing-device) before updating.

Add the lamp through Home Assistant’s ESPHome integration or open its IP address and sign in as `admin` with `ww_web_password`. The web interface uses HTTP Digest. Use a trusted network because HTTP traffic is unencrypted. Browser uploads are limited to recovery through the fallback access point.

The `friendly_name` setting at the top of the YAML defaults to **Wall Washer**. ESPHome appends the last six characters of the MAC address to the display name. For a pair of lamps you can use **Wall Washer Left** and **Wall Washer Right** while keeping the network names unchanged.

## Using the lamp

Tap once to turn the lamp on. While it is on, tap to cycle through warm, neutral and cool white. Choosing a shade also exits the current effect. Double-tap to turn the lamp off.

Hold to change brightness and release when it looks right. The next hold reverses direction. At either limit a hold always moves away from that limit. In light mode the lower limit matches 1% in Home Assistant. While a UDP stream is active, the button adjusts **Ambilight brightness** instead, down to 5%, saving the result to the nearest percent.

In Home Assistant or the web interface, use **Light** to pick an RGB color or a built-in effect. **Light mode dithering** is on by default. It alternates adjacent brightness levels with a phase offset between zones to soften small steps in dim colors. Turn it off if you prefer a steady output at the nearest whole level.

## Setting up Ambilight

Turn on **Light** and select **Ambilight**. In the sender, choose **UDP RAW**, enter the lamp’s IP address and use port **5568**, **3 zones** and **RGB** order. If you have two lamps, set up a separate output for each IP address.

For a uniform wash of color, assign the same screen area to all three zones. For a gradient, give them adjacent areas. Either way, send all three RGB triplets in each packet, **9 bytes** in total. Start at 30 or 60 FPS.

The lamp listens only while it is on with **Ambilight** selected. By default `udp_from: "0.0.0.0"` accepts any sender. To limit input to one controller, enter its fixed IPv4 address in `udp_from` before building. UDP RAW has no authentication. Keep the port on a trusted LAN.

Two valid packets within 400 ms start the stream. If Wi-Fi briefly drops, the lamp keeps the last frame. After a second without valid packets (the default `udp_timeout_ms`), it fades back to the saved light color. A black frame still counts as a frame. Stop the sender to return to standby, or turn off the effect to stay in light mode. Incoming packets never turn on a lamp that is off.

## Tuning the picture

Adjust **Ambilight brightness** independently of the light's normal brightness. If movement looks uneven, try increasing **Ambilight smoothing** from its default of 45 ms. Reduce it if the light lags behind the picture. Zero turns smoothing off.

**Ambilight interpolation** fills in the steps between incoming frames. **Ambilight dithering** helps with subtle shades in the stream and in local effects. Both are on by default. The output clock targets 800 Hz, independent of the sender’s frame rate. It idles on steady manual colors that need no dithering.

**Ambilight cut detection** sets how large a color change must be to trigger a faster response. It works even when all zones show the same color. **Ambilight cut boost** shortens smoothing and interpolation for that change. Both settings range from 0 to 10 and default to 5 and 8 respectively. Set detection to zero to disable it. Reduce boost if sudden changes look too abrupt.

The **Color** controls apply only to UDP. Start with black and white levels, adjust RGB balance on a neutral image, then fine-tune gamma and saturation. **Gamma B** multiplies the common gamma for blue. Avoid applying the same corrections or smoothing twice on the sender and the lamp.

## Diagnostics

**Physical button** under **Sensors** shows the last gesture (`Single`, `Double` or `Long`). It reads `None` until the first gesture after boot.

If **Ambilight source** stays at `Light (Ambilight standby)`, check the destination IP, port, packet length and the sender’s IP if you set `udp_from`. Enable **Input FPS** in Home Assistant to check the incoming frame rate. **Restart** reboots the lamp. **Reset (incl. Wi-Fi)** clears saved preferences, including Wi-Fi settings entered on the device. Credentials compiled into the firmware remain. Input FPS and reset are disabled by default in Home Assistant.

The lamp resumes its last effect when turned on with unchanged settings. If a Home Assistant turn-on with `effect: None` resumes the previous effect, select `None` again after turning it on.

## Testing

Run `sh tests/run.sh` with a C++17 compiler for the host tests. With ESPHome and your secrets in place, run `esphome config wall_washer.yaml` and `esphome compile wall_washer.yaml` to validate and build without flashing.

## Credits and license

The output timing, dithering and color processing draw on [Action HDMI Syncbox](https://github.com/vevsvevs/action-hdmi-syncbox). Thanks to [matiserv](https://github.com/matiserv) for the [original BK7238 component](https://github.com/matiserv/action-hdmi-sync-box/tree/main/esphome/components/syncbox).

Thanks to [Vabian124](https://github.com/vevsvevs/action-wall-washer/pull/1) for reporting startup, DMA and Wi-Fi issues and suggesting a UDP sender filter.

[MIT License](LICENSE). ESPHome and LibreTiny retain their respective licenses.
