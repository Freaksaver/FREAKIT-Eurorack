# FREAKIT Eurorack 1.0.5 BETA

[Download](https://www.freaksaver.cz/pages/freakit) · [Report a bug or suggest an idea](https://github.com/Freaksaver/FREAKIT-Eurorack/issues) · [Firmware Manual](https://www.freaksaver.cz/pages/freakit?view=firmware-manual) · [Parameter Guide](https://www.freaksaver.cz/pages/freakit?view=parameter-guide)

## Freakit Editor

A standalone Mac editor for creating, previewing and organizing kits and sounds. Compatible with both original LXR and FREAKIT firmware.

[Download for Mac](https://www.freaksaver.cz/pages/freakit#editor) · [Editor Manual](https://www.freaksaver.cz/pages/freakit?view=editor-manual)

If you enjoy FREAKIT, you can [buy me a coffee on Ko-fi](https://ko-fi.com/freaksaver).

## Install on the LXR DRUM Eurorack

1. Back up your original SD card. Unzip the firmware download.
2. Copy the contents of `SD_CARD` to the root of an empty FAT32 card.
3. With the module off, insert the card. Hold **DATA** while powering on. Release at **LXR Updater**.
4. Keep the module powered on and the card inserted until **Update OK!** appears.
5. Restart if prompted. Check for `1.0.5 BETA` on startup.

## Restore the original firmware

1. Restore your original SD card contents from your backup to an empty FAT32 card.
2. Remove any older `LXRE*.img` files from the card. Download the [original Erica Synths Eurorack firmware](https://www.ericasynths.lv/news/lxr-module-15) and copy its `.img` file to the root of the card.
3. Follow steps 3–4 above. Restart if prompted and check the original firmware version on startup.

## Build from source

Use Arm GNU 15.3.Rel2, CMake 3.21+, Ninja and Python 3. Set ARM_TOOLCHAIN_DIR to the compiler bin directory. Run `python3 -B build.py build --standard` from this folder.
