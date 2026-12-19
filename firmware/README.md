# Building the KD9WI Edition v1.0 additions

The browser uses precomputed, hash-pinned differences. **Use original Yaesu files in the browser.** The developer build below starts at a different step, after SQ9PD V3.2 has been applied.

## Application payloads

The custom changes are specific to [SQ9PD V3.2](https://sq9pd.pl/ft-710), build `b-f2ac143ca7`. Supply the two application payloads from that base, in their normal unwrapped form. Obtaining those payloads and wrapping new SFL files are separate from this source build. This directory contains neither the base applications nor a radio programmer.

| Input filename | Required content |
| --- | --- |
| `main.srec` | MAIN V01-12 Motorola S-record text, original CRLF line endings |
| `display.bin` | DISPLAY V01-08 application, linked at `0x20100000` |

Run from the repository root with Python 3.12 and Zig 0.15.2 on PATH. Set `FT710_METER_ZIG` to the Zig executable if needed. The destination must be new.

```sh
python firmware/build.py /path/to/sq9pd-payloads /path/to/new-output
```

The build checks both base hashes. It compiles the display code for Cortex-A9, assembles the MAIN additions, validates expected instructions and requires both output payloads to match the tested KD9WI Edition v1.0 hashes. The resulting payloads are for build verification. Never place raw payloads on an update card.

- `build.py` includes the MAIN firmware edits, button/status transport, serial transmit queue guard, display hooks, control settings and temperature conversion.
- `records.py` handles MAIN S3 records and checksums.
- `meter.c` and `meter.ld` contain the display renderer, meter controls and layout.
- `voice_keyer.inc` and `voice_guard.inc` contain the message page, settings and repeat control, recording checks and stall handling.

## Regenerating browser assets

Use a directory of original Yaesu SFL files and a directory of verified KD9WI Edition v1.0 SFL files. Keep both input folders outside this repository.

```sh
python firmware/make_deltas.py /path/to/yaesu-sfl /path/to/custom-sfl docs
```

The generator verifies each complete SFL by SHA-256. It stores gzip-compressed byte differences and a release manifest. Hashes in `docs/release.js` pin the source, patch and output independently. A filename or version match alone is insufficient. Different gzip implementations may produce different compressed hashes without changing the resulting images. Always rerun the browser test on the final assets.
