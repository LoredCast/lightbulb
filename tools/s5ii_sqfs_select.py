#!/usr/bin/env python3
import argparse
import ctypes
import struct
from pathlib import Path

META_UNCOMPRESSED = 0x8000
NO_TABLE = 0xFFFFFFFFFFFFFFFF
NO_FRAGMENT = 0xFFFFFFFF


def lzo_decompress(src, expected=8192):
    lib = ctypes.CDLL("liblzo2.so.2")
    fn = lib.lzo1x_decompress_safe
    fn.restype = ctypes.c_int
    fn.argtypes = [
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_size_t),
        ctypes.c_void_p,
    ]
    dst = ctypes.create_string_buffer(expected)
    dst_len = ctypes.c_size_t(expected)
    rc = fn(src, len(src), dst, ctypes.byref(dst_len), None)
    if rc != 0:
        raise RuntimeError(f"LZO decompression failed: {rc}")
    return dst.raw[: dst_len.value]


class SquashFS:
    def __init__(self, path):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        if self.data[:4] != b"hsqs":
            raise SystemExit("not a little-endian SquashFS image")
        (
            self.inode_count,
            self.mkfs_time,
            self.block_size,
            self.fragment_count,
        ) = struct.unpack_from("<IIII", self.data, 4)
        (
            self.compression,
            self.block_log,
            self.flags,
            self.id_count,
            self.major,
            self.minor,
        ) = struct.unpack_from("<HHHHHH", self.data, 20)
        (
            self.root_inode,
            self.bytes_used,
            self.id_table_start,
            self.xattr_table_start,
            self.inode_table_start,
            self.directory_table_start,
            self.fragment_table_start,
            self.lookup_table_start,
        ) = struct.unpack_from("<QQQQQQQQ", self.data, 32)
        self.meta_cache = {}

    def meta_block_at(self, table_start, block_offset):
        key = (table_start, block_offset)
        if key in self.meta_cache:
            return self.meta_cache[key]
        pos = table_start + block_offset
        header = struct.unpack_from("<H", self.data, pos)[0]
        size = header & 0x7FFF
        raw = self.data[pos + 2 : pos + 2 + size]
        if header & META_UNCOMPRESSED:
            block = raw
        else:
            block = lzo_decompress(raw)
        nxt = block_offset + 2 + size
        self.meta_cache[key] = (block, nxt)
        return self.meta_cache[key]

    def meta_read(self, table_start, block_offset, offset, size):
        out = bytearray()
        cur = block_offset
        skip = offset
        while len(out) < size:
            block, nxt = self.meta_block_at(table_start, cur)
            chunk = block[skip:]
            need = size - len(out)
            out += chunk[:need]
            skip = 0
            cur = nxt
        return bytes(out)

    def inode_bytes(self, ref, size):
        block_offset = ref >> 16
        offset = ref & 0xFFFF
        raw = self.meta_read(self.inode_table_start, block_offset, offset, size)
        return raw, raw, 0

    def inode(self, ref):
        head, _, _ = self.inode_bytes(ref, 16)
        inode_type, mode, uid, gid, mtime, number = struct.unpack(
            "<HHHHII", head
        )
        base = {"type": inode_type, "mode": mode, "number": number}
        if inode_type == 1:
            body = self.inode_bytes(ref, 32)[0]
            _, _, _, _, _, _, start, nlink, fsize, doff, parent = struct.unpack(
                "<HHHHIIIIHHI", body
            )
            base.update(
                kind="dir", start=start, size=fsize, offset=doff, nlink=nlink
            )
        elif inode_type == 8:
            # Base 16 bytes, then nlink, file_size, start_block, parent,
            # i_count, offset, xattr.
            body = self.inode_bytes(ref, 36)[0]
            (
                nlink,
                fsize,
                start,
                parent,
                icount,
                doff,
                xattr,
            ) = struct.unpack_from("<IIIIHHI", body, 16)
            base.update(
                kind="dir", start=start, size=fsize, offset=doff, nlink=nlink
            )
        elif inode_type == 2:
            # Read a generous prefix, then the exact block-size table.
            prefix = self.inode_bytes(ref, 32)[0]
            _, _, _, _, _, _, start, fragment, foff, fsize = struct.unpack(
                "<HHHHIIIIII", prefix
            )
            nblocks = (fsize + self.block_size - 1) // self.block_size
            if fragment != NO_FRAGMENT:
                nblocks = fsize // self.block_size
            raw = self.inode_bytes(ref, 32 + 4 * nblocks)[0]
            sizes = list(
                struct.unpack_from("<" + "I" * nblocks, raw, 32)
            )
            base.update(
                kind="file",
                start=start,
                size=fsize,
                fragment=fragment,
                fragment_offset=foff,
                blocks=sizes,
            )
        elif inode_type == 9:
            raw = self.inode_bytes(ref, 80)[0]
            start, fsize, sparse, nlink, fragment, foff, xattr = struct.unpack_from(
                "<QQQIIII", raw, 16
            )
            nblocks = (fsize + self.block_size - 1) // self.block_size
            if fragment != NO_FRAGMENT:
                nblocks = fsize // self.block_size
            raw = self.inode_bytes(ref, 56 + 4 * nblocks)[0]
            sizes = list(
                struct.unpack_from("<" + "I" * nblocks, raw, 56)
            )
            base.update(
                kind="file",
                start=start,
                size=fsize,
                fragment=fragment,
                fragment_offset=foff,
                blocks=sizes,
            )
        else:
            base.update(kind="other")
        return base

    def fragment_entry(self, index):
        table_entry = index * 16
        pointer_index = table_entry // 8192
        pointer_pos = self.fragment_table_start + pointer_index * 8
        block_pos = struct.unpack_from("<Q", self.data, pointer_pos)[0]
        block = self.meta_block_abs(block_pos)
        off = table_entry % 8192
        start_block, size = struct.unpack_from("<QI", block, off)[0:2]
        return {
            "start": start_block,
            "size": size & 0x00FFFFFF,
            "uncompressed": bool(size & 0x01000000),
        }

    def meta_block_abs(self, pos):
        key = ("abs", pos)
        if key in self.meta_cache:
            return self.meta_cache[key]
        header = struct.unpack_from("<H", self.data, pos)[0]
        size = header & 0x7FFF
        raw = self.data[pos + 2 : pos + 2 + size]
        if header & META_UNCOMPRESSED:
            block = raw
        else:
            block = lzo_decompress(raw)
        self.meta_cache[key] = block
        return block

    def dir_entries(self, inode):
        data = self.meta_read(
            self.directory_table_start,
            inode["start"],
            inode["offset"],
            inode["size"],
        )
        p = 0
        while p + 12 <= len(data):
            count, start_block, inode_number = struct.unpack_from("<III", data, p)
            p += 12
            if count > 256:
                break
            for _ in range(count + 1):
                if p + 8 > len(data):
                    return
                offset, idelta, etype, name_size = struct.unpack_from(
                    "<HhHH", data, p
                )
                p += 8
                nlen = name_size + 1
                name = data[p : p + nlen].decode("latin1")
                p += nlen
                yield name, ((start_block << 16) | offset), inode_number + idelta

    def walk(self, ref=None, prefix="", seen=None):
        if ref is None:
            ref = self.root_inode
        if seen is None:
            seen = set()
        if ref in seen:
            return
        seen.add(ref)
        inode = self.inode(ref)
        if inode["kind"] != "dir":
            return
        for name, child_ref, inode_number in self.dir_entries(inode):
            path = f"{prefix}/{name}" if prefix else name
            yield path, child_ref, inode_number
            child = self.inode(child_ref)
            if child["kind"] == "dir":
                yield from self.walk(child_ref, path, seen)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("paths", nargs="+")
    a = ap.parse_args()
    fs = SquashFS(a.image)
    wanted = {p.strip("/"): p for p in a.paths}
    found = False
    for path, ref, inode_number in fs.walk():
        if path not in wanted:
            continue
        ino = fs.inode(ref)
        if ino["kind"] != "file":
            continue
        found = True
        print(f"path={path}")
        print(f"inode={inode_number} ref={ref:#x}")
        print(f"file_size={ino['size']} ({ino['size']:#x})")
        if ino["fragment"] == NO_FRAGMENT:
            total = sum(x & 0x00FFFFFF for x in ino["blocks"])
            print(f"storage=data_blocks")
            print(f"start_block={ino['start']} ({ino['start']:#x})")
            print(f"compressed_span={total} ({total:#x})")
            print("blocks=" + ",".join(f"{x:#x}" for x in ino["blocks"]))
            print(f"camera_va={0x1016A0000 + ino['start']:#x}")
        else:
            frag = fs.fragment_entry(ino["fragment"])
            print(f"storage=fragment")
            print(f"fragment_index={ino['fragment']}")
            print(f"fragment_offset={ino['fragment_offset']}")
            print(f"start_block={frag['start']} ({frag['start']:#x})")
            print(f"compressed_span={frag['size']} ({frag['size']:#x})")
            print(f"fragment_uncompressed={frag['uncompressed']}")
            print(f"camera_va={0x1016A0000 + frag['start']:#x}")
        print()
    if not found:
        raise SystemExit("requested path not found")


if __name__ == "__main__":
    main()
