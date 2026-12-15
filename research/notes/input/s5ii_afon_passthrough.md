# AF-ON hold and camera passthrough on S5 II FW 3.7

## Button path

The TSK4302 prefilter receives three K19 button banks. Bank 2 bit 22 is AF-ON. By default a 500 ms hold switches between Lightbulb and the camera.

The S5 II evidence is in `dumps/disasm_full_2026-12-06/app_dense.dis` and `rtdump.elf`. At 0x11D0ABA04 the dispatcher prepares the message pointer. At 0x11D0ABA10 the dump already contains a redirected call. The byte test at 0x11D0ABA14 controls further dispatch. The original prefilter at 0x11D0AACC0 compares event 0x11F001 at 0x11D0AB0D8, passes the payload to 0x11CFDBA00 and returns 1 on that path. Lightbulb keeps the stock call. The input hook stays installed during camera passthrough.

## Timing and ownership

The old hook and shell both updated the start time and latch without synchronization. A shell poll could read old banks and then undo a newer packet. Applying the same toggle setting reset the latch. A change of visibility could also hide the release of a press already seen by the camera.

In `s5ii_os/kernel/kern_input.c` each packet records the button state before broker work. The timer, mode, down bit, fired bit and pending request share one atomic word. Only packets can start or release a hold. Polls can expire it in the absence of repeat packets. A release can complete a hold if the shell was busy. The shell consumes the pending bit once. Multiple requests during one long stall coalesce. A missed physical release cannot be reconstructed from timing alone.

The AF-ON press determines whether its held and release bits pass through to the stock prefilter. Other buttons follow the current suppression setting. A short AF-ON press in camera passthrough retains its camera function. A long return press may also start camera AF before the threshold.

## Menu recovery

In the 706032-byte build session in `LBLOG8.TXT`, six returns reached Home with `hook=1 plane=0`. Five LCD mask samples at return were 0x07. The last was 0x03, with video enabled and GR0 disabled. These are snapshots at the time of the HUD vote. They do not measure how long the camera cleared or hid the layer.

On the first return from ordinary camera passthrough, Lightbulb prepares Home or the resumed tool in memory, then presents the full frame on plane 0x15. The camera can continue clearing its own GR0 buffers. This is a session change. Settings shows `ON (SESSION)` while the plane runs with the saved option off. Switching it off skips automatic recovery for the rest of the session. A plane rejected by the firmware falls back to a full repaint of all three stock buffers. The kernel avoids repeated retries after a failure or a deliberate switch to another mode.

## Ready dot

The LCD descriptor at 0x117CE1D30 in the dump has a 720×480 Port-2 GR0 buffer at 0x423DFE000 with pitch 1280. CLUT entry 5 is 0xFFE3E404 and entry 0xF8 is 0x80FFB316. The 16×16 circle centered at (17.5, 239.5) uses yellow at the center and half-alpha gold around the edge. The resulting diameter on the 960×640 LCD is about 21 pixels.

On entering passthrough, Lightbulb enables the existing display commit hook. Earlier camera logs show the firmware submitting all three known GR0 addresses through 0x11DA4E950. Before each matching LCD submission the hook fills only transparent pixels under the dot. It leaves the stock descriptor, layer votes and HUD pixels alone. The shell checks the buffers on entry and when no submissions arrived between hidden ticks. Returning to the UI or quitting disarms the dot before drawing.

The layer check approximates live view. A stock screen using the same video and GR0 layout can also show the dot. An opaque HUD can cover it and turning off GR0 hides it. The dot indicates that Lightbulb installed its input hook and is in passthrough.

## Verification

The host suite covers 2,048 simulated button presses, six full menu returns from a stock-layer boot, manual opt-out, failed plane startup, and 180 frame submissions with a clear before every one. It also checks the dot shape, existing HUD pixels, invalid descriptors, and disabled input. Host tests do not emulate display timing, cache coherency or physical autofocus.

On camera, start from Home without opening Display Probe. Hold AF-ON to hide, release, then hold again. Leave Home idle for several seconds. Check the dot during AF and camera redraws, then repeat from a tool. Inspect `DISP: dot on` for the number of matching LCD submissions and `INPUT: toggle` for the hook and plane state.
