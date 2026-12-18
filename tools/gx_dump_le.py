#!/usr/bin/env python3
"""Turn GX frame dumps of the big-endian host (RE4_GX_DUMP under qemu-ppc) into the
little-endian files CubeEvil4's gx_chunk_render reads on the PC.

    python3 tools/gx_dump_le.py OUT_DIR gx-*.bin

A dump (re4_gx_frame_io.h) is the magic, 14 header words, ops, vertices, indices and
blob, all in the writer's byte order. Header words, op words and indices are swapped
whole. Vertices are swapped per draw by the draw's layout (re4_gx_frame.h): positions,
normals, binormals/tangents and texture coordinates are floats; colours and matrix
indices are bytes. The blob (textures and palettes) is GX big-endian on both sides
and stays as it is.

Used to draw the console's pictures on the PC with the float TEV shaders
(docs/DEVELOPING.md, "Pictures on the PC").
"""
import array
import os
import struct
import sys

MAGIC = b"RE4GXCH1"
OP_DRAW = 3
V_NORMAL, V_BT, V_C0, V_C1, V_TEX0, V_MATRIX = 1, 2, 4, 8, 16, 1 << 12


def vertex_fields(layout):
    """(offset, size, is_float) of each field of a vertex."""
    fields, at = [], 0

    def add(size, is_float):
        nonlocal at
        fields.append((at, size, is_float))
        at += size

    add(12, True)
    if layout & V_NORMAL:
        add(12, True)
        if layout & V_BT:
            add(24, True)
    if layout & V_C0:
        add(4, False)
    if layout & V_C1:
        add(4, False)
    for n in range(8):
        if layout & (V_TEX0 << n):
            add(8, True)
    if layout & V_MATRIX:
        add(12, False)
    return fields, at


def convert(src, dst):
    data = open(src, "rb").read()
    if data[:8] != MAGIC:
        raise ValueError(f"{src}: not a GX dump")
    head = struct.unpack(">14I", data[8:64])
    op_words, vertex_bytes, index_count, blob_bytes = head[3], head[4], head[5], head[6]
    at = 64
    ops = array.array("I", data[at:at + 4 * op_words])
    at += 4 * op_words
    verts = bytearray(data[at:at + vertex_bytes])
    at += vertex_bytes
    indices = array.array("H", data[at:at + 2 * index_count])
    at += 2 * index_count
    blob = data[at:at + blob_bytes]
    if len(blob) != blob_bytes:
        raise ValueError(f"{src}: cut short")
    ops.byteswap()  # now host (little-endian) words
    indices.byteswap()

    swapped = bytearray(len(verts))  # 1 where a float word was swapped already
    draws = bad = 0
    i = 0
    while i < len(ops):
        op, length = ops[i] & 0xFF, ops[i] >> 8
        if op == OP_DRAW:
            layout, stride, voff, vcount = ops[i + 2], ops[i + 3], ops[i + 4], ops[i + 5]
            fields, size = vertex_fields(layout)
            if size != stride:
                bad += 1
            else:
                for v in range(vcount):
                    base = voff + v * stride
                    for off, fsize, is_float in fields:
                        if not is_float:
                            continue
                        for w in range(base + off, base + off + fsize, 4):
                            if not swapped[w]:
                                verts[w:w + 4] = verts[w:w + 4][::-1]
                                swapped[w] = 1
            draws += 1
        i += 1 + length

    with open(dst, "wb") as f:
        f.write(MAGIC)
        f.write(struct.pack("<14I", *head))
        f.write(ops.tobytes())
        f.write(verts)
        f.write(indices.tobytes())
        f.write(blob)
    return draws, bad


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    for src in sys.argv[2:]:
        draws, bad = convert(src, os.path.join(out, os.path.basename(src)))
        print(f"{os.path.basename(src)}: {draws} draws" + (f", {bad} with an unknown layout" if bad else ""))


if __name__ == "__main__":
    main()
