# snd-hda-codec-cs8409-upstream

Upstream-oriented modular layout of the Cirrus Logic `CS8409` + Apple `CS42L83` HDA codec driver (matching mainline Linux 6.17+ `sound/hda/codecs/cirrus/` structure), while remaining buildable out-of-tree via DKMS on Linux `6.12` through `6.17+` / `7.0`.

## Supported Apple Hardware & Test Coverage

This driver targets Intel Apple Macs using the Cirrus Logic `CS8409` HDA bridge + `CS42L83` companion headset codec. So far it has only been tested on **iMac18,3**.

- [ ] **iMac18,1** (21.5" 2017) — Subsystem ID `0x106b0e00` (`CS8409_APPLE_IMAC`, TI `TAS5764L`)
- [ ] **iMac18,2** (21.5" Retina 4K 2017) — Subsystem ID `0x106b0f00` (`CS8409_APPLE_IMAC`, TI `TAS5764L`)
- [x] **iMac18,3** (27" Retina 5K 2017) — Subsystem ID `0x106b1000` (`CS8409_APPLE_IMAC`, TI `TAS5764L`) — *tested on Debian 13, Linux `6.12.121+deb13-amd64`*
- [ ] **iMac19,1** (27" Retina 5K 2019) — Subsystem ID `0x106b1000` (`CS8409_APPLE_IMAC`, TI `TAS5764L`)
- [ ] **MacBookPro13,1 / MacBookPro14,1** (13" 2016/2017, 2× TB3) — Subsystem ID `0x106b3300` (`CS8409_APPLE_MBP_SSM`, ADI `SSM3515`)
- [ ] **MacBookPro13,2 / MacBookPro14,2** (13" 2016/2017, 4× TB3) — Subsystem ID `0x106b3600` (`CS8409_APPLE_MBP_SSM`, ADI `SSM3515`)
- [ ] **MacBookPro13,3 / MacBookPro14,3** (15" 2016/2017) — Subsystem ID `0x106b3900` (`CS8409_APPLE_MBP_MAX`, Maxim `MAX98706`)

**Help wanted!** If you have access to any of the unchecked models above, volunteers are very welcome to test the driver and submit a pull request changing `[ ]` to `[x]` next to your hardware line (feel free to note your distro, kernel version, and what you tested: speaker playback/volume, internal mic, headphone/TRRS plug & unplug, inline buttons, headset mic, and suspend/resume). If your CS8409-based Mac reports a different `Subsystem Id` (`grep "Subsystem Id" /proc/asound/card*/codec#*`), please open an issue with the output so we can add its quirk entry.

## Repository Layout

- `cs8409.c`, `cs8409.h`, `cs8409-tables.c` — Mainline CS8409 HDA bridge driver, shared I2C clock helpers, and explicit `SND_PCI_QUIRK` entries for Apple Macs (`iMac18,x/19,1`, `MacBookPro13,x/14,x`).
- `cs8409-apple.h` — Shared internal Apple CS8409/CS42L83 definitions and prototypes.
- `cs8409-apple.c` — HDA core probe/remove/init/PM, ALSA PCM prepare/hooks, hardware `Speaker`/`Headphone` volume & mute controls, jack/button reporting, and `apple_mutex` serialization.
- `cs8409-apple-i2c.c` — `i2c_mux`-serialized CS8409 vendor coefficient & I2C engine (preserving `I2C_EN` in coef `0x0000`) and CS42L83 I2C operations.
- `cs8409-apple-hw.c` — CS8409 TDM/PLL/DMIC routing, TI `TAS5764L` / ADI `SSM3515` / Maxim `MAX98706` amp control, boot-with-headset detection, and live TRRS mic hot-swap.
- `compat/` — Isolated out-of-tree private HDA headers (removed when copying the `cs8409*.[ch]` files into mainline `tiwai/sound.git` `sound/hda/codecs/cirrus/`).
- `scripts/verify-abi.py` — Live kernel BTF struct layout verifier (`make verify-abi`).
- `pipewire/` — Optional 44.1 kHz PipeWire clock rule and 2-way LR4 bi-amp speaker crossover for `iMac18,x/19,1`.

## Build, Verify & Install (DKMS)

```bash
make
make verify-abi
sudo make dkms-install
sudo reboot
```

## Credits

Based on mainline `sound/hda/codecs/cirrus/cs8409.c` (Cirrus Logic) and out-of-tree Apple reverse-engineering by Davidjo (`davidjo/snd_hda_macbookpro`) and Alexander Egorenkov (`egorenar/snd-hda-codec-cs8409`). Licensed under `GPL-2.0-or-later`.
