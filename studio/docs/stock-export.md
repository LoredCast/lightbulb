# Stock camera export findings

The local evidence confirms a shell in one firmware build. No verified USB session in the evidence shows a stock camera exporting its running RTOS through this shell.

| Evidence | What it establishes |
|---|---|
| Archived DC-S5M2 3.7 image, 261,100,784 bytes | The image contains the HJ Shell v0.02 banner. Its SHA-256 is `b38ad07a5566b1ac523efb3ba98084da14d4e12da4cabe015d27d03acf1e44d2`. |
| Companion service-window mapping | The table contains 170 entries. A command inventory alone cannot establish that an external host can use the console or export the RTOS. |
| Local technical analysis, section 2.5, and second full-RAM survey, section 5 | The observed USB interface carries framed vendor traffic. The shell transport remains unverified. |
| [Panasonic LUMIX SDK](https://av.jpn.support.panasonic.com/support/global/cs/soft/tool/sdk.html) | The published functions cover shooting, settings, live view and image transfer. Firmware and RAM export are absent from this list. |
| [Panasonic full-frame firmware downloads](https://av.jpn.support.panasonic.com/support/global/cs/dsc/download/index4.html) | Panasonic supplies update packages by model. A package cannot reproduce the live contents of RAM. |

A stock capture integration needs a documented export interface, its supported model and version list, and a sample with a known size or checksum. Existing archive import is model independent and requires no camera connection. A successful import establishes file compatibility only.
