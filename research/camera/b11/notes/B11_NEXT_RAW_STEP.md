# B11 — Next RAW Step

## What is now closed

- The quality → descriptor selection is known.
- FHD ProRes 422 uses `0x40F`; FHD ProRes 422 HQ uses `0x409`.
- The RAW family uses `0x3B1`–`0x3BA`; `0x0158` selects `0x3B1`.
- The 4K/FHD ProRes clusters are not RAW tiers.

## What is still open

1. **Profile → plug-in format.** Descriptor profile `0x42` should select
   ProRes plug-in format 8 (`RAWHQ`). This is still inferred.
2. **RAW boot path.** The encoder must be booted in RAW format 8–11, not
   ProRes 422 format 1.
3. **Bayer input.** The RAW encoder must receive a Bayer/CFA frame, not the
   YC 4:2:2 input used by ProRes 422.
4. **Rate control.** A 600 Mbps target is not an existing RAW tier; the
   descriptor value is a target, not a hard cap.

## Safe next trace

- Find the code that reads descriptor profile `0x38` and selects the ProRes
  plug-in format/CFA.
- Trace the RAW boot path (`StartEnc`/`doBootActivate`) for formats 8–11.
- Compare the `0x0158`/`0x3B1` path with the `0x01EF`/`0x40F` path at the
  encoder-init and frame-submit layers.

Do not apply the seven-word patch until the profile → format mapping and the
RAW input path are established.

## Acceptance

The first RAW clip must contain multiple distinct, independently decodable
frames with a correct CFA pattern and a recognizable image. A MOV labelled
`aprh` with processed/YC data is a fail.
