# What is volatile

**As of now, everything Lightbulb changes in the camera is volatile.**

| Place | Cleared by |
|---|---|
| Camera memory (DRAM), including patches and hooks | Battery out for at least 5 seconds |
| Files on the SD card | Deleting them |

- Turning the camera off and on may keep DRAM, so it isn't a reliable reset.
- Choosing a recording mode in the camera's own menu is saved by the camera itself. Example: ProRes stayed selected after a battery pull. The menu's Reset undoes it.
- No boot hook or other change that survives a battery pull has been made. There is no tested way to recover from a failed boot-memory write.

Related: [RECOVERY.md](RECOVERY.md), [boot hook report](../boot/BOOT_HOOK_FINAL_REPORT.md).
