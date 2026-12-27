# FREAKIT · Parameter Guide

FREAKIT Eurorack · Firmware 1.0.1 Public Beta 5

FREAKIT is still in development. Features and controls may change over time.

## What FREAKIT adds to the original firmware

- AV Simple Bass with ADSR, Bend and SUB, plus AV Kick, Clap, Snare, Hi-Hat and Sample alongside the six LXR instruments
- Six voices and seven trigger inputs. CL HH and OP HH share voice 6
- Per-voice filter envelopes and expanded modulation
- Two Send FX buses with direct routing, independent returns, pan and bypass
- Master FX – DJ Filter, Drive, Crush and Ducking on one St1 page (OUT1 + OUT2)
- Ducking controlled by triggers or CV
- Seven scenes per kit with CV-controlled morphing
- Voice and kit randomization with undo
- LXCP 3 sound presets include voice mix and modulation. Live sound and FX previews
- FREAKIT saves .FKT kits and reads .FKT and .SND files in the same project
- Original LXR Eurorack kit support. Original kits are automatically backed up when overwritten, so you can restore them if you switch back to the original firmware.

This guide lists the original LXR instruments by name only.

Columns 1–4 correspond to the four knobs from left to right. A dash marks an unused position. The LCD shows the selected parameter in uppercase.

[Interactive guide](https://www.freaksaver.cz/pages/freakit?view=parameter-guide) · [Original Erica Synths manual](https://www.ericasynths.lv/media/LXR_eurorack_manual.pdf)

## EDIT · Instruments

### EDIT → DRUM + 1–7 → MIX 2 → Eng

Init loads AV Kick, AV Simple Bass, Drum 3, AV Snare, AV Clap and AV Hi-Hat in order. Eng shows choices compatible with the other five voices. The table lists possible positions across all kits. CL HH and OP HH share voice 6. Both play the same sound when Cymbal is selected. AV Clap and AV Snare share Dec, GtT and GtA. Modulation, scenes and randomization use only the selected instrument’s controls.

| Eng | Voice positions and limits per kit |
| --- | --- |
| **BD / Dr2 / Dr3** | Bass Drum, Drum 2 and Drum 3 · voices 1–3 · one of each |
| **Snr** | Snare · voices 2–5 · one, can play alongside AV Snare |
| **Cym** | Cymbal · voices 4–6 · one |
| **Hat** | Hi-Hat · voice 6 only |
| **ASB** | AV Simple Bass · voices 1–5 · one per kit |
| **AKK** | AV Kick · voices 1–3 · two only on 1 + 2 |
| **ASN** | AV Snare · voices 1–5 · one, can play alongside Snare and one AV Clap |
| **AHH** | AV Hi-Hat · voices 1–6 · up to two |
| **ASP** | AV Sample · voices 1–5 · one |
| **ACP** | AV Clap · voices 1–5 · two without snares, one with either or both snares |

### AKK · AV Kick

AV Kick applies a 3 dB gain boost before transient shaping, including on saved kits.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **OSC** | `coa` Tuning 30–90 Hz | `wav` Sin / Saw / Squ | – | – |
| **AEG** | `dec` Decay 80–1800 ms | `ACv` Amplitude curve | `Trn` Transient ±100% | – |
| **MOD** | `mod` Pitch sweep depth | `dec` Sweep time 5–100 ms | `PCv` Pitch curve | – |
| **FM** | – | – | – | – |
| **CLICK** | `atk` Click level | `ATy` Sof / Pun / Sna / Tic / Noi | `APt` Tuning ±24 semitones | – |

### ACP · AV Clap

Select ACP on MIX 2 → Eng. The LCD shows 0–100. Centered controls are neutral at 50.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **OSC** | `CpP` Clap pitch ±12 st | `Spc` Burst spacing 5–22 ms | `Acc` Burst accent ±100% | `CpT` Clap tone 600–9000 Hz |
| **AEG** | `Dec` Decay 45–850 ms | `Rom` Room level ±100% | `GtT` Gate time 35–500 ms | `GtA` Gate amount 0–100% |

### ASN · AV Snare

Select ASN on MIX 2 → Eng. Use the lower MOD button for noise, wires, snap and tone. The LCD shows 0–100. Centered controls are neutral at 50. AV Snare includes a 3 dB gain boost.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **OSC** | `Bdy` Snare body ±100% | `BdP` Body pitch 100–400 Hz | `Hed` Head shape ±100% | – |
| **AEG** | `Dec` Decay 45–850 ms | – | `GtT` Gate time 35–500 ms | `GtA` Gate amount 0–100% |
| **MOD** | `NsP` Noise pitch ±12 st | `Wir` Wires ±100% | `Snp` Snare snap 0–100% | `SnT` Snare tone 600–9000 Hz |

### ASB · AV Simple Bass

One bass per kit. Short Attack adds punch, fading out as Attack reaches 25 ms. SUB shapes bass around 70 Hz after channel Drive and before the voice filter. Center is flat. Panel hits release after Attack + Decay. With a 1V/Oct matrix destination on the bass voice, its trigger jack gates Sustain and the falling gate starts Release.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **OSC** | `coa` Pitch offset −64…+63, center 0 (52 Hz) | `wav` Sin / Saw / Squ | `Oct` Base to +3 octaves | `SUB` −12 to +6 dB |
| **AEG** | `atk` Attack 0–500 ms | `dec` Decay 80–1800 ms | `Sus` Sustain 0–100% | `Rel` Release 0–1000 ms |
| **MOD** | `Bnd` Bend depth 0–12 semitones | `Tim` Bend time 0–3000 ms | `Crv` Center = linear Hz | `Dir` Down / Up |

### AHH · AV Hi-Hat

On voice 6, CL HH and OP HH play closed and open hits. An unmuted open hit wins simultaneous triggers. A later closed hit cuts it off. Voices 1–5 have one trigger each. Lower MOD sets both levels for the next hit. Older kits and presets default to 100%.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **OSC** | `Src` 808 / 909 | `coa` Pitch offset −64…+63 (±5 semitones) | `ton` Brightness | `hpf` High-pass 0–127, 20–4500 Hz |
| **AEG** | `Hld` Hold | `dec` Decay | `oDc` Open decay 4–508 ms, 0 follows dec | – |
| **MOD** | `Bdy` Body 0–60 | `cVl` Closed volume 0–100% | `oVl` Open volume 0–100% | – |
| **FM** | – | – | – | – |
| **CLICK** | – | – | – | – |

### ASP · AV Sample

Attack and Decay follow the Start–End range. Decay 127 plays the full tail.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **OSC** | `WAV` Sample browser | `coa` Pitch, center 64 | `Sta` Start | `End` End |
| **AEG** | `atk` Attack | `dec` Decay | – | – |
| **MOD** | `mod` Pitch amount, center 64 | `dec` Pitch decay up to 2 s | – | – |
| **FM** | – | – | – | – |
| **CLICK** | – | – | – | – |

## MIX · Voice filter and mixer

### EDIT → FILTER

AV voices use knobs 1–3 on FILTER 1. FILTER 2 is shared. LP2 is a lighter low-pass with a different response.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **FILTER 1** | `frq` Frequency | `res` Resonance | `typ` Filter type | `drv` Drive, LXR only |
| **FILTER 2** | `atk` Envelope attack | `dec` Envelope decay | `amt` Depth ±100% | `Ofs` Cutoff offset ±100% |

### EDIT → MIX

Press MIX to cycle pages. Dir marks a direct FX route. Only the last voice or return on a pair can switch between stereo and mono. Inactive returns count.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **MIX 1** | `vol` Volume | `pan` Pan | `srt` Sample rate | `drv` Drive |
| **MIX 2** | `out` Output | `Eng` Instrument | `SdA` Send A | `SdB` Send B |
| **MIX 3** | `dck` Ducking 0–100% | – | – | – |

### Output options

| out | Routing |
| --- | --- |
| **St1 / St2** | OUT1 + OUT2 with Master FX / OUT3 + OUT4 without Master FX |
| **L1 / R1** | Mono OUT1 / OUT2, bypassing Master FX |
| **L2 / R2** | Mono OUT3 / OUT4, bypassing Master FX |
| **FX A / FX B** | Route the voice directly through the selected effect |

## MOD · Modulation and LFO

### Left MOD → DRUM + 1–7

Each voice has three modulation assignments. Press MOD again to move to the next assignment. SHIFT + left MOD opens the full LFO page.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **MOD 1** | `src` Source 1 | `amt` Depth 1 | `dst` Target 1 | – |
| **MOD 2** | `src` Source 2 | `amt` Depth 2 | `dst` Target 2 | – |
| **MOD 3** | `src` Source 3 | `amt` Depth 3 | `dst` Target 3 | – |
| **LFO section** | – | `ofs` Phase | `wav` Waveform | `rtg` Retrigger |
| **SHIFT + MOD** | `frq` Frequency | `ofs` Phase | `wav` Waveform | `rtg` Retrigger |

### Sources and targets

| LCD | Options |
| --- | --- |
| **src** | cv1–cv5 · lf1–lf6 · ac1–ac6 · DCK |
| **amt** | 0–100 |
| **dst** | Off or a target supported by the selected instrument. Press DATA for the full name. SnA / SnB control the sends. EAt / EDc / EAm control the filter envelope. |
| **wav** | sin · tri · sup · sdn · sqr · rnd · xup · xdn |
| **rtg** | off · v1–v6 |

## FX · Send FX

### FX → 1 / 2

Knobs 1–3 control the bus. Knob 4 depends on the effect. Press FX again for more controls. Buses A and B share a limit of one Delay and one Reverb per kit. Bypass keeps the slot. Select off to free it.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **A · 1** | `fxa` Effect type | `dck` Ducking | `rta` Return A | `↓` See below |
| **B · 1** | `fxb` Effect type | `dck` Ducking | `rtb` Return B | `↓` See below |

### Effect algorithms · Bus A

Bus B uses fxb and rtb. Return level ranges from 0 to 100 and ducking from 0 to 100%.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **off** | `fxa` Off | `dck` | `rta` | – |
| **drv · 1** | `fxa` Drive | `dck` | `rta` | `typ` tub / fld / clp |
| **drv · 2** | `drv` Drive | `col` Character | `ton` Tone | `vol` Volume |
| **rng · 1** | `fxa` Ring modulator | `dck` | `rta` | `wav` Waveform |
| **rng · 2** | `frq` Frequency | – | – | – |
| **cmp · 1** | `fxa` Compressor | `dck` | `rta` | `rat` Ratio 1:1 to 8:1 |
| **cmp · 2** | `atk` Attack | `dec` Release | `tre` Threshold | `gai` Makeup gain |
| **del · 1** | `fxa` Delay | `dck` | `rta` | `typ` Del / Pp |
| **del · 2** | `tim` Time in ms | `ton` Tone | `fbk` Feedback | `str` L/R spacing 0–30 ms |
| **rev · 1** | `fxa` Reverb | `dck` | `rta` | `pre` Pre-delay |
| **rev · 2** | `dec` Decay | `dmp` Damping | `siz` Size | `lcf` Low cut: Off, 80, 120, 180, 250, 400 Hz |

### SHIFT + FX · Mix, bypass and return pan

On send A or B, turn DATA past the effect controls to reach mix, output and bypass. Turn back to revisit the effect controls.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **1×** | `mxa` Dry/wet A | `mxb` Dry/wet B | – | `out` Selected bus output |
| **2×** | `bya` Bypass A | `byb` Bypass B | – | – |
| **3×** | – | – | – | `PAN` Selected return pan |

### FX → 3 · Ducking

Init uses Tr1 with all depths at zero. Master DCK sets a minimum on St1. An excluded voice keeps its own depth. Its wet signal still follows the FX return depth and Master DCK.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **FX 1** | `src` Off / Tr1–7 / CV1–5 | `time` TRIG / BPM | `shp` Shape 0–100% | `ofs` Offset ±100 |
| **FX 2** | `duck` Page label | – | `bpm` Tempo 30–300 or estimate | `excl` None / V1–V6 |

## PERFORM · Master FX and scenes

### PERFORM → Master FX · St1 only

Turn DATA to select DJF (1) or CRS (3). Press, turn and press again to switch it on or off. In Edit Scene, move a knob to add a target.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **St1** | `DJF` DJ Filter | `DRV` Drive | `CRS` Crush | `DCK` Ducking |

### Master controls

The four knobs share one page. DJ Filter and Crush run in the order saved in the kit. Drive follows both. Ducking sets the minimum depth for voices and FX returns.

| LCD | Effect and range |
| --- | --- |
| **DJF** | DJ Filter · −100 to +100. Low-pass below 0, dry at 0, high-pass above 0. Fixed Q of 4/3. |
| **DRV** | Drive after the active effects · 0–100 |
| **CRS** | Crush · bit depth reduction · 0–100%. The full range scales to 85% of the earlier depth. |
| **DCK** | St1 master ducking depth · 0–100% |

### SHIFT + PERFORM → Scene

If Master FX is open, the first press closes it. In Scene Priority, buttons 1–7 select a scene and DRUM + 1–7 toggle trigger mutes. Mute Priority swaps these actions.

| LCD | Meaning |
| --- | --- |
| **Scene 1–7** | Active scene number and name |
| **Morph** | Blend 0–100%. In INT mode, turn DATA or knob 1 to adjust the amount. Press DATA to reset it to zero. CV1–CV5 indicate external control. |
| **To S1–S7** | Pending scene. The scene changes when the amount returns to zero. |

### SHIFT + PERFORM → Kit Morph

Press again to switch between Scene and Kit Morph. Scene Morph requires kmf to be zero.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **Kit Morph** | `kmf` Blend 0–255 | `mtg` Target kit 0–127 | `srt` Global sample rate | – |

## RANDOMIZER · Voice and kit variations

### SHIFT + EDIT → RANDOMIZER

Release SHIFT. Buttons 1–6 randomize individual voices and button 7 randomizes the whole kit. ASP voices are skipped. Hold SHIFT and tap 1–6 to restore one voice from the saved kit, or 7 to restore the whole kit.

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **Randomizer** | `amt` Amount 0–100% | `typ` Type | `lck` Locks | `undo` Undo |

### DATA options

| LCD | Values |
| --- | --- |
| **TYP** | VAR variation · FUL full · RHY timing · TON pitch · TEX texture |
| **LCK** | OFF · PCH pitch · TIM timing · TEX texture · P+T · P+X · T+X · ALL |
| **UNDO** | V1–V6 · KIT · Cancel undo. Press DATA to select a target, then press again to confirm. |

## SAVE/LOAD · Kits, presets and settings

### SAVE/LOAD → Save / Load

Turn DATA to select an action and press to confirm. An asterisk marks unsaved changes. Loading another kit discards them. In FX mode, FX replaces Sound in the menu. Quick preset browsing · On a voice or Send FX page, hold DATA for about 0.4 seconds or hold SAVE/LOAD for about 0.5 seconds. Browse and audition sound or FX presets, then press DATA to keep the selection.

| LCD | Actions in menu order |
| --- | --- |
| **Load Kit** | Select slot 0–127. An empty slot starts with the default kit. “Unsupported kit” means the kit uses an unsupported combination of instruments, effects or routing. |
| **Save Kit** | Save the kit with all seven scenes |
| **Load Sound / Load FX** | Load an instrument or effect preset |
| **Save Sound / Save FX** | Save an instrument or effect preset |
| **Edit Scene** | Select scene 1–7. Edit at 100% Morph. Move a control to add a target. |
| **Copy Scene** | Copy one scene |
| **Paste Scene** | Paste one scene |
| **Copy All Scenes** | Copy all seven scenes |
| **Paste All Scenes** | Paste the entire scene bank |
| **Clear Scene** | Clear one scene |
| **Clear All Scenes** | Clear all seven scenes |
| **Mark Event** | Mark the current setup in RAM. Logging starts at power-on. |
| **Export Log** | Stop playback and press DATA to save /DIAG0001.TXT or the next free number. Includes 32 play windows, 8 sample snapshots and first, latest and peak MCU temperatures in tenths of a degree Celsius. |

### SAVE/LOAD → Replacing an older kit

When Save Kit shows Replace Kit N?, press DATA to confirm or turn it to cancel. When replacing an original LXR kit or another non-FK01 kit, FREAKIT keeps the previous file in /proj00 as .ORG, then .O01, .O02 and so on. These backups stay out of the kit list.

### Edit Scene → SAVE/LOAD

| LCD | Action |
| --- | --- |
| **DONE** | Apply edits and restore the previous Morph amount. Save Kit writes the scenes to SD. |
| **CANCEL** | Discard edits |
| **Clear Scene** | Clear all targets in the scene |
| **Del Pnnn** | Remove one target parameter |

### Hold SAVE/LOAD or DATA · Presets

In EDIT, browse presets for the selected instrument. Choose ACP for Clap presets or ASN for Snare. Blended Clap/Snare presets are incompatible. In Send FX, hold for the current effect or choose Load FX to select the type first. Select bank A–H and preset 001–999. DATA accepts the preview and EDIT cancels it. Tap SAVE/LOAD to return to banks and again for FX type.

- Save Sound (LXCP 3) stores the engine, Volume, Pan, S. rate, mixer Drive, velocity settings, Pitch CV and all three MOD rows. Output, send levels, DCK, shared LFOs and FX stay in the kit. Send FX uses LXCP 2.

PROJ00/65-DIRT1.FKT is a FREAKIT kit. Original .SND and older FREAKIT .SND kits load too. Saving writes .FKT. Use one file per slot. Sound and Send FX presets use FKPRESET/KICK/A/023-DEEP.CMP or the matching effect folder. Older P023.CMP files and hashed folders still load. The display uses the stored name.

### SHIFT + SAVE/LOAD → Config

| Page | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- |
| **Global** | `ssv` Screensaver off / on | `cv` Legacy kit / glo selector. Both settings recall the kit’s CV assignments. Morph Source is global. | – | – |

### Press SHIFT + SAVE/LOAD again → Performance

| LCD | Options |
| --- | --- |
| **Morph Source** | Internal · CV1–CV5 |
| **CV Range** | 0 to +5 V · −5 to +5 V |
| **CV Invert** | Off · On |
| **PERF Button Mode** | Scene Priority · Mute Priority |
| **CPU / RAM Info** | Press DATA, then turn to view CPU peaks, memory usage and SD streaming statistics. |

## CPU · Load and diagnostics

### Reducing CPU Load

If you experience audio dropouts or see a CPU OVERLOAD warning, try the following:

- Turn off unused voice filters.
- Switch from LP to the lighter LP2 filter where appropriate.
- Bypass unused Send FX, especially Reverb and Compressor.
- Disable unnecessary Master FX.
- Monitor CPU usage in CPU / RAM Info.

Check the results after each change while playing your most demanding pattern.

### CPU warning and CPU / RAM Info

| LCD | Reading |
| --- | --- |
| **CPU OVERLOAD** | An audio block reached its time limit. Reduce FX load. The warning lasts 1.5 seconds and can repeat after 15 seconds. |
| **ASP streams** | Active SD streams and use of the 52 KiB cache. One AV Sample voice is available per kit. |
| **ASP SD read max** | Longest SD read in microseconds |
| **ASP buffer min** | Lowest number of buffered frames |
| **ASP underruns** | Playback gaps caused by missing sample data. The cap counter tracks skipped hits. |
| **SD errors** | WAV counts sample transfers that failed. FS counts other failed card reads and writes. |
| **Miss / Gap** | Audio block unavailable / DMA interval over 125% of normal. Late counts either or both once per block. |
| **PK / Late** | Seconds since boot at peak CPU load and the last late block |
| **Over / ASP** | Seconds since boot at the last render overrun and sample underrun. A dash means no event. |

Numbers after a page name indicate successive screens. Use the lower MOD button for sound controls and the left MOD button for the modulation matrix.
