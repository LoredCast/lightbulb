# PTP Core 0 Dump — Negative Constant Search

**Date:** 2026-11-28  
**Body:** DC-S5M2 (`MC8223`, FW 3.7)  
**Mode:** Service Mode (`04DA:2370`)  
**Scope:** read-only `op 0x75`/`op 0x48` dumps. No writes.

## Purpose

The dormant-table report suggested starting from the Core 0 PTP/USB chain to
locate the `0x06000013` handler and its mode-ID allowlist. This note records the
first targeted dumps and the negative search result.

## Dumps

| Window | VA | Size | SHA-256 |
|---|---|---:|---|
| ICC callback | `0x1_1D12_7C10` | 1,024 B | `894d02752001c4c0da79280720871a3b9cc476dfe45f3a7530014479fe197d09` |
| ICC downstream | `0x1_1D3B_2010` | 1,024 B | `685b98a86566918b54557e277be3cb2b84de36ed6960bb198f00a182b82b44bf` |
| TSK1156 | `0x1_1FD0_1980` | 1,024 B | `25b6e578d2a2ea7890263834eeea7231e9d1173fc37d69c1e4ac42bfaca00d47` |
| ICC context | `0x1_178B_2338` | 512 B | `d50b67b3cc4f2283b3621253a434f9e32d165c555310ba942d2d665a0211e471` |
| ICC downstream, expanded | `0x1_1D3B_0000` | 16,384 B | `766c01bb7ed0ec7f4a95d25248de5bc88d1cc9d6e5365ddf8a5d53466197fe60` |
| TSK1156, expanded | `0x1_1FD0_0000` | 16,384 B | `09362907630d4468e8c98631021c74e9fcbea27f78cd557f691572dec19da54e` |

The first window is valid AArch64 code. The expanded dumps completed with
retries; the USB link was stable enough for read-only `--dump48`.

## Search results

Across all six dumps:

- `0x06000013` little-endian: **0 hits**
- `0x201D` little-endian: **0 hits**
- Full 30-ID MOV allowlist as a 16-bit sequence: **0 hits**
- Any three consecutive 16-bit MOV IDs: **0 hits**
- Any `qid, 0x8000|qid` pair: **0 hits**
- ASCII `videoquality`, `Quality`, `201D`: **0 hits**

## Conclusion

The `0x06000013` property constant, the `0x201D` rejection literal, and the
30-ID MOV allowlist are **not in the immediate Core 0 service-mode chain
windows** that were dumped. The handler is elsewhere — likely in a stock-mode
PTP branch, a different Core 0 module, or a region not yet mapped.

This is a negative result for the first suggested search area, not a proof that
the handler is absent from the RTOS.

## Next read-only options

- Dump a different Core 0 task/module identified from a stock-mode PTP trace.
- Dump the `program` app region around a known stock-mode PTP/USB entry point.
- Use the S5 IIX reference to compare the allowlist structure, if available.

No writes were made.
