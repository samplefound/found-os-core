# found-os-core

The engine and model under [Found OS](https://github.com/samplefound/found-os), Sample Found's system for the Akai MPC Sample: the sampler, the effects, the sequencer, the project files and the readers for MPC, EXS24, SFZ, SoundFont and DecentSampler sounds.

It is a fork of [ellic-core](https://github.com/keremimo/ellic-core), Melodee's engine and model, by Kerem Kiliç (Ellic Studio). It was taken as it stood on 2026-11-25 (commit `44aae6d`) and has been changed by Sample Found from there. It is not ellic-core, and is not made or supported by Ellic Studio. Melodee itself is at [melodee-sample](https://github.com/keremimo/melodee-sample) for the MPC Sample and [melodee-move](https://github.com/keremimo/melodee-move) for Ableton Move.

## What Found OS changed

- **A guard after every effect,** plug-ins included, that clears one running away (`src/melodee/engine/runaway.h`), and a stress test that runs each effect at its extremes (`tests/runaway_tests.cpp`).
- **Releases up to 20 seconds** (`engine/release_curve.h`).
- **A sample's tuning and chords read from its sound,** and its key and tempo from its file name (`engine/tuning_find`, `engine/chord_find`, `model/sample_key.h`).
- **Pad Link onto any pad of a kit,** and an MPC kit's first simultaneous target loaded into it.
- **A slot for live players,** which Found OS's Frank and Wren fill (`engine/live_source.h`).
- **Sequences as on the old MPC,** with one length for all sixteen tracks (`model/sequence_columns.h`).

The commit history has the rest.

## Use it

Found OS adds this repository as its `core/` submodule and includes `core.mk`, which lists the sources and the flags they need. An app on another device can do the same. To build and run the tests by themselves, on Linux (they need no JUCE):

```bash
make -j4 test
```

The stress test runs every effect through a minute of silence, so it takes a while: close to an hour of processor time, shared between the cores.

## Report a problem

Open an issue on [found-os](https://github.com/samplefound/found-os/issues).

## License

Each file keeps the license and copyright its header names:

- **Melodee's files:** the MIT License ([LICENSE](LICENSE)), Copyright (C) 2026 Kerem Kilic (Ellic Studio).
- **Files Sample Found wrote:** Copyright (C) 2026 Sample Found. Some are under the MIT License and some are AGPL-3.0-only, so a program built from the whole of this repository is under the AGPL, as Found OS is.

The core is built with JUCE, which has licenses of its own. Read [THIRD_PARTY.md](THIRD_PARTY.md) before shipping a binary.

Not affiliated with, endorsed by or supported by Akai Professional or inMusic. MPC and MPC Sample are trademarks of inMusic Brands.
