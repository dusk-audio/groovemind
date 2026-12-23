# Third-Party Licenses — Dusk Audio DAF plugins

GrooveMind and its bundled Dusk Audio DAF helpers are distributed
under the **GNU General Public License v3.0 or later** (see the repository
[`LICENSE`](LICENSE)).

DAF is a fork of the **DISTRHO Plugin Framework (DPF)** by Filipe Coelho and
contributors. The rename to DAF distinguishes our maintained tree from
DISTRHO's; it does not change the authorship of the code, the vast majority of
which is theirs.

These plugins incorporate the third-party components listed below. Each is under
a permissive license that is compatible with the GPLv3, and its copyright and
permission notice is reproduced here as those licenses require. Per
[LICENSING.md](https://github.com/dusk-audio/DAF/blob/main/LICENSING.md),
inherited unchanged from DPF, **the framework itself must be attributed
regardless of the plugin format built.**

---

## dusk-fizz / sfizz — BSD-2-Clause

GrooveMind links **dusk-fizz** ([dusk-audio/dusk-fizz](https://github.com/dusk-audio/dusk-fizz)),
Dusk Audio's maintained fork of [sfizz](https://github.com/sfztools/sfizz), for SFZ drum
instrument parsing, disk streaming, and multi-output sample playback (shared with Dusk Studio).
Copyright (c) 2021-2023, sfizz contributors. All rights reserved.

> Redistribution and use in source and binary forms, with or without
> modification, are permitted provided that the following conditions are met:
>
> 1. Redistributions of source code must retain the above copyright notice, this
>    list of conditions and the following disclaimer.
> 2. Redistributions in binary form must reproduce the above copyright notice,
>    this list of conditions and the following disclaimer in the documentation
>    and/or other materials provided with the distribution.
>
> THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
> AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
> IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
> DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
> FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
> DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
> SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
> CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
> OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
> OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

---

## Swirly Drums — CC0 1.0

The sounds of the built-in brush kit (`assets/brushes`) are made from **Swirly Drums** by Karoryfer
Samples ([sfzinstruments/karoryfer.swirly-drums](https://github.com/sfzinstruments/karoryfer.swirly-drums)),
dedicated to the public domain under
[CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/). `assets/brushes/README.md` says what
was done to them.

---

## Sampled drum kits — CC0 1.0

The kits of the expansion pack that `tools/make_drum_kits.py` builds (it is distributed apart from the
plug-in) are made from these libraries, dedicated to the public domain under
[CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/):

- **Big Rusty Drums** by Karoryfer Samples ([sfzinstruments/karoryfer.big-rusty-drums](https://github.com/sfzinstruments/karoryfer.big-rusty-drums))
- **Unruly Drums** by Karoryfer Samples ([sfzinstruments/karoryfer.unruly-drums](https://github.com/sfzinstruments/karoryfer.unruly-drums))
- **Frankensnare** by Karoryfer Samples ([sfzinstruments/karoryfer.frankensnare](https://github.com/sfzinstruments/karoryfer.frankensnare))
- **Gogodze Phu Vol II** by Karoryfer Samples ([sfzinstruments/karoryfer.gogodze-phu-vol-ii](https://github.com/sfzinstruments/karoryfer.gogodze-phu-vol-ii))
- **Virtuosity Drums** by Versilian Studios and Karoryfer Samples ([sfzinstruments/virtuosity_drums](https://github.com/sfzinstruments/virtuosity_drums))

The pack repeats these credits in its `CREDITS.txt`. The drum machine in it is computed and contains no
recordings.

---

## Groove MIDI Dataset — CC BY 4.0

The recorded fills of `Expansions/GrooveMind Fills.gmpak` (901 fills) are cut from the fill
performances of the Groove MIDI Dataset by `tools/make_gmd_fills.py` (see `DATASETS.md`). The dataset is
made available by Google LLC under
[Creative Commons Attribution 4.0 International](https://creativecommons.org/licenses/by/4.0/):

> Groove MIDI Dataset, Google Magenta, released under CC-BY 4.0.
> Gillick, J., Roberts, A., Engel, J., Eck, D., & Bamman, D. (2019).
> "Learning to Groove with Inverse Sequence Transformations." ICML 2019.

The pack's `manifest.json` repeats this attribution.

---

## DAF / DISTRHO Plugin Framework (DPF) — ISC

DAF ([dusk-audio/DAF](https://github.com/dusk-audio/DAF)) is a fork of the
DISTRHO Plugin Framework ([DISTRHO/DPF](https://github.com/DISTRHO/DPF)).
The DAF API names (`DAF_PLUGIN_*`, `START_NAMESPACE_DAF`, `DafPlugin.hpp`) are
renames of DPF's; the code they name is DISTRHO's work, used under ISC.
Includes DGL, the VST3 and AudioUnit "travesty" backends, and the LV2 support
code. Copyright (C) 2012-2025 Filipe Coelho <falktx@falktx.com>.

> Permission to use, copy, modify, and/or distribute this software for any
> purpose with or without fee is hereby granted, provided that the above
> copyright notice and this permission notice appear in all copies.
>
> THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH
> REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
> AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT,
> INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
> LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR
> OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
> PERFORMANCE OF THIS SOFTWARE.

## pugl (bundled inside DGL) — ISC

Copyright 2011-2022 David Robillard <d@drobilla.net> (ISC, same terms as above).

## Dear ImGui (via DAF `widgets/imgui/DearImGui`) — MIT

DAF ([dusk-audio/DAF](https://github.com/dusk-audio/DAF)) carries the in-tree widget
kit, forked from DPF-Widgets by Filipe Coelho and contributors.
Dear ImGui copyright (c) 2014-2025 Omar Cornut.

> Permission is hereby granted, free of charge, to any person obtaining a copy of
> this software and associated documentation files (the "Software"), to deal in
> the Software without restriction, including without limitation the rights to
> use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
> of the Software, and to permit persons to whom the Software is furnished to do
> so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

## CLAP (clap-audio) — MIT

Used only by the CLAP build. Copyright (c) 2014-2022 Alexandre Bique (MIT, same
terms as Dear ImGui above).

## RtAudio / RtMidi — MIT

Used only by the JACK / standalone build. Copyright (c) 2001-2021 Gary P.
Scavone (MIT-style; the above-copyright-notice clause applies).

---

## Per-format attribution (from DAF LICENSING.md)

| Format          | License(s)             | Attribution |
|-----------------|------------------------|-------------|
| JACK / Standalone | MIT (RtAudio, RtMidi) | Gary P. Scavone |
| LV2             | ISC                    | Steve Harris, David Robillard, et al. |
| VST3            | ISC                    | DAF files (Filipe Coelho) |
| CLAP            | MIT                    | Alexandre Bique |
| AU              | ISC                    | DAF files (Filipe Coelho) |

The plugins in this repository build the CLAP, VST3, LV2, JACK-standalone (and,
on macOS, AudioUnit) formats. VST2, LADSPA and DSSI are not built.

## Dusk Audio plugin code

All original Dusk Audio DSP, UI and shell code in this repository is
Copyright (C) 2026 Dusk Audio and is licensed under the GNU GPL v3.0 or later.

## Barlow Condensed

The editors of Tape Echo 2, DuskVerb 2, Multi-Comp 2, Ring Out and Chord
Analyzer embed the Barlow Condensed Regular and SemiBold font files from
Google Fonts (`plugins/shared-daf/fonts/BarlowCondensed/`). Barlow Condensed
is licensed under the SIL Open Font License 1.1. Its copyright notice and the
complete license follow, as distributed with the font in `OFL.txt`:

```text
Copyright 2017 The Barlow Project Authors (https://github.com/jpt/barlow)

This Font Software is licensed under the SIL Open Font License, Version 1.1.
This license is copied below, and is also available with a FAQ at:
http://scripts.sil.org/OFL


-----------------------------------------------------------
SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007
-----------------------------------------------------------

PREAMBLE
The goals of the Open Font License (OFL) are to stimulate worldwide
development of collaborative font projects, to support the font creation
efforts of academic and linguistic communities, and to provide a free and
open framework in which fonts may be shared and improved in partnership
with others.

The OFL allows the licensed fonts to be used, studied, modified and
redistributed freely as long as they are not sold by themselves. The
fonts, including any derivative works, can be bundled, embedded, 
redistributed and/or sold with any software provided that any reserved
names are not used by derivative works. The fonts and derivatives,
however, cannot be released under any other type of license. The
requirement for fonts to remain under this license does not apply
to any document created using the fonts or their derivatives.

DEFINITIONS
"Font Software" refers to the set of files released by the Copyright
Holder(s) under this license and clearly marked as such. This may
include source files, build scripts and documentation.

"Reserved Font Name" refers to any names specified as such after the
copyright statement(s).

"Original Version" refers to the collection of Font Software components as
distributed by the Copyright Holder(s).

"Modified Version" refers to any derivative made by adding to, deleting,
or substituting -- in part or in whole -- any of the components of the
Original Version, by changing formats or by porting the Font Software to a
new environment.

"Author" refers to any designer, engineer, programmer, technical
writer or other person who contributed to the Font Software.

PERMISSION & CONDITIONS
Permission is hereby granted, free of charge, to any person obtaining
a copy of the Font Software, to use, study, copy, merge, embed, modify,
redistribute, and sell modified and unmodified copies of the Font
Software, subject to the following conditions:

1) Neither the Font Software nor any of its individual components,
in Original or Modified Versions, may be sold by itself.

2) Original or Modified Versions of the Font Software may be bundled,
redistributed and/or sold with any software, provided that each copy
contains the above copyright notice and this license. These can be
included either as stand-alone text files, human-readable headers or
in the appropriate machine-readable metadata fields within text or
binary files as long as those fields can be easily viewed by the user.

3) No Modified Version of the Font Software may use the Reserved Font
Name(s) unless explicit written permission is granted by the corresponding
Copyright Holder. This restriction only applies to the primary font name as
presented to the users.

4) The name(s) of the Copyright Holder(s) or the Author(s) of the Font
Software shall not be used to promote, endorse or advertise any
Modified Version, except to acknowledge the contribution(s) of the
Copyright Holder(s) and the Author(s) or with their explicit written
permission.

5) The Font Software, modified or unmodified, in part or in whole,
must be distributed entirely under this license, and must not be
distributed under any other license. The requirement for fonts to
remain under this license does not apply to any document created
using the Font Software.

TERMINATION
This license becomes null and void if any of the above conditions are
not met.

DISCLAIMER
THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL THE
COPYRIGHT HOLDER BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.
```
