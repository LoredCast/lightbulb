# B7 — R2 Hook Withdrawn

The B6 R2 `ISP_WriteRawData` hook is **withdrawn**. It is not to be installed
or repaired for B7.

## Defects

| Defect | Detail |
| :--- | :--- |
| CPU 0 / header overlap | The assembly computes `ring + cpu*0x1000`; CPU 0 is at the ring base, so its write index at `+0x00` overlaps the global marker/header. The documented `+0x1000` CPU 0 slot is not what the code does. |
| Ring reservation mismatch | The document claims 12 KiB; four CPU slots at 0x1000 each are 16 KiB, and a header-safe layout would need 20 KiB. Ownership of the region was not independently verified. |
| Acceptance bypasses seqlock | The request trampoline brackets its writes with sequence numbers; the acceptance path modifies event type, status, timestamp, and result without changing the sequence. |
| Incomplete record init | The trampoline increments the existing sequence value. If it starts odd, the completed record stays odd. Acceptance timestamps/result fields are not cleared on slot reuse. |
| Same-core reentrancy | Per-CPU slots do not prevent two nested invocations on the same core from choosing the same index. A seqlock does not serialize writers. |
| Address normalization reversed | One document said cached -> uncached by subtracting `0x3_0000_0000`; the correct direction is cached `0x1_...` + `0x3_0000_0000` = uncached/PA `0x4_...`, and `0x4_...` - `0x3_0000_0000` = cached `0x1_...`. `op 0x75` takes the cached `0x1_...` VA. |
| Incomplete preflight | The preflight checks the stock words and zero cave only. It does not prove ring ownership, CPU affinity numbering, cache coherency, privileged-register access, or descriptor-pointer safety. |

## Correct address translation

For the LPDDR4 DRAM window:

```
cached VA 0x1_XXXXXXXX  + 0x3_0000_0000 = uncached/PA 0x4_XXXXXXXX
uncached/PA 0x4_XXXXXXXX - 0x3_0000_0000 = cached VA 0x1_XXXXXXXX
```

`op 0x75` expects the cached `0x1_...` VA and reads the uncached alias
internally. Do not feed it a `0x4_...` address and do not apply the wrong
direction.

## Disposition

B7 does not use this hook. The payload files remain in the B6 R1 archive only
as a record of the attempt.
