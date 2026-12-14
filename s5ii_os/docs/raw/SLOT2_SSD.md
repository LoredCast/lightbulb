# Recording standard movie formats to a USB partition

## Movie Mirror on the camera

The optional **Movie Mirror** writes one ordinary movie to an exFAT USB SSD through the RTOS driver. It keeps the original on Slot 1. The SD card must support the chosen recording bitrate and have enough space. This mode cannot substitute the SSD for the physical card or bypass its recording limits.

1. Back up the media. Check the SSD filesystem if the last USBSSD.TXT showed a dirty flag. Eject both volumes cleanly.
2. Connect the SSD and select **Direct RAW Video → SET → USB SSD → Mount**. Open **Movie Mirror** near the bottom of the settings list.
3. Check the next DCIM folder, stem and extension. Desktop Studio suggests a name in DATA/MOVNEXT.TXT on installation when a local DCF movie directory is present. Use LEFT/RIGHT to select a character and UP/DOWN to edit. The last field switches between MOV and MP4. New folders, deleted takes and photo counters can make the suggestion stale.
4. Press SET to arm. Hold AF-ON to return to the camera. Use the normal camera record button to start and stop one short movie. Hold AF-ON again and wait for **SSD saved**. Q cancels a pending mirror, leaving the SD original in place. Unmount through the USB SSD row before disconnecting.
5. Check the SSD root for the original filename. Compare the files before relying on the copy. Arm separately for another take.

The broker reads full 1 MiB blocks when the growing file is accessible. If the camera holds an exclusive lock, copying can begin after stop. The recorder requires a stable, indexed ISO BMFF movie with explicit box lengths, a final file size matching the top-level boxes and a readable last byte. It rechecks previously staged blocks against the final SD file using CRC32 and rewrites changed blocks, including the front index. It publishes the SSD directory entry after the tail and final size check. A disconnect or power loss during a write can still require filesystem repair. The current limit is 64 GiB per movie. Only one filename is followed. Spanned clips, folder rollover and multi-card relay are outside this path.

The host suite replayed PS529188.MOV through the RTOS exFAT backend after simulated header and data changes, and PS528536.MP4 after simulated exclusive access. Readback CRCs matched. The test also covers cancellation, duplicate files, incomplete media and path rejection. Set `LB_MOV_FIXTURE` and `LB_MP4_FIXTURE` when running `make test` to repeat with those inputs. Camera sharing, contention with SD recording and playback require a device test.

## Separate Linux Slot 2 work

The v2 probe found no Linux USB buses, storage or disks in the sampled history before the RAW mount. Slot 1 returned 249,999,360 from device offset 0x18c, exactly its decoded CSD capacity in sectors. Slot 2 returned zero. The Linux endpoint now returns the sector count for ioctl 0x80045D05 and the v3 report separates presence from reported capacity. This endpoint remains a development component outside BULB.TXT.

The first SDD1PRB.TXT identified nine modules including the SD driver. Its core layout candidate at offset 0x180 spans 0x3d000 bytes. This result identifies the loaded driver. It does not show Linux owning a USB disk. The successful RAW tests used the RTOS USB controller driver.

With the SSD connected and before mounting it in Lightbulb, choose **Direct RAW Video → SET → DIAG → Slot 2 Linux Probe → SET**. Version 3 saves DATA/SDD1PRB.TXT to SD. Check the layout match, per-slot presence and write protection, decoded high-capacity card sizes, RTOS ownership and Linux USB log history. A historical attach message alone cannot prove current block device availability. The probe leaves the Linux driver and storage mapping untouched.

## Linux development image

The endpoint needs the configured camera ARM64 Linux 4.19.124 kernel build tree and a development image that can start the file service (DFS) with a private mount namespace. Linux must have exclusive USB controller ownership and enumerate the SSD as /dev/sda1. Never mount the same volume through the RTOS RAW driver during that session. The last RAW mount reported a dirty exFAT volume. Preserve the recordings and check the filesystem before considering write tests.

- `linux/lb_sdd1_bridge.c` opens a USB-backed 512-byte-sector partition exclusively and checks the exFAT start and length. It rejects dirty volumes. Read-only is the default. Write access requires an explicit module setting on the development image. Any write test should use a disposable test partition.
- A virtual MBR presents the volume to DFS at its original offset. Only in-partition writes reach the disk. The endpoint supplies card registers, sector transfers, status queries and flushes. It makes no speed class claim. Some controls are acknowledgements or synthetic values. Their sufficiency for DFS and video recording remains unverified.
- `linux/slot2-session.sh` requires a new DFS instance, private mount namespaces and the dedicated endpoint. It binds that endpoint over the second slot in the new namespace only. Slot 1 retains the original device. The wrapper refuses to run when DFS is already active.

## Reproducible checks

Run `make sdd1-test` for the RAM disk suite. Set `LB_MOV_FIXTURE` to a movie path for a sector replay with a deferred header rewrite, flush and byte comparison. The 125,131,475-byte PS529188.MOV passed. This exercises the sector interface. It does not run the camera muxer or DFS.

`make sdd1-module KDIR=/path/to/configured/kernel/build` compiles the separate module. The local build check used x86-64 Linux 7.3.6. That binary is incompatible with the camera. Target compilation, Linux enumeration, read-only card detection in DFS, safe removal and actual recording and playback on expendable media remain unverified.
