# FT-710 KD9WI Edition

[Open the browser patcher](https://riskandreward1337.github.io/ft710-patcher/) · [Read the illustrated guide](https://riskandreward1337.github.io/ft710-patcher/FT-710-KD9WI-Guide.pdf)

FT-710 KD9WI Edition v1.0 adds a four-row meter and a voice keyer to **[SQ9PD’s FT-710 Mod V3.2](https://sq9pd.pl/ft-710)**. The meter design was inspired by **[WG3U’s FTX-1 Workshop](https://github.com/WG3U/ftx1-workshop)**. The PDF begins with five new pages for the KD9WI Edition and includes SQ9PD’s original English manual with permission.

This unofficial firmware has been tested by the project owner on a Yaesu FT-710. A failed update can make the radio unusable. The base mod extends the transmit range. Use only frequencies and modes you are authorized to transmit on. Software testing cannot guarantee safe hardware programming or physical TX release.

## Create an update

1. Download the original February 2024 package from [Yaesu](https://www.yaesu.com/product-detail.aspx?CatName=HF+Transceiver+-+Amplifier&Model=FT-710). Keep your originals. Make backups using MENU SAVE and MEM LIST SAVE.
2. Open the patcher. Select that ZIP or the two original MAIN V01-12 and DISPLAY V01-08 SFL files. Everything runs in the browser. Selected files stay on your device.
3. Download the verified ZIP and extract it on the computer. Put the two SFL files in the top-level `FT-710` folder on a card formatted by the radio. Keep message and backup folders. Store other firmware files elsewhere.
4. Follow the paired installation instructions on page 2 of the guide. **Select MAIN and DISPLAY together in a single update.** Leave DSP and SDR unchecked. Maintain power until automatic shutdown.

## Quick controls

| Function | Where to go |
| --- | --- |
| Switch meter views | Hold the meter for about half a second |
| Choose rows, receive behavior and temperature | FUNC → DISPLAY SETTING → METER → CUSTOM METER |
| Change colors | CUSTOM METER → COLORS → SAVE |
| Record a message | In a voice mode, FUNC → MESSAGE → MEM → slot 1–5. Use mic PTT to record |
| Play or repeat | From the home screen in USB or LSB, tap PAGE to 4/4. Tap a recorded MSG to transmit once or hold it for half a second to loop |
| Stop or cancel | Tap the active MSG, press STEP/MCH or briefly press mic PTT. Confirm return to receive |
| Set the RX delay and repeat count | FUNC → OPERATION SETTING → VOICE KEYER → SAVE |

PAGE 4 buttons **transmit even with BK-IN off**. For a local preview, use the original MESSAGE menu with BK-IN off. The repeat count is the number of *extra* plays. For example, a count of 1 plays the message twice.

## Verification

The version numbers on the radio do not identify the patch. Verify the individual extracted files using SHA-256.

| File | KD9WI Edition v1.0 SHA-256 |
| --- | --- |
| `FT-710_MAIN_V0112.SFL` | `4e45001f07f624ec84fb241b84e3d0d10c826aeb8be888d2a7a82832462f410e` |
| `FT-710_DISPLAY_V0108.SFL` | `29db30f7284273248bc3130bd9db301eecd11018754712e779092fb75c54bb0e` |

## Source

- `docs/` is the static GitHub Pages site. Browser code verifies the original file hashes, checks the downloaded patch data, applies the differences in memory and verifies both resulting files. The ZIP contains precisely two entries. The site has no analytics, third-party scripts or upload endpoint.
- `firmware/` contains the MAIN changes, DISPLAY sources and [build notes](firmware/README.md). Original firmware and completed radio images are not distributed here.
- `tests/browser.py` checks the browser flow against a user-supplied Yaesu ZIP. It exercises ZIP input, separate files, incorrect inputs, failed patch downloads, mobile layout and both output hashes.

For local use, run `python -m http.server 8000 --bind 127.0.0.1 --directory docs` and open `http://127.0.0.1:8000/`. The patcher needs a current browser with Web Crypto and DecompressionStream. The browser tests require Python, Playwright and a local Chrome installation.

```sh
python -m pip install playwright
python tests/browser.py /path/to/FT-710_Firmware_updata_202402.zip
```
