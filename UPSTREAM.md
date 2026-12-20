# Engine provenance

Source: https://github.com/acceslibreinfo/synthe3
Revision: 8e601dc1895d71c0150c39ee1d10f2e04a291fe8
Engine author: Michel Morel, CRISCO, University of Caen.
Free port maintenance: Shérab (Sébastien Hinderer).
Porting, fixes and maintenance of Synthé3-ng: Patrick Cressant.
Upstream project license: GNU GPL version 2 (GPLv2), see
[LICENSE.md](LICENSE.md). LGPL notices specific to the historical engine
files are preserved.

`src/engine.c` is the C port of SynTrans.cpp, SynParle.cpp, SynVoix.cpp and
SynCalcul.cpp. The algorithms and the historical copyright notice are
preserved under LGPL-2.1-or-later. Thread control, audio hardware and file
outputs have been removed. 16-bit reads are explicit, fallback variables are
initialized and a null total amplitude produces a null period without
converting NaN to an integer.

`src/voice_data.h` contains the unchanged bytes of `upstream/Michel.seg`
(addresses then segments, without the four dimension bytes) and
`upstream/Synthe.tab` (complete file). Tests verify this correspondence.
Original resources and licenses are preserved. The historical project does
not state a separate license for its voice data.

`src/dsp.c` carries the active settings of the old `synthe3_ng.py` under
GPL-2.0-or-later. The experimental band extension, disabled before this port,
has been removed. `src/module.c` uses the headers and library installed by
Speech Dispatcher; no copy of the protocol or its library is embedded.
`src/compat/spd_audio.h` exposes only public audio types to work around the
inclusion of a private header absent from 0.12 installations.

The [full rewrite inventory](docs/reecriture-c.md) also documents the fixes,
PCM validation and benchmark results.

This standalone repository extracts only Synthé3-ng from the working project:
no original C++ engine, Python renderer or private Git history is embedded.

French version: [UPSTREAM.fr.md](UPSTREAM.fr.md).
