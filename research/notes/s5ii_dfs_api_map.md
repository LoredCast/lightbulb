# S5 II — RTOS DFS API Map (M5 SD I/O)

Source: `dfs_api_16k.dis` (`0x1CF31550..0x1CF35550`), `dfs_request_builder.dis`
(`0x1CF30F30`), `s5ii_dfs_jump_table.tsv`, and the BL scan of builder callers.

## 1. 0x12000 request builder (`0x1CF30F30`)

Called with `x0` = request struct, `x1` = reply/time scratch. It writes:

| Offset | Value |
|---|---|
| `+0x00` | `0x12000` |
| `+0x04` | `0` |
| `+0x10` | `1` (request type) |
| `+0x18` | timestamp/seq |
| `+0x1C` | timestamp/seq |
| `+0xC8` | `0xF11E` |
| `+0xD0` | `x0 + 0x10` (payload pointer) |

The payload at `+0x10` is filled by the caller:

| Payload offset | Meaning |
|---|---|
| `+0x20` | operation code |
| `+0x28` | first argument / handle |
| `+0x30` | second argument |
| `+0x38` | third argument |
| `+0x40` | fourth argument |

The builder then locks a mutex, sends through the ICSM/ICC path, waits for the
reply, and copies the reply fields into the caller context.

## 2. Reply dispatcher (`0x1CF311F0`)

- Accepts `[+0x04] == 1` and `[+0x00] == 0x12000`.
- `[+0x10] == 2` selects the reply path.
- `[+0x18]` is the reply payload base.
- Operation index at `[reply+0x28]` (or `[reply+0x1C]`, depending on the
  wrapper) indexes the 90-entry int16 table at `0x1E743A10`.
- Handlers copy reply fields into the caller context at
  `+0x18/+0x20/+0x28/+0x30/+0x40/+0x48/+0x50/+0x60/+0x70`.

## 3. API wrappers (builder callers)

46 builder callers were found in `0x1CF31550..0x1CF35550`. Key entries:

| Entry | Call site | Op code | Likely role |
|---|---|---|---|
| `0x1CF31600` | `0x1CF3169C` | `0x2B` | close/remove (3-entry handle table) |
| `0x1CF324F0` | `0x1CF32598` | `5` | close/status (3-entry table) |
| `0x1CF32750` | `0x1CF32848` | `9` | seek/stat (0x3C-entry handle table) |
| `0x1CF32880` | `0x1CF32A08` | `0x0A` | read/write (handle, buffer, size, offset) |
| `0x1CF32A40` | `0x1CF32BC8` | `0x0C` | write/read (same signature) |
| `0x1CF32C10` | `0x1CF32D38` | `0x0E` | file info/truncate |
| `0x1CF32D60` | `0x1CF32E48` | `0x0F` | rename/delete |
| `0x1CF32E80` | `0x1CF32F68` | `0x10` | open/rename candidate |
| `0x1CF320A0` | `0x1CF321D4` | unresolved | open/read/write candidate (extended args) |
| `0x1CF322B0` | `0x1CF323B8` | unresolved | open/read/write candidate (extended args) |
| `0x1CF31DD0` | `0x1CF31F14` | unresolved | open/read/write candidate |

The 0x3C (60) entry table is the file-handle table; wrappers look up the handle
at `+0x8/+0x10` and return `0xA401` when the handle is not found. The 3-entry
table appears to be a card/volume or directory-handle table.

## 4. Open questions

1. Exact opcode names (open/read/write/seek/stat/close) for codes
   `5`, `9`, `0x0A`, `0x0C`, `0x0E`, `0x0F`, `0x10`, `0x2B`.
2. Which unresolved wrapper (`0x1CF320A0`, `0x1CF322B0`, `0x1CF31DD0`) is
   `open`, and whether it allocates a free handle slot or uses a volume index.
3. Path/buffer argument order for the open and write wrappers.
4. Whether calling these wrappers from the **service-handler context** is safe
   (they take mutexes/semaphores and may block waiting for the Linux `dfs`
   proxy).

## 5. Next step

Hand the `dfs_api_16k.dis` + `s5ii_dfs_jump_table.tsv` to NEON to finish the
opcode/argument table offline. Then build a minimal HELLO.TXT payload using the
open/write/close wrappers. If the service-handler context cannot block safely,
run the DFS calls from a dedicated RTOS task or fall back to the host
mass-storage path for the WAD.
