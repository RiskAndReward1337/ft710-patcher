// Only the two fixed firmware entries are read. No user path is ever extracted.
const crcTable = Uint32Array.from({ length: 256 }, (_, value) => {
  for (let bit = 0; bit < 8; bit++) value = (value >>> 1) ^ ((value & 1) ? 0xedb88320 : 0);
  return value;
});

function crc32(bytes) {
  let crc = 0xffffffff;
  for (const byte of bytes) crc = crcTable[(crc ^ byte) & 255] ^ (crc >>> 8);
  return (crc ^ 0xffffffff) >>> 0;
}

export async function inflate(input, format, size) {
  const stream = new Blob([input]).stream().pipeThrough(new DecompressionStream(format));
  const output = new Uint8Array(size);
  let offset = 0;
  for await (const chunk of stream) {
    if (offset + chunk.length > size) throw new Error("Expanded data exceeds the expected size.");
    output.set(chunk, offset);
    offset += chunk.length;
  }
  if (offset !== size) throw new Error("Incomplete compressed data.");
  return output;
}

export async function readBundle(bytes, files) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const u32 = index => view.getUint32(index, true);
  const u16 = index => view.getUint16(index, true);
  function check(ok) {
    if (!ok) throw new Error("Invalid or unsupported archive. Select the two original SFL files instead.");
  }
  let end = bytes.length - 22;
  const limit = Math.max(0, end - 65535);
  while (end >= limit && (u32(end) !== 0x06054b50 || end + 22 + u16(end + 20) !== bytes.length)) end--;
  check(end >= limit && !u32(end + 4));
  const count = u16(end + 10);
  let offset = u32(end + 16);
  check(count === u16(end + 8) && count <= 256 && offset + u32(end + 12) === end);
  const start = offset;
  const found = new Map();
  const decoder = new TextDecoder();
  for (let i = 0; i < count; i++) {
    const at = offset;
    check(at + 46 <= end && u32(at) === 0x02014b50);
    const nameSize = u16(at + 28);
    offset = at + 46 + nameSize + u16(at + 30) + u16(at + 32);
    check(offset <= end);
    const name = decoder.decode(bytes.subarray(at + 46, at + 46 + nameSize));
    const entry = files.find(file => file.name === name.split(/[\\/]/).pop().toUpperCase());
    if (!entry) continue;
    const method = u16(at + 10);
    const length = u32(at + 20);
    const base = u32(at + 42);
    check(!found.has(entry) && !(u16(at + 8) & 1) && (method === 0 || method === 8));
    check(base + 30 <= start && u32(base) === 0x04034b50 && u16(base + 8) === method);
    check(u16(base + 6) === u16(at + 8) && u16(base + 26) === nameSize);
    const pos = base + 30 + nameSize + u16(base + 28);
    check(pos + length <= start && decoder.decode(bytes.subarray(base + 30, base + 30 + nameSize)) === name);
    const expected = u32(at + 24);
    if (expected !== entry.inputSize) throw new Error(entry.component + " has the wrong size. Use the original February 2024 firmware.");
    const data = bytes.subarray(pos, pos + length);
    const raw = method === 8 ? await inflate(data, "deflate-raw", expected) : data;
    check(raw.length === expected && crc32(raw) === u32(at + 16));
    found.set(entry, raw);
  }
  check(offset === end);
  if (found.size !== files.length) throw new Error("This ZIP needs both original FT-710 files. Try extracting them first.");
  return files.map(file => found.get(file));
}

// A stored ZIP is deterministic across browser compression libraries.
export function updateZip(files, buffers) {
  const local = [], central = [];
  let size = 0, directorySize = 0;
  for (const [i, file] of files.entries()) {
    const name = new TextEncoder().encode("FT-710/" + file.name);
    const body = buffers[i];
    if (body.length !== file.size) throw new Error("Unexpected update size.");
    const h = new DataView(new ArrayBuffer(30));
    h.setUint32(0, 0x04034b50, true);
    h.setUint16(4, 20, true);
    h.setUint16(12, ((2026 - 1980) << 9) | (12 << 5) | 17, true);
    h.setUint32(14, crc32(body), true);
    h.setUint32(18, body.length, true);
    h.setUint32(22, body.length, true);
    h.setUint16(26, name.length, true);
    local.push(h, name, body);
    const c = new DataView(new ArrayBuffer(46));
    c.setUint32(0, 0x02014b50, true);
    c.setUint16(4, 20, true);
    new Uint8Array(c.buffer, 6, 26).set(new Uint8Array(h.buffer, 4, 26));
    c.setUint32(38, 0x20, true);
    c.setUint32(42, size, true);
    central.push(c, name);
    size += h.byteLength + name.length + body.length;
    directorySize += c.byteLength + name.length;
  }
  const end = new DataView(new ArrayBuffer(22));
  end.setUint32(0, 0x06054b50, true);
  end.setUint16(8, files.length, true);
  end.setUint16(10, files.length, true);
  end.setUint32(12, directorySize, true);
  end.setUint32(16, size, true);
  return new Blob([...local, ...central, end], { type: "application/zip" });
}
