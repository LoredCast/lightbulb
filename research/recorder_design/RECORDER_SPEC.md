# RECORDER_SPEC — bounded, crash-safe recorder core

**Scope:** host-first implementation; then camera integration via Service Mode.  
**Goal:** take frames from any source, encode/containerize, and write to SD with predictable
latency, bounded memory, and recoverable files.

---

## 1. Core state machine

```text
IDLE → ARMED → RECORDING → STOPPING → DONE
                  │            │
                  └── ERROR ←──┘
```

| State | Entry | Exit |
|---|---|---|
| IDLE | no file | `arm()` |
| ARMED | superblock A/B written, no frames | first frame |
| RECORDING | frames appended | stop/error |
| STOPPING | no new frames; drain queue | index + final superblocks |
| DONE | index committed | close |
| ERROR | short write/timeout/overflow | close partial; recover |

Rules:

- no dynamic allocation in the record path;
- no blocking in the tap callback;
- one producer (tap), one consumer (writer);
- queue full → increment drop/backpressure counter; policy is configurable:
  - `STOP_ON_DROP` for validation;
  - `DROP_OLDEST` only for experiments, never for a “valid clip” claim.

## 2. Interfaces

See `contracts/`:

- `frame_source.h` — mock, PWCH, or file source;
- `recorder_core.h` — lifecycle/config/queue/stats;
- `encoder.h` — uncompressed S5RAW, compressed RAW, DNG;
- `sink.h` — mock DFS or real DFS;
- `mode.h` — mode descriptor and registry;
- `s5raw.h` — container constants/offsets.

The core must not include camera headers. Camera adaptation belongs in a thin `tap_source` and
`dfs_sink` layer.

## 3. Memory model

| Item | Rule |
|---|---|
| Frame pool | ≤24–28 MiB until high-ring bulk access is proven |
| Queue depth | 2–3 packed frames; 8–9 slots only for 1080p if tested |
| Frame alignment | 64 B minimum; 4 KiB preferred |
| Cache | fill cached → `dc cvac` → pass cached; or fill uncached → pass uncached |
| Scratch | DMA-safe, physically contiguous; verify before use |
| Stack | bounded; no large local arrays |

At 1080p12-24, a 3,117,056 B record × 8 slots = 24,936,448 B (23.8 MiB). This fits the
proven ≤28 MiB region.

## 4. DFS ABI

| Function | Call | Notes |
|---|---|---|
| `DFS_Open` | `x0=vol, x1=&fh, x2=path, w3=1, w4=3, x5=NULL` | create/write |
| `DFS_Write` | `x0=fh, x1=buf, w2=len, x3=&actual, w4=0, x5=NULL` | `x3` is a pointer to actual, not an offset |
| `DFS_Seek` | `x0=fh, x1=offset, w2=0, w3=0, x4=NULL` | SET |
| `DFS_Close` | `x0=fh, x1=NULL` | commit point |

- 64 KiB single write is proven.
- 1 MiB/4 MiB single writes are **unproven**; measure before using.
- Always loop on `actual`; treat `status==0 && actual==0` as a stall.
- Only op-0x66 `TSK1155` is a proven DFS context.
- Raw `tk_cre_tsk` hangs; `osal_cre_tsk` child is unproven.
- Do not use `TSK4302` for sustained blocking DFS.

## 5. Container

Use `S5RAW_FORMAT.md` v1:

- 4 KiB superblock A/B;
- 4 KiB frame header;
- packed 12-bit payload;
- 4 KiB-aligned record;
- 32-byte index entry;
- CRC-32/ISO-HDLC.

Crash safety:

1. both A/B `RECORDING` seq 1 at start;
2. frames appended;
3. index written;
4. final B seq 2, final A seq 3;
5. `DFS_Close` is the commit.

Recovery:

- corrupt A → use B;
- corrupt B → use A;
- both corrupt → scan first frame header, derive geometry, scan record boundaries;
- mid-file bad frame → keep later valid frames, report gaps;
- repair renumbers surviving frames; document that it is not frame-exact.

## 6. Backpressure and stop policy

Monitor:

- queue occupancy;
- write latency (max/percentile);
- short writes;
- dropped frames;
- free space;
- card removal;
- thermal state.

Stop conditions:

- queue full for >1 frame period;
- write latency >100 ms repeatedly;
- any short write not resolved within the timeout;
- free space below segment reserve;
- card removal;
- thermal warning;
- `PWEF/PWXF` or no PWF.

On stop:

- stop accepting frames;
- drain the queue with a hard deadline;
- write index/final superblocks;
- close;
- write a diagnostic sidecar if possible.

## 7. Segmenting

Design-only in v1:

- segment at ~2 GiB (≈28.7 s at 74.65 MB/s);
- segment header carries session/segment/frame range;
- final index per segment;
- next segment starts with a new A/B pair;
- no cross-segment frame dependency.

Do not claim segment support until implemented and power-loss tested.

## 8. Host test harness

Required:

- mock source: deterministic ramp + noisy Bayer;
- mock sink: normal, short-write, 10/100/300 ms stalls, card-full, card-removal;
- power-pull simulation: truncate at 1 s/5 s/finalize;
- fuzz the parser: corrupt SB, frame header, index, CRC, offsets;
- verify with `tools/s5raw_container.py`;
- measure worst-case encode/write latency.

Acceptance:

| Gate | Pass |
|---|---|
| H0 | 24-frame 1080p12 file validates |
| H1 | 2K12 file validates |
| H2 | exact 23.98p timestamps |
| H3 | short-write loop produces identical bytes |
| H4 | 300 ms stall recovers without a short file |
| H5 | corrupt A/B and gap recovery pass |
| H6 | no allocation in record path (instrumented) |
| H7 | queue never exceeds configured depth |

## 9. Camera gates

| Gate | Pass |
|---|---|
| C0 | op-0x66 64 KiB write/readback |
| C1 | 64 KiB × 24 synthetic frames |
| C2 | 1 real PWCH frame through the writer |
| C3 | 24 real frames |
| C4 | 10 s continuous, no drops, ≥90 MB/s measured |
| C5 | 60 s, thermal/rate log |
| C6 | power pull at 1 s/5 s/finalize; recovery |
| C7 | card removal and reinsert; clean error |

## 10. Non-goals

- volatile as of now;
- no custom H.264/HEVC encoder;
- no 4K/5.7K RAW to SD;
- no direct sensor register writes in the recorder core.
