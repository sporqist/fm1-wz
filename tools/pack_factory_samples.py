# SPDX-License-Identifier: GPL-3.0-only
"""Losslessly pack the headphone build's factory ADPCM into independently seekable 64-byte blocks."""
import heapq
import re
from collections import Counter
from pathlib import Path

BLOCK = 64
ESC = 256
LOOKUP_BITS = 9


def residuals(block):
    previous = 0
    for byte in block:
        # Positive and negative halves of a tonal waveform have similar ADPCM codes.
        yield byte ^ (0x88 if previous & 128 else 0)
        previous = byte


def codebook(counts, n):
    if not counts:
        return None
    common = counts.most_common(n)
    leaves = [(freq, (byte,)) for byte, freq in common]
    leaves.append((max(1, counts.total() - sum(f for _, f in common)), (ESC,)))
    queue = leaves.copy()
    heapq.heapify(queue)
    lengths = Counter()
    while len(queue) > 1:
        f, left = heapq.heappop(queue)
        g, right = heapq.heappop(queue)
        lengths.update(left + right)
        heapq.heappush(queue, (f + g, left + right))
    if max(lengths.values()) > LOOKUP_BITS:
        # Binary package-merge gives the minimum-cost length-limited Huffman
        # code. Every symbol, including escape, must fit in a 16-bit window
        # even when its first bit is the last bit of the leading byte.
        leaves.sort()
        level = leaves
        for _ in range(1, LOOKUP_BITS):
            packages = [(fa + fb, a + b) for (fa, a), (fb, b) in zip(level[::2], level[1::2])]
            level = sorted(leaves + packages)
        lengths.clear()
        for _, symbols in level[:2 * (len(leaves) - 1)]:
            lengths.update(symbols)
    codes = {}
    code = previous = 0
    for byte, bits in sorted(lengths.items(), key=lambda item: (item[1], item[0])):
        code <<= bits - previous
        codes[byte] = code, bits
        code += 1
        previous = bits
    return codes


def encode(block, codes):
    bits = size = 0
    for byte in residuals(block):
        code, width = codes.get(byte, codes[ESC])
        if byte not in codes:
            code = (code << 8) | byte
            width += 8
        bits = (bits << width) | code
        size += width
    if size >= BLOCK * 8 - 7:
        return block
    pad = -size % 8
    return (bits << pad).to_bytes((size + pad) // 8, "big")


def directory_size(blocks):
    entries = blocks + 1
    return entries + (entries + 3) // 4


def make_zone(data, codes, model):
    blocks = [encode(data[i:i+BLOCK].ljust(BLOCK, b"\0"), codes) for i in range(0, len(data), BLOCK)]
    offsets = bytearray()
    position = 1 + directory_size(len(blocks))
    if position + sum(map(len, blocks)) > 65535:
        return data
    for i, block in enumerate([*blocks, b""]):
        # Four starts span at most 192 bytes; the low byte wraps at most once.
        if i % 4 == 0:
            offsets.append(position >> 8)
        offsets.append(position & 255)
        position += len(block)
    # Two accessible lookahead bytes at the end of the last coded block.
    return bytes([model]) + offsets + b"".join(blocks) + b"\0\0"


def array(data):
    return "\n".join("    " + ",".join(map(str, data[i:i+32])) + "," for i in range(0, len(data), 32))


def table_size(codes):
    # Eight uint16 thresholds, nine byte biases, escape rank, symbol offset
    # and the variable-sized alphabet. Include the escape placeholder.
    return 28 + len(codes)


def canonical_table(codes, base):
    # Canonical ordering makes every width a contiguous interval. The
    # boundary is the first 9-bit lookahead belonging to a longer code.
    limits, biases, alphabet = [], [], []
    end = 0
    for width in range(1, LOOKUP_BITS + 1):
        start = end << 1
        biases.append((len(alphabet) - start) & 255)
        group = sorted((code, symbol) for symbol, (code, bits) in codes.items() if bits == width)
        end = start + len(group)
        assert [code for code, _ in group] == list(range(start, end))
        limits.append(end << (LOOKUP_BITS - width))
        alphabet.extend(symbol for _, symbol in group)
    assert limits[-1] == 512 and len(alphabet) <= 256 and base <= 65535
    row = "{{%s},{%s},%d,%d}" % (",".join(map(str, limits[:-1])), ",".join(map(str, biases)),
                                  alphabet.index(ESC), base)
    return row, [byte & 255 for byte in alphabet]


def pack(source, dest):
    text = Path(source).read_text()
    match = re.search(r"static const uint8_t SMP_DATA\[\d+\] = \{(.*?)\};", text, re.S)
    original = bytes(map(int, re.findall(r"\d+", match[1])))
    zones = re.search(r"SMP_ZONES\[\] = \{(.*?)\n\};", text, re.S)
    row = r"(\{)(\d+)(,\s*(\d+),)"
    sizes = {}
    for _, pos, _, count in re.findall(row, zones[1]):
        start, length = int(pos), (int(count) + 1) // 2
        sizes[start] = max(sizes.get(start, 0), length)
    samples = [original[pos:pos+n] for pos, n in sizes.items()]
    stats = [[Counter(residuals(data[i:i+BLOCK].ljust(BLOCK, b"\0"))) for i in range(0, len(data), BLOCK)]
             for data in samples]
    candidates = []
    for blocks in [*stats, [b for zone in stats for b in zone]]:
        counts = sum(blocks, Counter())
        # Sampling alphabet sizes keeps the build bounded even for noisier
        # samples with nearly all 256 possible byte values.
        for n in (4, 8, 12, 16, 24, 32, 40, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208, 224, 240, 255):
            codes = codebook(counts, n)
            if codes and codes not in candidates:
                candidates.append(codes)
            if n >= len(counts):
                break
    # Select shared tables by net flash savings, including block directories and decode tables.
    best = list(map(len, samples))
    choices = [None] * len(samples)
    models = []
    for codes in candidates:
        esc = codes[ESC][1] + 8
        lengths = [codes[x][1] if x in codes else esc for x in range(256)]
        costs = []
        for blocks in stats:
            payload = sum(min(BLOCK, (sum(f * lengths[x] for x, f in block.items()) + 7) // 8) for block in blocks)
            costs.append(payload + directory_size(len(blocks)) + 3)
        models.append((codes, costs))
    selected = []
    while models:
        gain, index = max((sum(max(0, old-new) for old, new in zip(best, costs)) - table_size(codes), i)
                          for i, (codes, costs) in enumerate(models))
        if gain <= 0:
            break
        codes, costs = models.pop(index)
        for i, cost in enumerate(costs):
            if cost < best[i]:
                choices[i], best[i] = len(selected), cost
        selected.append(codes)
    payload = bytearray()
    positions = {}
    packed_start = 0
    for compressed in (False, True):
        if compressed:
            packed_start = len(payload)
        for pos, data, model in zip(sizes, samples, choices):
            if (model is not None) != compressed:
                continue
            positions[pos] = len(payload)
            encoded = make_zone(data, selected[model], model) if compressed else data
            if compressed and len(encoded) >= len(data):
                raise ValueError("invalid or oversized packed sample")
            payload.extend(encoded)
    if not selected:
        Path(dest).write_text(text)
        return
    tables, symbols = [], []
    for codes in selected:
        entry, alphabet = canonical_table(codes, len(symbols))
        tables.append(entry)
        symbols.extend(alphabet)
    new_zones = re.sub(row, lambda m: "{" + str(positions[int(m[2])]) + m[3], zones[1])
    text = text[:zones.start(1)] + new_zones + text[zones.end(1):]
    header = (f"#define SMP_PACKED_START {packed_start}u\n"
              "typedef struct { uint16_t limit[8]; uint8_t bias[9], escape; uint16_t base; } smp_code_t;\n"
              "static const smp_code_t SMP_CODES[] = {\n" + ",\n".join(tables) + "\n};\n"
              f"static const uint8_t SMP_SYMBOLS[] = {{\n{array(symbols)}\n}};\n"
              f"static const uint8_t SMP_DATA[{len(payload)}] = {{\n{array(payload)}\n}};")
    Path(dest).write_text(text[:match.start()] + header + text[match.end():])
    print(f"Factory ADPCM: {len(original)} bytes into {len(payload) + sum(map(table_size, selected))} bytes with {len(selected)} tables")


if __name__ == "__main__":
    import sys
    pack(*sys.argv[1:])
