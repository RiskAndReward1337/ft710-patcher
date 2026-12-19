"""Small S3 record editor for the FT-710 MAIN application payload."""
MAIN_FLASH = 0xFFF80000

def srec_parse(text):
    result = []
    for line in text.splitlines():
        if not line:
            continue
        data = bytes.fromhex(line[2:].decode('ascii'))
        if data[0] != len(data)-1 or sum(data) % 256 != 255:
            raise ValueError("Invalid S-record")
        if line.startswith(b'S3'):
            result.append((int.from_bytes(data[1:5], "big"), data[5:-1]))
        elif line[:2] not in (b'S0', b'S7'):
            raise ValueError("Unsupported record type")
    return result

def flat(text):
    flash = bytearray([255]) * (2**32 - MAIN_FLASH)
    for addr, payload in srec_parse(text):
        if addr >= MAIN_FLASH:
            offset = addr - MAIN_FLASH
            if offset + len(payload) > len(flash):
                raise ValueError("Record outside code flash")
            flash[offset:offset+len(payload)] = payload
    return flash

def srec_line(kind, addr, data):
    if kind != 3:
        raise ValueError("Expected an S3 record")
    body = bytes([len(data)+5]) + addr.to_bytes(4, "big") + data
    return b"S3" + (body + bytes([255-sum(body)%256])).hex().upper().encode("ascii")

def srec_patch(text, edits):
    rows = text.split(b"\r\n")
    pending = dict(edits)
    for i, line in enumerate(rows):
        if not line.startswith(b"S3"):
            continue
        address = int(line[4:12], 16)
        data = bytearray.fromhex(line[12:-2].decode("ascii"))
        changed = False
        for j in range(len(data)):
            if address+j in pending:
                data[j] = pending.pop(address+j)
                changed = True
        if changed:
            rows[i] = srec_line(3, address, data)
    if pending:
        raise ValueError("An edit points outside the input records")
    return b"\r\n".join(rows)
