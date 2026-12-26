# Camera profiles

Studio and Lightbulb OS share a C header in [lb_body.h](../../s5ii_os/include/lb_body.h). Each row describes one model and firmware pair. A match selects data for reading sensor status and identifying recordings. The default profile is the S5 II on firmware 3.7. Studio keeps the original build filename, preference keys and restore backup for this camera.

## S5 IIX on firmware 2.7

**Settings → Developer → Experimental cameras** is off by default. It enables the S5 IIX build and its controls in Studio. Use native USB for this profile. Studio reconnects when the switch changes. The Camera panel should identify DC-S5M2X on firmware 2.7. Sensor readout and active crop can differ from the recording resolution.

| Camera | Build on card | Previous build | Studio mode list |
| --- | --- | --- | --- |
| S5 II, 3.7 | `BULB.TXT` | `BULB.BAK` | Custom modes, All-Intra and ProRes |
| S5 IIX, 2.7 | `BULBX.TXT` | `BULBX.BAK` | 17 custom modes. The camera already offers All-Intra and ProRes. |

The connected camera selects the build. When disconnected, use the selector on the SD card tab. Both builds can share a card. Studio keeps separate file overrides, USB choices and restore backups. The card still has one `DATA/BULBCFG.TXT`, so settings with the same keys apply to both bodies. Saving S5 IIX choices in Studio preserves the S5 II-only mode keys. A custom file can be renamed, so verify its origin before selecting it.

The S5 IIX profile has passed offline tests. Hardware validation is pending for startup, display and controls, sleep and resume, return to stock, recording, and sustained writing to SD and SSD. Use spare media and keep original recordings backed up. A matching sensor descriptor does not establish that a recording mode works.

Studio temporarily disables **Full 4 GiB** on firmware 2.7. A tester completed Smoke and RTOS, then reported a USB disconnect during one full attempt and no confirmed completion or cleanup on another. The log does not show how much reached the card. Preserve any partial files and the Studio log. Wait until card activity has stopped before power-cycling.

Enable **Developer mode** as well for the standalone dump menu and import. To inspect an existing capture choose **Diagnostics → Firmware dump → Import** and select the folder containing the manifest and image. Leave recovery off on the first attempt. Only turn on **Recover unverified blocks** if you want to examine a capture with checksum mismatches. Recovered data may be inconsistent. A missing file, truncation or a mismatched archive SHA-256 still stops import.

With experimental cameras enabled, the desktop range map includes a `camera` object for recognized images. Document providers get `camera.json`. Read `identity_verified` and `live.verified` before using the observations. The importer only reports complete fields contained within a block. It lists sensor rows and drive slots only when their containing blocks passed the manifest checks. A drive slot describes a sensor request. It says nothing about whether a particular video format records successfully.

The supplied 280 MiB sample has 70 chunks. Eleven failed FNV-1a, including the chunks containing the identity and live status. The sample suggests live row 9 with a 2000 × 1336 crop. Chunk 60 passed and contains the 24 sensor descriptors, dispatch and rate tables and the palette. All 24 rasters and binning factors agree with the S5 II profile. There are 60 populated drive slots with a valid rate. A second capture in another mode would help validate which values track the live readout.

## Adding a body

1. Give each exact firmware pair a row in `lb_bodies`, with experimental visibility enabled and a stable RAW id shared across firmware revisions. Keep unknown pairs on identity reads only. The current profiles share a 24-row IMX410 layout. A different sensor needs its own row decoder, bounds and labels before it can share the monitor.
2. Keep the monitor and archive reader limited to the fixed fields for the selected layout. Never follow pointers from an archive. Test missing and corrupt fields, a mismatched firmware, default settings, opt-in and disconnects. An archive must never change the connected camera selection.
3. File flags 8 through 15 in the 64-byte S5RV header identify the body. Zero preserves legacy S5 II metadata. One means DC-S5M2X. Unknown ids export as unknown. File identity works offline and does not depend on the USB camera. The two profiles currently use the existing color matrices. Independent color calibration is pending.
4. Keep OS image compatibility, patch support and the standalone developer tool separate from the sensor profile. An additional row alone cannot authorize camera writes.

Run the Studio tests with `LB_IIX_RT_FIXTURE` set to the absolute path of the original sample folder to include the full import and recovery test. The tests use synthetic RAW clips. Keep private captures out of source control and support bundles.
