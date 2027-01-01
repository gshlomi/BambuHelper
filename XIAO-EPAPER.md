# BambuHelper — XIAO 7.5-inch ePaper (experimental)

This is an additive hardware port of [Keralots/BambuHelper](https://github.com/Keralots/BambuHelper), based on upstream [v3.9.6](https://github.com/Keralots/BambuHelper/releases/tag/v3.9.6), commit `b37a68f9eb1bfa843251e1fdb739aa3a46327662`. The upstream MIT license and attribution are unchanged. The ePaper target links GxEPD2 1.6.4 (GPLv3), so distribute its linked firmware with the applicable GPLv3 notice and corresponding source; see [the driver license](licenses/GxEPD2-GPL-3.0.txt). The original TFT builds do not link GxEPD2.

**Target:** Seeed Studio XIAO 7.5-inch ePaper Panel, SKU 114993635, integrated XIAO ESP32-C3, 800×480 black/white UC8179 display. Not the color ePaper or reTerminal products. The driver uses the GxEPD2 GDEW075T7-compatible UC8179 implementation; the controller and wiring are documented, but the exact glass/LUT compatibility needs a real panel test.

## Web flasher (recommended for first installation)

Open [the dedicated XIAO ePaper installer](https://gshlomi.github.io/BambuHelper/) in desktop Chrome or Edge, connect the panel by USB-C, confirm the hardware and select **Connect & install**. This flashes the full ESP32-C3 image at offset 0x0, replacing the existing firmware and partition layout. Back up before installing. Only the specified monochrome panel is supported; the browser can identify the ESP32-C3 chip but cannot identify the exact ePaper display.

If the Improv Wi-Fi setup dialog is offered, configure Wi-Fi there. Otherwise wait for the setup hotspot and use the setup procedure below. Improv and the display still require physical tests. Use the separate OTA binary only on an already-installed XIAO ePaper system.

The GitHub Actions workflow builds the firmware, verifies the OTA slot and merged image, packages the flasher with the exact build's source and checksums, and publishes it from the `xiao-epaper` branch when GitHub Pages is configured to deploy from Actions. The upstream TFT flasher and its custom domain are not deployed.

## Build and flash

Install Python and PlatformIO Core (or use the PlatformIO VS Code extension).

```sh
git clone --branch xiao-epaper https://github.com/gshlomi/BambuHelper.git
cd BambuHelper
python -m pip install platformio==6.1.19
python -m platformio run -e xiao_epaper_75
```

The `xiao-epaper` branch already contains the port; no patch is required. If using the standalone patch instead, apply it to the upstream commit listed above.

Connect via USB-C with a **data** cable. Back up existing panel configuration/firmware before replacing it. The first USB flash installs BambuHelper's 4 MB dual-slot partition layout. If PlatformIO cannot detect the board, hold the XIAO BOOT button while connecting USB (Seeed's documented download mode), then select the correct serial port.

```sh
python -m platformio device list
python -m platformio run -e xiao_epaper_75 -t upload
python -m platformio device monitor -b 115200
```

Do not use an upstream TFT binary or BambuHelper's upstream web flasher for this panel. Automatic OTA is not enabled; manual OTA is only for the application binary built for this exact target, after the first USB flash has installed the correct partitions.

## Prebuilt firmware (optional)

If you received the validated firmware ZIP, extract it and use the **Full** image for the first USB flash. It includes the bootloader, partition table, boot application data and firmware at the ESP32-C3 offsets. **It replaces the factory firmware and settings in the flashed region.** Back up before flashing. The **OTA** image is only for an existing BambuHelper XIAO ePaper installation.

Example, using esptool 4.9.0 (replace COM5 with your serial port):

```sh
python -m pip install esptool==4.9.0
python -m esptool --chip esp32c3 --port COM5 write_flash 0x0 BambuHelper-xiao_epaper_75-Full.bin
```

Do not flash this image to another screen variant.

## Upgrading from the earlier XIAO build

For an existing XIAO installation with this partition layout, use the device portal to upload **BambuHelper-xiao_epaper_75-OTA.bin**. The dedicated dashboard clock and weather feature is removed in this version. The original last-refresh timestamp still uses the configured timezone. Firmware no longer reads or sends the previously entered weather coordinates. An OTA update leaves old settings in flash, including any previously saved coordinates.

## First setup

1. Connect the panel to USB power and boot. Wait for the Improv setup timeout (up to three minutes) if no Wi-Fi is stored.
2. Join the `BambuHelper-...` setup hotspot (password `bambu1234`), open the address displayed on the panel, and configure 2.4 GHz Wi-Fi.
3. Open the displayed LAN portal URL. For LAN MQTT enter the printer IP, serial number and LAN access code; for cloud use the original BambuHelper cloud configuration workflow. See the upstream README for details.
4. Enable portal security in WiFi & System after setup. As with upstream, setup AP is open to users who have joined it. The portal is intended for a trusted LAN, not direct internet exposure. An on-screen portal PIN is cleared by a forced full refresh when the portal no longer requests it; ePaper retains its last frame without power, and ghosting is possible.

## Hardware

| Signal | XIAO label | ESP32-C3 GPIO |
|---|---|---:|
| SCLK | D8 | 8 |
| MOSI | D10 | 10 |
| CS | D1 | 3 |
| DC | D3 | 5 |
| RST | D0 | 2 |
| BUSY (active low) | D2 | 4 |

No external wires needed for the integrated panel. The MISO input is unused. No configurable buzzer, button, external LED or backlight is enabled on this build. The existing C3 defaults (buzzer GPIO3 and button GPIO4) would conflict with the panel; sanitizers reject them even for imported settings. There is no unsupported battery-percentage guess.

## Dashboard behavior

- Fixed 800×480 landscape monochrome layout, 0° or 180° orientation.
- Live progress, remaining time, layers, nozzle/bed/chamber temperature, target temperatures, part fan, selected printer and current job.
- Up to eight tray slots at once, prioritizing the active bank for larger AMS configurations, and supporting an active external spool when space permits. Black highlight denotes active filament, not filament color.
- Connection, completion, pause, failure and HMS codes/text handled from existing telemetry. Unsupported/stale readings are hidden. The last-render time is shown once NTP is available.
- Paged drawing buffer: 3,200 bytes rather than 48,000 bytes for a full monochrome frame. No TFT sprites, animations, Pong clock, camera thumbnails, cards or split screen.
- Regular refresh: preparing 10 s; printing/AMS drying 30 s; idle 5 min; disconnected 10 min. A changed connection/state/selected slot, error or sign-in PIN is prioritized with a 4-second minimum gap.
- Differential whole-panel refresh is used between full refreshes. Full refresh after at most ten partial updates or 30 minutes when another update occurs, and on boot, settings changes, orientation changes and PIN transitions. Panel driving voltages are turned off after drawing.
- Wi-Fi/MQTT stay awake for responsiveness. This is not a deep-sleep mode; use USB power for initial testing. Battery life and dual-TLS headroom need measurement.

Printer rotation has a 30-second minimum interval. The web portal retains upstream LAN/cloud configuration, settings, security, diagnostics, power monitoring and printer rotation. Some TFT-specific controls are hidden; clock-related settings are retained for configuring the timezone, but an animated clock is not rendered. This port does not add printer control functionality.

## Validation and hardware checklist

Run the native refresh policy test:
```sh
g++ -std=c++11 -Wall -Wextra -Werror -Iinclude test/native_epaper/test_refresh.cpp -o /tmp/epaper-test
/tmp/epaper-test
```

Run the ESP32 target build with the command above and inspect RAM/flash output. On hardware:
- Verify splash, text orientation, black/white polarity, BUSY pin timing and no unexpected resets.
- Configure Wi-Fi, LAN MQTT and cloud MQTT separately; monitor free heap, particularly with two connected printers.
- Compare print progress, temps and layers against Bambu Studio; disconnect the printer/Wi-Fi and confirm the display reports unavailable.
- Verify print completion, paused/failed states, HMS codes, AP setup, and portal PIN expiry/clearing.
- Observe ghosting and tune the differential/full policy only after confirming the exact panel revision.
- Test overnight operation, battery discharge and temperature range. Do not assume Seeed's deep-sleep battery-life specification applies.

References:
- [Seeed Arduino cookbook](https://wiki.seeedstudio.com/xiao_075inch_epaper_panel_arduino/)
- [Seeed ESPHome cookbook (GPIO wiring)](https://wiki.seeedstudio.com/xiao_075inch_epaper_panel_esphome/)
- [GxEPD2](https://github.com/ZinggJM/GxEPD2)
