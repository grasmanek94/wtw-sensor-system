# Connecting the HRU ECO 350 to the PoE coordinator

The editable drawing includes the pin-to-pin schematic and an orderable parts list on its second sheet. [Open the draw.io wiring diagram](docs/HRU-ECO-350-wiring.drawio)

Use the Waveshare board's Ethernet jack for the PoE switch. Run a second, short cable from the HRU's **COM/service** socket to a dedicated I²C interface on the coordinator header. The HRU socket carries an appliance supply voltage. Keep it physically separate from all Ethernet equipment. The upstream project documents this service connection for the HRU ECO 350 LR, LP, HR and HP. [HRU installation notes](https://github.com/arjenhiemstra/ithowifi/wiki/Non-CVE-units-support#how-to-install)

## Waveshare header

These assignments are for the ESP32-S3-ETH with its PoE expansion module (ESP32-S3-POE-ETH, SKU 28771). The W5500 uses GPIO9–14, the microSD socket uses GPIO4–7, and native USB uses GPIO19/20. The I²C pins below are available with the optional camera disconnected. [Waveshare board pinout](https://docs.waveshare.com/ESP32-S3-ETH) · [Board schematic](../datasheet/ESP32-S3-ETH-Schematic.pdf)

| Coordinator signal | GPIO or supply | Physical header pin |
| --- | --- | --- |
| HRU SDA | IO16 (GPIO16) | 32 (H1.9) |
| HRU SCL | IO15 (GPIO15) | 29 (H1.12) |
| Shared interface ground | GND | 28 |
| Converter LV supply | 3V3 | 36 |
| Converter HV supply | VBUS (5 V with PoE) | 40 (H1.1) |

## HRU service connector

Use a numbered 8P8C breakout and a short straight-through patch lead. The add-on manual suggests 25 cm. The table follows the contact numbers of J2 on the upstream **non-CVE** reference PCB. Verify continuity at the breakout with the lead disconnected before applying power. [Upstream J2 pads](https://github.com/arjenhiemstra/ithowifi_hardware/blob/895bef44dce70997e985deaf8b8cdaebc1d2c765/non-cve%20wifi%20module/ithowifi_4l.kicad_pcb#L1398-L1416) · [Add-on manual](https://www.nrgwatch.nl/en/pages/manual)

| COM contact | Function on the reference PCB | Connection on the HRU side of the interface |
| --- | --- | --- |
| 2 | SCL | HV1 on the converter |
| 7 | SDA | HV2 on the converter |
| 3, 4 | GND | Shared GND |
| 5 | Supply, labelled +15 V | Leave open |
| 1, 6, 8 | Unused by the add-on | Leave open |

## TinyTronics level shifter powered by the Waveshare

The TinyTronics four-channel bidirectional converter (SKU 000275) uses two channels for I²C and has onboard pull-ups. The Waveshare supplies both converter rails. Its PoE module feeds VBUS on header pin 40. The converter, Waveshare and HRU share ground. [TinyTronics module](https://www.tinytronics.nl/en/communication-and-signals/level-converters/spi-i2c-uart-bi-directional-logic-level-converter-4-channel) · [SparkFun equivalent circuit](https://cdn.sparkfun.com/datasheets/BreakoutBoards/Logic_Level_Bidirectional.pdf) · [Waveshare schematic](../datasheet/ESP32-S3-ETH-Schematic.pdf)

| Converter terminal | Connection |
| --- | --- |
| LV | Waveshare 3V3, pin 36 |
| HV | Waveshare VBUS (5 V), pin 40 |
| LV2 / HV2 | Waveshare IO16 (SDA), pin 32 / HRU COM 7 |
| LV1 / HV1 | Waveshare IO15 (SCL), pin 29 / HRU COM 2 |
| GND on both sides | Waveshare GND, pin 28 / HRU COM 3 and 4 |
| LV3 / HV3 and LV4 / HV4 | Leave open |

With the service lead disconnected and the Waveshare powered by PoE alone, measure VBUS to GND and confirm about 5 V. Check that the converter's idle signal levels are about 3.3 V on LV1 and LV2 and about 5 V on HV1 and HV2. The wiring follows the published schematics. The idle levels and operation still require a check on the assembled interface.

When starting with the service lead attached, power the HRU before the coordinator. Disconnect the service lead before power-cycling the HRU while PoE stays on. The converter's powered HV pull-ups can feed the unpowered HRU through SDA and SCL.
