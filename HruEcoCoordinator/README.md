# HRU ECO 350 PoE coordinator

This port runs the coordinator on the Waveshare ESP32-S3-ETH N16R8 with its PoE expansion board. Sensors send their usual authenticated `/update` requests over the LAN. The coordinator sends the highest requested ventilation level to the HRU locally over I²C. It requests medium when no sensors are associated. The W5500 and the HRU use separate pins and cables. [Wiring and connector pinout](Wiring.md)

## Install

1. Prepare `data/config.json` before flashing. An existing coordinator config supplies the network settings, sensor API credentials, update interval and ventilation thresholds. For a fresh installation, copy `data/config.json.example` and set those values. An empty `static_ip` selects DHCP. When reusing the deployed coordinator's static IP or hostname, take that coordinator offline before connecting the replacement to the same LAN.
2. With the new board connected by USB, run the following in this directory. The first upload installs the firmware and partition table. The second installs the local LittleFS configuration.

   ```powershell
   pio run -e waveshare-s3-eth -t upload
   pio run -e waveshare-s3-eth -t uploadfs
   ```

3. Connect the PoE Ethernet cable and the separate, level-shifted HRU service lead as shown in the wiring guide. Disconnect the previous IthoWifi add-on. Open `/config` on the coordinator and sign in with the coordinator's API credentials.
4. Power-cycle the HRU. Within two minutes of applying HRU power, select **Pair Itho virtual remote** on the coordinator. This sends one join command. The new remote ID comes from the ESP32-S3 factory MAC and survives coordinator restarts. [Upstream pairing procedure](https://github.com/arjenhiemstra/ithowifi/wiki/remotes)
5. Confirm that sensors appear at `/get/devices`. Use `/itho/` to verify that the HRU reports its mode and that both fan speeds respond to the manual controls. The USB serial monitor at 115200 reports automatic speed commands acknowledged on the bus (1, 2 or 3).

The coordinator sends a speed on a change in demand and retries a failed write at the next configured interval. A successful join also schedules the current demand for the next interval. If the HRU alone is restarted while demand stays constant, restart the coordinator to resend the current level.

## Itho panel

Open `/itho/` and use the same credentials as `/config`. The page and **Read current speed** request a fresh I²C reading for the status table. It reports the HRU's requested fan percentage, measured supply and exhaust RPM, status and fault codes, bypass and valve positions, mode, and supply and exhaust temperatures. A failed read shows the link error and marks the readings unavailable.

**Low**, **Medium** and **High** send the paired virtual remote's command. The page shows the bus acknowledgement separately from the fresh fan readings. The coordinator resumes automatic commands when sensor demand changes. The HRU may take a moment to settle at a new speed.

## Protocol

IthoWifi implements the wired virtual remote inside its firmware. The project-local `lib/IthoHru350` driver implements its **RFT CVE** profile for join, low, medium and high. It uses 7-bit address `0x41` at 100 kHz on `Wire1` (GPIO16 SDA, GPIO15 SCL). The frame tests compare the exact bytes with the upstream implementation at commit `13b28fd`. [Wired profile selection](https://github.com/arjenhiemstra/ithowifi/blob/13b28fd910f6a2ca940bb358e58c8834ba14040d/software/NRG_itho_wifi/main/webroot_source/controls_js_sources/html_wizard.html#L367-L373) · [Upstream encoder](https://github.com/arjenhiemstra/ithowifi/blob/13b28fd910f6a2ca940bb358e58c8834ba14040d/software/NRG_itho_wifi/main/ithodevice/IthoVirtualRemoteCmd.cpp#L5-L182)

The status read queries the appliance type (`90E0`), field format (`2400`) and live values (`2401`). After sending each query, `Wire1` listens for the HRU's write to `0x40` on the same pair of pins. The decoder uses the HRU 350 status layout documented for firmware 1, 3, 4 and 5. [IthoWifi status queries](https://github.com/arjenhiemstra/ithowifi/blob/13b28fd910f6a2ca940bb358e58c8834ba14040d/software/NRG_itho_wifi/main/ithodevice/IthoStatus.cpp) · [HRU 350 status fields and modes](https://github.com/arjenhiemstra/ithowifi/wiki/Non-CVE-units-support#itho-status-data)
