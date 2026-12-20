# Action Wall Washer

[Русская документация](README.ru.md) · [Changelog](CHANGELOG.md)

ESPHome firmware for the **Action / LSC Wall Washer** (article **3225769**, BK7238). Use the lamp on its own with the touch button, control it from Home Assistant or a browser, or let HyperHDR or Hyperion.NG match the light on the wall to the picture on your screen.

The lamp has three RGB zones. They share one color in light mode. Effects and UDP RAW can give each zone a different color.

## Preparing the firmware

Use **ESPHome 2026.11.1 or later** on your computer or ESPHome Device Builder in Home Assistant. The [installation guide](https://esphome.io/install/) and [getting started guide](https://esphome.io/install/getting-started/) cover both options.

Download the [project archive](https://github.com/vevsvevs/action-wall-washer/archive/refs/heads/main.zip). Place [wall_washer.yaml](wall_washer.yaml) in your ESPHome configuration directory and keep [components/wall_washer](components/wall_washer) alongside it at the same relative path. Copy [secrets.yaml.example](secrets.yaml.example) to `secrets.yaml` or add the missing entries to your existing file. Fill in the Wi-Fi credentials, fallback access point password and API encryption key.

### First installation

If the lamp still runs the factory firmware, check the model, chip and firmware version before choosing an installation method. This configuration uses the **BK7238** with the `generic-bk7238-tuya` board profile.

For wireless installation through Home Assistant, see the [UnTuyaOS3 app](https://github.com/seb5594/Home-Assistant-UnTuyaOS3-App) and [WiFi App Helper](https://github.com/seb5594/Home-Assistant-WiFi-Helper-App). On Ubuntu or another Linux system, follow the [UnTuyaOS3 guide](https://github.com/tuya-cloudcutter/UnTuyaOS3), which also covers [Docker](https://github.com/tuya-cloudcutter/UnTuyaOS3#docker). Check support for your factory firmware and Wi-Fi adapter first. Wireless installation may vary between production runs.

In Device Builder, choose **Install → Manual download**. Use the image format specified by the installation tool for your chip. Keep a backup of the original firmware if you can.

### Updating and connecting

If ESPHome is already installed, replace the YAML and the entire `components/wall_washer` folder together. Keep your device name, secrets and any changes to the touch pin or UDP port. In Device Builder, choose **Install → Wirelessly**.

Add the lamp to Home Assistant through the ESPHome integration or open its IP address in a browser. Each lamp appends part of its MAC address to its name, so you can use the same configuration for several lamps. The API is encrypted. The web interface and OTA updates have no password by default, so use a trusted network.

The `friendly_name` setting at the top of the YAML defaults to **Wall Washer**. ESPHome appends the last six characters of the MAC address to the display name. For a pair of lamps you can use **Wall Washer Left** and **Wall Washer Right** while keeping the network names unchanged.

## Using the lamp

Tap once to turn the lamp on. While it is on, tap to cycle through warm, neutral and cool white. Choosing a shade also exits the current effect. Double-tap to turn the lamp off.

Hold to change brightness and release when it looks right. The next hold changes brightness in the opposite direction. In light mode the lower limit matches 1% in Home Assistant. While a UDP stream is active, the button adjusts **Ambilight brightness** instead, down to 5%.

In Home Assistant or the web interface, use **Light** to pick an RGB color or a built-in effect. **Light mode dithering** is on by default. It alternates adjacent brightness levels with a phase offset between zones to soften small steps in dim colors. Turn it off if you prefer a steady output at the nearest whole level.

## Setting up Ambilight

Turn on **Light** and select **Ambilight**. In the sender, choose **UDP RAW**, enter the lamp’s IP address and use port **5568**, **3 zones** and **RGB** order. If you have two lamps, set up a separate output for each IP address.

For a uniform wash of color, assign the same screen area to all three zones. For a gradient, give them adjacent areas. Either way, send all three RGB triplets in each packet, **9 bytes** in total. Start at 30 or 60 FPS.

The lamp switches to the stream after two valid packets arrive within 400 ms. After a second without valid packets, it fades back to the saved light color. A black frame still counts as a frame. Stop the sender to return to standby, or turn off the effect to stay in light mode. Incoming packets never turn on a lamp that is off.

## Tuning the picture

Adjust **Ambilight brightness** independently of the light's normal brightness. If movement looks uneven, try increasing **Ambilight smoothing** from its default of 45 ms. Reduce it if the light lags behind the picture. Zero turns smoothing off.

**Ambilight interpolation** fills in the steps between incoming frames. **Ambilight dithering** helps with subtle shades in the stream and in local effects. Both are on by default. The lamp calculates the output rate from the number of zones. With three zones the target is 800 Hz, independent of the sender’s frame rate.

**Ambilight cut detection** sets how large a color change must be to trigger a faster response. It works even when all zones show the same color. **Ambilight cut boost** shortens smoothing and interpolation for that change. Both settings range from 0 to 10 and default to 5 and 8 respectively. Set detection to zero to disable it. Reduce boost if sudden changes look too abrupt.

The **Color** controls apply only to UDP. Start with black and white levels, adjust RGB balance on a neutral image, then fine-tune gamma and saturation. **Gamma B** multiplies the common gamma for blue. Avoid applying the same corrections or smoothing twice on the sender and the lamp.

## Diagnostics

**Physical button** under **Sensors** shows the last gesture (`Single`, `Double` or `Long`). It reads `None` until the first gesture after boot.

If **Ambilight source** stays at `Light (Ambilight standby)`, check the destination IP, port and packet length. Enable **Input FPS** in Home Assistant to check the incoming frame rate. **Restart** reboots the lamp. **Reset (incl. Wi-Fi)** clears saved preferences, including Wi-Fi settings entered on the device. Credentials compiled into the firmware remain. Input FPS and reset are disabled by default in Home Assistant.

## Credits and license

The output timing, dithering and color processing draw on [Action HDMI Syncbox](https://github.com/vevsvevs/action-hdmi-syncbox). Thanks to [matiserv](https://github.com/matiserv) for the [original BK7238 component](https://github.com/matiserv/action-hdmi-sync-box/tree/main/esphome/components/syncbox).

[MIT License](LICENSE). ESPHome and LibreTiny retain their respective licenses.
