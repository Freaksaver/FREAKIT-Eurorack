# FREAKIT Eurorack 1.0.1 Public Beta 5

For the Erica Synths LXR DRUM Eurorack module (STM32F765VG). This independent firmware by Adam Vandal / Freaksaver adds six AV instruments, SD sample streaming, two Send FX buses, Master FX, ducking and seven scenes per kit.

[Download Public Beta 5](https://github.com/Freaksaver/FREAKIT-Eurorack/releases/tag/v1.0.1-beta.5) · [Firmware Manual](https://www.freaksaver.cz/pages/freakit?view=firmware-manual) · [Parameter Guide](https://www.freaksaver.cz/pages/freakit?view=parameter-guide)

**Hardware testing is pending.** The firmware runs independently of the Mac editor, which is still in development.

## What's new in Public Beta 5

- **Kits.** Beta 5 reads original LXR .SND kits, supported older FREAKIT .SND kits and .FKT kits. It saves FREAKIT kits as .FKT. Use a free slot to keep the original file. Never rename .FKT to .SND.
- **Sound presets.** LXCP 3 stores the voice mix and modulation settings. Earlier sounds still load. Send FX presets remain on LXCP 2.
- **AV Sample.** Attack and decay follow the selected Start–End range. Pitch Decay reaches 2 seconds. Older kits may sound different.
- **Pan modulation.** Voices 4–6 now respond to the correct modulation destinations.

## Prepare the card

FREAKIT is experimental firmware. Install and use it at your own risk. If you rely on your module for live performances, recording sessions or other important work, please test it thoroughly before using it.

1. Back up everything on your original SD card.
2. Unzip the FREAKIT firmware download.
3. Open `SD_CARD`. Copy its contents to an empty FAT32 SD card.

Copy the three folders and the update file directly onto the card. Before restoring your kits, check slot 64 for `64-INIT.FKT`. Keep one kit per slot.

- `PROJ00` · Kit files, including `64-INIT.FKT`.
- `FKPRESET` · Empty folder for sound and Send FX presets. Keep your existing presets when updating.
- `SAMPLES` · Add your WAV samples here.
- `LXRE_FREAKIT_Eurorack_1.0.1_Public_Beta_5.img` · FREAKIT firmware update.

The slot number selects the kit or preset. The module displays the name saved inside the file. Renaming a file in Finder does not change the displayed name. Older P023.CMP filenames and hashed folders still load. Keep TYPE.ID in place. If two files occupy a slot, move one to a free number before saving.

## Install on the module

1. Turn the module off and insert the card.
2. Hold **DATA** while turning it on. Release at **LXR Updater**.
3. Keep the power on and the card inserted until **Update OK!** appears.
4. Restart if prompted. Look for `FREAKIT Eurorack` and `1.0.1 Public B5`.

## Return to the original firmware

1. Download the official Eurorack firmware.
2. Copy just the official update file to a separate empty FAT32 card.
3. Repeat the installation steps. Check the original version on startup.
4. Turn the module off. Insert your original card or restore your backup.

Use only genuine LXR .SND kits with the original firmware. Keep .FKT and older FREAKIT .SND files on a separate card. Contact Erica Synths if the updater fails to start or repeatedly fails with the official file.

[Official update instructions](https://github.com/erica-synths/lxr-eurorack-app#installing-the-update) · [Erica Synths firmware](https://www.ericasynths.lv/news/lxr-module-15)

## Beta notes

FREAKIT is still in development. Features may change.

## Feedback

On the [FREAKIT page](https://www.freaksaver.cz/pages/freakit), select **Report a bug or suggest an idea**. For a bug report, include the firmware version, kit and steps to reproduce the issue.

## Documentation and licences

[Firmware Manual](https://www.freaksaver.cz/pages/freakit?view=firmware-manual) · [Parameter Guide](https://www.freaksaver.cz/pages/freakit?view=parameter-guide) · [Credits and licences](https://www.freaksaver.cz/pages/freakit?view=firmware-manual#credits-license)

[Offline manual](index.html) · [Offline Parameter Guide](FREAKIT_Menu.html) · [Parameter Guide PDF](pdf/FREAKIT_Parameter_Guide.pdf)

## Build from source

Use Arm GNU 15.3.Rel2, CMake 3.21+, Ninja and Python 3. Set ARM_TOOLCHAIN_DIR to the compiler bin directory. Run `python3 -B build.py build --standard` from this folder.
