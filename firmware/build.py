"""Build KD9WI Edition v1.0 application payloads from SQ9PD FT-710 V3.2 application payloads."""

import argparse
from hashlib import sha256
import math
import os
from pathlib import Path
import struct
import subprocess
import records
from tempfile import TemporaryDirectory

OUT = Path(__file__).resolve().parent

DISPLAY_BASE = 0x20100000
DISPLAY_METER = 0x2042BC10
MAIN_TELEMETRY = 0xFFFF1300
MAIN_SETTINGS = 0xFFFF1400
EEPROM_READ = 0xFFFB14A4
EEPROM_WRITE = 0xFFFB14ED
# V3.2 adds SX10 (SWAP SPLIT TUNING) at 0x7f60..67, where our V2
# layout and palette used to live. Keep voice at 68 and leave the 80/c0
# button banks alone. The boot hook imports a validated legacy record once.
METER_EEPROM = 0x7F70
VOICE_SETTINGS_EEPROM = 0x7F68
# SQ9PD scratch RAM ends at 0x25cd8. The next stock pointer is 0x25cec.
METER_RAM = 0x25CE0
VOICE_TX_REQUEST = METER_RAM + 6
DEFAULT_LAYOUT = 0x8688

# Preserve the V3.2 E4..E7 trailer (high two SWR bits). Convert the PA_IDD 12-bit ADC sample to
# tenths of an amp: (sample * 550 + 2047) / 4095, with 3.3 V reference,
# a 3 mΩ shunt and 20 V/V INA180 gain. Keep the legacy byte's 25.5 A limit.
# Status 144–145 carry the palette. Status 146–151 carry the layout, temperature,
# RF/SQL assignment and the physical AF and RF/SQL control positions.
TELEMETRY = bytes.fromhex(
    '80fd 6e12 6eef '  # store r5 tag at +3, save caller scratch registers
    'fbfe0e0b02 5cf1 76112602 fb2aff07 4b21 fb2aff0f fc2721 '
    '7551ff 2505 7541ff c77102 '
    # Carry live SWR for our bar alongside SQ9PD's separate 1 s peak.
    # This is the V2 detector conversion with TX and forward-signal guards.
    '6601 fbee6b0b02 58ef 610f 2034 fbee040b02 5cef 61af 2329 '
    'fbeec40f02 ece1 fd723100002041 fd72210000003f fc9711 61a1 2805 6601 09 755164 2b05 754164 '
    'ef7e 436e 71ee4f c3e1 '  # status[140] = live SWR in tenths
    '7eae 05000000 7ebe c7e101 '  # native PO getter, independent of factory meter
    'ef7e 436e 71ee53 fbfee05c02 59f103 76318000 c3e1 59f102 c7e101 '
    '71ee02 59f101 c3e1 58f1 c7e105 '
    'fbfe120b02 5cf1 6841 c7e101 '
    'fbfeb69a00 58f1 c7e102 '
    'fbfea80b02 58f1 c7e103 '
    'fbfee3b401 58f1 c7e104 '
    '6fef 6f12 02'
)


def rx_branch(site, target, opcode=0x04):
    """RX BRA.A or BSR.A, with a displacement relative to the instruction."""
    return bytes([opcode]) + (target - site).to_bytes(3, 'little', signed=True)


def main_settings(voice_keyer=False):
    data = bytearray()
    exits = []

    def emit(hex_bytes):
        data.extend(bytes.fromhex(hex_bytes))

    def immediate(register, value):
        data.extend(bytes([0xfb, register << 4 | 2]) + value.to_bytes(4, 'little'))

    def branch(target, opcode=0x05):
        data.extend(rx_branch(MAIN_SETTINGS + len(data), target, opcode))

    def reject(opcode=0x21):
        exits.append(len(data))
        data.extend((0x3a + (opcode - 0x20), 0, 0))

    def resolve_rejections(target):
        for site in exits:
            data[site + 1:site + 3] = (target - site).to_bytes(2, 'little', signed=True)
        exits.clear()

    def require_comparison(compare, condition):
        # Only EQ and NE have wide conditional branches on RX. Skip a wide
        # unconditional branch when the unsigned comparison succeeds.
        emit(compare + condition + '05')
        exits.append(len(data))
        emit('380000')

    def require_delay(register):
        require_comparison(f'61{0x10 | register:02x}', '22')  # >= 1
        require_comparison(f'75{0x50 | register:02x}3c', '2b')  # <= 60

    def checked_record(scratch, cache, default_value, layout, voice=False):
        immediate(14, scratch)
        if voice:
            emit('58e1 59e201')        # Delay and repeat count are separate bytes.
            require_delay(1)
            require_comparison('755263', '2b')               # Count 0 through 99.
        emit('5ce1 59e201')
        if layout:
            emit('7622b000 7552b0')    # reserved SWR mode
            reject(0x20)
            emit('59e201')
        emit('76228000 755280')        # layout=bit 15 set, palette=bit 15 clear
        reject(0x21 if layout else 0x20)
        emit('ece2 6902 fd78d2ffff 6d02 6902 4712')
        reject()
        good = len(data)
        emit('04000000')
        default = len(data)
        immediate(1, default_value)
        data[good:good + 4] = rx_branch(MAIN_SETTINGS + good, MAIN_SETTINGS + len(data))
        immediate(14, cache)
        emit('d3e1')
        resolve_rejections(default)

    def read_meter():
        immediate(1, METER_EEPROM)
        immediate(2, METER_RAM + 4)
        emit('6683')
        branch(EEPROM_READ)

    def require_meter():
        # r14 points at two little-endian, complement-protected words.
        for layout in (True, False):
            emit('5ce1 59e201')
            if layout:
                emit('7622b000 7552b0')
                reject(0x20)
                emit('59e201')
            emit('76228000 755280')
            reject(0x21 if layout else 0x20)
            emit('ece2 6902 fd78d2ffff 6d02 6902 4712')
            reject()
            if layout:
                emit('71ee04')

    # Replace the native SX10 read call. r6 keeps the original destination
    # (SQ9PD's stack buffer). Preserve real SX10 and unrecognized data.
    boot = MAIN_SETTINGS
    emit('6e69 ef26')
    branch(EEPROM_READ)
    read_meter()
    emit('ef6e')
    require_meter()
    immediate(7, METER_RAM + 4)
    emit('ec78 ed7901 4789')
    not_blank = [len(data)]
    emit('3b0000')                         # unequal words
    emit('6108 200b 7408ffffffff')
    not_blank.append(len(data))
    emit('3b0000')                         # neither all zero nor erased
    # Only copy into a blank slot. Read back before allowing the native
    # SPLIT setting to claim the legacy slot on a future user edit.
    emit('6601')
    branch(0xfffb142b)
    immediate(1, METER_EEPROM)
    emit('ef62 6683')
    branch(EEPROM_WRITE)
    emit('6611')
    branch(0xfffb142b)
    read_meter()
    emit('ec61 ec72 4712')
    reject()
    emit('ed6101 ed7201 4712')
    reject()
    for site in not_blank:
        data[site+1:site+3] = (len(data)-site).to_bytes(2,'little')
    emit('ef7e')
    require_meter()
    # Mark only the temporary SX10 input buffer empty. Never erase V2 EEPROM.
    emit('6601 e361 e76101')
    resolve_rejections(len(data))
    emit('6f69')
    checked_record(METER_RAM + 4, METER_RAM, DEFAULT_LAYOUT, layout=True)
    checked_record(METER_RAM + 8, METER_RAM + 2, 0, layout=False)
    if voice_keyer:
        immediate(1, VOICE_SETTINGS_EEPROM)
        immediate(2, METER_RAM + 8)
        emit('6643')
        branch(EEPROM_READ)
        checked_record(METER_RAM + 8, METER_RAM + 4, 10, layout=False, voice=True)
        immediate(14, VOICE_TX_REQUEST)
        emit('f8e400')
    emit('02')

    # A meter E2 frame has a zero prefix, then a tagged layout and an
    # untagged palette word. The stock E2 handler still receives the frame.
    receive = MAIN_SETTINGS + len(data)
    if voice_keyer:
        for offset, tag in ((1, 0x57), (3, 0x59), (4, 0x52)):
            emit(f'591e{offset:02x} 755e{tag:02x}')
            reject()
        emit('591e02')
        require_delay(14)
        emit('591e05')
        require_comparison('755e63', '2b')
        emit('6e68 ef18 598602 598e05 6c8e 57e6')  # Pack delay and count into r6.
        immediate(14, METER_RAM + 4)
        emit('5ce1 4716')
        unchanged = len(data)
        emit('2000')
        emit('6040 ef61 ef62 fd78d2ffff 6d02 5721 e301 ef02')
        immediate(1, VOICE_SETTINGS_EEPROM)
        emit('6643')
        branch(EEPROM_WRITE)
        immediate(14, METER_RAM + 4)
        emit('d3e6 6240')
        data[unchanged + 1] = len(data) - unchanged
        emit('ef81 6f68')
        # Acknowledge the custom E2 packet without changing the stock E2 flags.
        immediate(14, 0x1B3CC)
        emit('f8e401')
        branch(0xFFF95405, 0x04)
        resolve_rejections(len(data))
        # A Voice-page slot is a transmit request. Keep Yaesu's DVS playback,
        # completion and stop paths, and qualify just the BK-IN query at start.
        for offset, tag in ((1, 0x56), (3, 0x59), (4, 0x52), (5, 0xA5)):
            emit(f'591e{offset:02x} 755e{tag:02x}')
            reject()
        other_packet = exits[:]
        exits.clear()
        emit('591e02')
        require_comparison('611e', '22')
        require_comparison('755e05', '2b')
        for address in (0x20B6B, 0x20B7C):
            immediate(14, address)
            emit('58ee 610e')
            reject()
        emit('6e68 ef18')          # Preserve the receive pointer across native DVS.
        immediate(14, VOICE_TX_REQUEST)
        emit('f8e401 598102')     # Scoped request and one-based DVS slot.
        branch(0xFFFE4211)
        immediate(14, VOICE_TX_REQUEST)
        emit('f8e400 ef81 6f68')
        resolve_rejections(len(data))
        immediate(14, 0x1B3CC)
        emit('f8e401')
        branch(0xFFF95405, 0x04)
        exits.extend(other_packet)
        resolve_rejections(len(data))
    emit('591e01 610e')
    reject()
    emit('591e03 efe2 76228000 755280')
    reject()
    emit('efe2 76223000 755230')
    reject(0x20)
    emit('591e05 762e8000 755e80')
    reject(0x20)
    emit('6e68 ef18 598602 598e03 6c8e 57e6 598704 598e05 6c8e 57e7')
    immediate(14, METER_RAM)
    emit('ece2 ef71 6d01 5761 4712')
    skip_same = len(data)
    emit('2000')
    emit('6080')                        # two checksum-protected records on stack
    emit('ef61 ef62 fd78d2ffff 6d02 5721')
    emit('e301 ef71 ef72 fd78d2ffff 6d02 5721 a009 ef02')
    immediate(1, METER_EEPROM)
    emit('6683')
    branch(EEPROM_WRITE)
    immediate(14, METER_RAM)
    emit('ef71 6d01 5761 e3e1 6280')
    data[skip_same + 1] = len(data) - skip_same
    emit('ef81 6f68')                   # restore input pointer and saved regs
    resolve_rejections(len(data))
    branch(0xFFF95BF4)                  # original E2 handler
    branch(0xFFF95405, 0x04)            # return to dispatcher, which acknowledges E2
    voice_bk_in = MAIN_SETTINGS + len(data)
    if voice_keyer:
        immediate(14, VOICE_TX_REQUEST)
        emit('58ee 611e 2105 6611 02')
        branch(0xFFFB521A, 0x04)
    return boot, receive, voice_bk_in, bytes(data)


def voice_telemetry():
    # Bytes 142 and 143 are reserved in the common status block. Keep the
    # palette at 144 and 145. Both reports stay stable while idle so the native
    # change detector leaves the serial link free for panel input.
    palette_base = bytes.fromhex('71ee53 fbfee05c02')
    voice_base = bytes.fromhex('71ee51 fbfee05c02')
    voice_fields = bytes.fromhex('59f104 76314000 c3e1 59f105 76318000 c7e101')
    if TELEMETRY.count(palette_base) != 1:
        raise ValueError('Unexpected status offset for voice settings')
    return TELEMETRY.replace(palette_base, voice_base + voice_fields + bytes.fromhex('71ee02'))


def patch_main(image, voice_keyer=False):
    spans = records.srec_parse(image)
    old = records.flat(image)
    boot, receive, voice_bk_in, settings = main_settings(voice_keyer)
    telemetry = voice_telemetry() if voice_keyer else TELEMETRY
    # The V3.2 VDD routine from the calibration lookup through its result
    # store is unmodified. Verify the averaged RM8 input and 13.8 V scaling.
    voltage = bytes.fromhex('fbea4f46 59e218 6102 1c 7542d2 fbee432001 58e1 76118a00 '
                            'ef23 6813 4b31 fc2721 7551ff 2b05 7541ff 8079')
    at = 0xfffeea7e - records.MAIN_FLASH
    if old[at:at+len(voltage)] != voltage:
        raise ValueError('SQ9PD V3.2 VDD calculation changed')
    # The final MOV.B and RTS together are only three bytes. Hook the
    # preceding IDD copy too. Preserve the custom ADC-to-amperes conversion.
    call = telemetry.index(bytes.fromhex('7eae 05000000 7ebe')) + 2
    telemetry = telemetry[:call] + rx_branch(MAIN_TELEMETRY + call, 0xfffb6e6a, 5) + telemetry[call+4:]
    hooks = ((0xfffeeaae, 'c4e70280fd02', rx_branch(0xfffeeaae, MAIN_TELEMETRY) + b'\x03\x03'),
             (0xffff1064, '054004fc', rx_branch(0xffff1064, boot, 0x05)),
             (0xfff953b8, '393c082e4a', rx_branch(0xfff953b8, receive) + b'\x03'))
    if voice_keyer:
        hooks += ((0xfffe4306, '05140ffd', rx_branch(0xfffe4306, voice_bk_in, 0x05)),)
    # The normal MAIN -> DISPLAY status task polls SCI1 TEND. During a gap
    # before the TXI handler runs, TEND may be high with bytes still unsent.
    # Don't let an E8 stop ACK replace the tail of the current packet.
    # Only wrap this one call. No busy-wait and no changes to the updater,
    # the UART driver, the interrupt handler, or the other TEND callers.
    guard = MAIN_SETTINGS + len(settings)
    pending = bytes.fromhex('fbee0ab601 5ce1 6101 2005 6601 02')
    settings += pending + rx_branch(guard + len(pending), 0xfffb176b)
    hooks += ((0xfff94e52, '0519c901', rx_branch(0xfff94e52, guard, 0x05)),)
    patches = {}
    for site, original, patch in hooks:
        start = site - records.MAIN_FLASH
        if old[start:start + len(patch)] != bytes.fromhex(original):
            raise ValueError(f'Unexpected MAIN instructions at {site:#x}')
        patches.update((site + i, byte) for i, byte in enumerate(patch))
    changed = records.srec_patch(image, patches)
    lines = changed.split(b'\r\n')
    appendices = [(MAIN_TELEMETRY, telemetry), (MAIN_SETTINGS, settings)]
    if not MAIN_TELEMETRY + len(telemetry) <= MAIN_SETTINGS < MAIN_SETTINGS + len(settings) <= 0xffffff00:
        raise ValueError('MAIN additions exceed the available space')
    for start, appendix in appendices:
        if any(addr < start + len(appendix) and addr + len(data) > start for addr, data in spans):
            raise ValueError(f'MAIN appendix overlaps stored data at {start:#x}')
        insertion = next(i for i, line in enumerate(lines)
                         if line.startswith(b'S3') and int(line[4:12], 16) > start)
        lines[insertion:insertion] = [records.srec_line(3, start + i, appendix[i:i + 16])
                                      for i in range(0, len(appendix), 16)]
    return b'\r\n'.join(lines)


def celsius_table():
    """Nominal TH4001 temperature from schematic PA-1 and Panasonic's B25/50."""
    values = []
    for sample in range(256):
        adc_voltage = (sample * 16 + 7.5) * 3.3 / 4095
        junction = adc_voltage * (1200 + 5600) / 5600
        load = 2200 * junction / (5 - junction)
        conductance = 1 / load - 1 / (1200 + 5600)
        if conductance <= 0:
            values.append(127)
            continue
        resistance = 1 / conductance
        kelvin = 1 / (1 / 298.15 + math.log(resistance / 10000) / 4250)
        celsius = round(kelvin - 273.15)
        values.append(celsius if -40 <= celsius <= 125 else 127)
    lines = [', '.join(map(str, values[i:i+16])) for i in range(0, len(values), 16)]
    return 'static const int8_t thermistor_celsius[256] = {\n' + ',\n'.join(lines) + '\n};\n'


def compiled_meter(voice_keyer=False):
    zig = os.environ.get('FT710_METER_ZIG', 'zig')
    with TemporaryDirectory(prefix='ft710-meter-') as folder:
        elf = Path(folder) / 'meter.elf'
        (Path(folder) / 'meter_temperature.h').write_text(celsius_table(), encoding='ascii')
        feature_flags = ['-DFT710_VOICE_KEYER'] if voice_keyer else []
        subprocess.run([zig, 'cc', '-target', 'arm-freestanding-eabi', '-mcpu=cortex_a9', '-marm',
                        '-Oz', '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
                        '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-nostdlib',
                        *feature_flags,
                        '-Wl,--build-id=none', '-Wl,-e,meter_entry', f'-Wl,-T,{OUT / "meter.ld"}', '-I', folder,
                        '-o', str(elf),
                        str(OUT / 'meter.c')], check=True)
        linked = elf.read_bytes()
        entry, table = struct.unpack_from('<II', linked, 24)
        entsize, count = struct.unpack_from('<HH', linked, 42)
        if entry != DISPLAY_METER:
            raise ValueError(f'Unexpected meter entry {entry:#x}')
        # Extract the compiler's load segments at their link addresses. The
        # DISPLAY loader reads a flat image, including zero-initialized data.
        image = bytearray()
        for i in range(count):
            kind, offset, address, _, file_size, mem_size, _, _ = struct.unpack_from('<8I', linked, table + i * entsize)
            if kind != 1 or address < DISPLAY_METER:
                continue
            gap = address - DISPLAY_METER - len(image)
            if gap < 0 or file_size > mem_size or offset + file_size > len(linked):
                raise ValueError('Invalid meter load segment')
            image.extend(bytes(gap) + linked[offset:offset + file_size] + bytes(mem_size - file_size))
        if not image or len(image) > 0x8000:
            raise ValueError('Unexpected meter payload size')
        return image


def patch_display(image, voice_keyer=False):
    bits = bytearray(image)
    if DISPLAY_BASE + len(bits) != DISPLAY_METER:
        raise ValueError('Unexpected end of DISPLAY app')
    def arm_branch(site, target, link=True):
        opcode = 0xeb000000 if link else 0xea000000
        offset = target - site - 8
        if offset % 4 or not -(1 << 25) <= offset < (1 << 25):
            raise ValueError(f'Invalid ARM branch from {site:#x} to {target:#x}')
        return (opcode | ((offset // 4) & 0xffffff)).to_bytes(4, 'little')
    for addr, original, patch in ((0x201304DC, '761100eb', arm_branch(0x201304DC, DISPLAY_METER)),
                                  (0x20129100, '91ffffeb', arm_branch(0x20129100, DISPLAY_METER + 4)),
                                  (0x20120DE0, '98ec00ea', arm_branch(0x20120DE0, DISPLAY_METER + 8, False)),
                                  (0x201150F8, 'f0472de9', arm_branch(0x201150F8, DISPLAY_METER + 12, False)),
                                  (0x20115780, 'f0472de9', arm_branch(0x20115780, DISPLAY_METER + 16, False)),
                                  (0x20134DA0, 'ca0200eb', arm_branch(0x20134DA0, DISPLAY_METER + 20)),
                                  (0x20134DBC, 'c30200eb', arm_branch(0x20134DBC, DISPLAY_METER + 20))):
        offset = addr - DISPLAY_BASE
        if bits[offset:offset + 4] != bytes.fromhex(original):
            raise ValueError(f'Unexpected DISPLAY drawing call at {addr:#x}')
        bits[offset:offset + 4] = patch
    if voice_keyer:
        for site, original, entry, link in ((0x20124A28, '9dffffeb', 24, True),
                                             (0x20120E9C, '4bcf8fe2', 28, False),
                                             (0x20113294, 'f0402de9', 32, False),
                                             (0x2036DC50, '2f0303e3', 36, True),
                                             (0x2036D9E4, 'f04f2de9', 40, False),
                                             (0x201069FC, 'e12f01eb', 44, True),
                                             (0x20106CA8, '362f01eb', 52, True),
                                             (0x20106D24, '172f01eb', 52, True)):
            offset = site - DISPLAY_BASE
            if bits[offset:offset + 4] != bytes.fromhex(original):
                raise ValueError(f'Unexpected DISPLAY voice keyer instruction at {site:#x}')
            bits[offset:offset + 4] = arm_branch(site, DISPLAY_METER + entry, link)
    bits.extend(compiled_meter(voice_keyer))
    return bits



# Pin both sides of the build. These are payload hashes, distinct from SFL hashes.
COMPONENTS = [
    ('main.srec', patch_main,
     '70228fcdce1e2c60c25966f21409c1d0f64b70ca8713431956f2b9f991dff8e5',
     'c07f325d08be3ca6bd0f637e6d140e174b1d6bb9938db23fdedd9225612d9686'),
    ('display.bin', patch_display,
     'f76cf61c337b92f8460bd112ced30e7c75d2d071bc6acb7d4c4bb48ddc7c7ce2',
     'de75e6428b6924ae9b42ef2659b0e407729da42bb6a77d3e5775e2f2d1d456fd'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('base', type=Path, help='SQ9PD V3.2 payload directory')
    parser.add_argument('output', type=Path, help='New directory for KD9WI Edition v1.0 payloads')
    args = parser.parse_args()
    prepared = {}
    for name, transform, before, after in COMPONENTS:
        original = (args.base / name).read_bytes()
        if sha256(original).hexdigest() != before:
            raise ValueError(f'Unexpected SQ9PD V3.2 input {name}')
        output = transform(original, voice_keyer=True)
        if sha256(output).hexdigest() != after:
            raise ValueError(f'Unexpected KD9WI Edition v1.0 payload {name}. Check compiler version and source.')
        prepared[name] = output
    args.output.mkdir(parents=True, exist_ok=False)
    for name, data in prepared.items():
        (args.output / name).write_bytes(data)
        print(sha256(data).hexdigest(), name)


if __name__ == '__main__':
    main()
