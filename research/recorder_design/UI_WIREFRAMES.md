# UI wireframes — 720×480-class

These are layout targets, not pixel-exact designs. Reuse the existing theme and
fonts from `mod_settings.c`.

---

## Main status

```text
┌──────────────────────────────────────────────────────────────┐
│ RECORDER                                  [ REC ]  00:00:12 │
├──────────────────────────────────────────────────────────────┤
│ MODE                                                         │
│ 1920×1080  12-bit  24000/1001   S5RAW uncompressed           │
│                                                              │
│ ┌──────────────────────────┐ ┌─────────────────────────────┐ │
│ │ TIME                     │ │ RATE                        │ │
│ │ 00:00:12                 │ │ 74.6 MB/s                   │ │
│ │ 288 frames               │ │ queue 2/8                   │ │
│ │ \REC00003.BIN            │ │ drop 0  short 0             │ │
│ └──────────────────────────┘ └─────────────────────────────┘ │
│ ┌──────────────────────────┐ ┌─────────────────────────────┐ │
│ │ STORAGE                  │ │ ERROR                       │ │
│ │ 896 MB written           │ │ none                        │ │
│ │ free: unknown            │ │                             │ │
│ └──────────────────────────┘ └─────────────────────────────┘ │
├──────────────────────────────────────────────────────────────┤
│ SET: Stop   L/R: Mode   U/D: Select   Q: Back   DISP+Q: Home │
└──────────────────────────────────────────────────────────────┘
```

When idle: `[ READY ]`; when armed: `[ ARMED ]`; error: `[ ERROR ]` in red.

---

## Mode select

```text
┌──────────────────────────────────────────────────────────────┐
│ RECORDER / MODE                                             │
├──────────────────────────────────────────────────────────────┤
│ > 1080p12-23.98   1920×1080   74.6 MB/s   HOST PASS          │
│   2k12-23.98      2048×1080   79.5 MB/s   HOST PASS          │
│   1080p12-25      1920×1080   77.8 MB/s   UNTESTED           │
│   1440p12-25      2560×1440  138.2 MB/s   UNTESTED (codec)   │
│   3K 3:2-24       2976×1984  212.7 MB/s   UNTESTED (codec)   │
├──────────────────────────────────────────────────────────────┤
│ SET: Select   U/D: Move   Q: Cancel                         │
└──────────────────────────────────────────────────────────────┘
```

Only `HOST PASS` is selectable for the first camera test. `UNTESTED` requires a
warning/confirm. `FAIL`/`DEGRADED` is disabled.

---

## Diagnostics

```text
┌──────────────────────────────────────────────────────────────┐
│ RECORDER / DIAGNOSTICS                                      │
├──────────────────────────────────────────────────────────────┤
│ state        RECORDING                                      │
│ mode         1080p12-23.98                                  │
│ elapsed      00:00:12                                       │
│ frames       288                                            │
│ bytes        896 MB                                         │
│ rate         74.6 MB/s                                      │
│ queue        2 / 8                                          │
│ max write    12 ms                                          │
│ dropped      0                                              │
│ short        0                                              │
│ last error   none                                           │
│ file         \REC00003.BIN                                  │
├──────────────────────────────────────────────────────────────┤
│ PLAY: 4 MiB card test (optional)  Q: Back                    │
└──────────────────────────────────────────────────────────────┘
```

The card test writes a 4 MiB file and deletes it only if a delete path is
proven; otherwise it writes `\CARDSPD.BIN` and reports the rate. It must not run
while recording.

---

## Error

```text
┌──────────────────────────────────────────────────────────────┐
│ RECORDER / ERROR                                            │
├──────────────────────────────────────────────────────────────┤
│ ERROR 0xFFFFFFFD                                            │
│ write timeout                                               │
│                                                              │
│ frames 12   file \REC00003.BIN                              │
│ queue 8/8   short 0                                         │
│                                                              │
│ The RAM patch is volatile. Battery pull is safe.            │
│ Recover a partial S5RAW on the host.                        │
├──────────────────────────────────────────────────────────────┤
│ SET: Clear   Q: Back                                        │
└──────────────────────────────────────────────────────────────┘
```

Do not show “recovered” unless a host recovery actually produced a valid file.
