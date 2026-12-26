# FREAKIT Eurorack 1.0.1 Public Beta 4

For the Erica Synths LXR DRUM Eurorack module (STM32F765VG). This independent firmware by Adam Vandal / Freaksaver adds six AV instruments, SD sample streaming, two Send FX buses, Master FX, ducking and seven scenes per kit.

The slot number selects the kit or preset. The module displays the name saved inside the file. Renaming 023-DEEP.CMP to 023-BOOM.CMP in Finder keeps Deep Kick on the display. Saving with the same name preserves the filename. Changing the name on the module generates a new abbreviation. P023.CMP and older hashed folders still load. Keep TYPE.ID in place. If two files occupy a slot, move one to a free number before saving.

## Prepare the card

FREAKIT is experimental firmware. Install and use it at your own risk. If you rely on your module for live performances, recording sessions or other important work, please test it thoroughly before using it.

1. Back up everything on your original SD card.
2. Unzip the FREAKIT firmware download.
3. Open `SD_CARD`. Copy its contents to an empty FAT32 SD card.

Copy the three folders and the update file directly onto the card.

- `PROJ00` · Original LXR Eurorack kits and a FREAKIT kit.
- `FKPRESET` · Empty folder for sound and Send FX presets. Keep your existing presets when updating.
- `SAMPLES` · Add your WAV samples here.
- `LXRE_FREAKIT_Eurorack_1.0.1_Public_Beta_4.img` · FREAKIT firmware update.

## Install on the module

1. Turn the module off and insert the card.
2. Hold **DATA** while turning it on. Release at **LXR Updater**.
3. Keep the power on and the card inserted until **Update OK!** appears.
4. Restart if prompted. Look for `FREAKIT Eurorack` and `1.0.1 Public B4`.

## Return to the original firmware

1. Download the official Eurorack firmware.
2. Copy just the official update file to a separate empty FAT32 card.
3. Repeat the installation steps. Check the original version on startup.
4. Turn the module off. Insert your original card or restore your backup.

The original firmware cannot load kits saved by FREAKIT. Contact Erica Synths if the updater fails to start or repeatedly fails with the official file.

[Official update instructions](https://github.com/erica-synths/lxr-eurorack-app#installing-the-update) · [Erica Synths firmware](https://www.ericasynths.lv/news/lxr-module-15)

## Beta notes

FREAKIT is still in development. Features may change.

## Feedback

On the [FREAKIT page](https://www.freaksaver.cz/pages/freakit), select **Report a bug or suggest an idea**. For a bug report, include the firmware version, kit and steps to reproduce the issue.

## Documentation and licences

[Firmware Manual](https://www.freaksaver.cz/pages/freakit?view=firmware-manual) · [Parameter Guide](https://www.freaksaver.cz/pages/freakit?view=parameter-guide) · [Credits and licences](https://www.freaksaver.cz/pages/freakit?view=firmware-manual#credits-license)

[Manual](index.html) · [Parameter Guide](FREAKIT_Menu.html) · [PDF](pdf/FREAKIT_Parameter_Guide.pdf)

## Build from source

Use Arm GNU 15.3.Rel2, CMake 3.21+, Ninja and Python 3. Set ARM_TOOLCHAIN_DIR to the compiler bin directory. Run `python3 -B build.py build --standard` from this folder.
