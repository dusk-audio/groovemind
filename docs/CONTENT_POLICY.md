# Content policy

What may go into this repository, and into anything built from it: GrooveMind's own work, and material
whose licence allows passing it on.

| Material | Where it comes from | Licence |
|---|---|---|
| Code, built-in styles and drummers, made-up fills | GrooveMind | GPL-3.0-or-later |
| Recorded fills, `Expansions/GrooveMind Fills.gmpak` | the Groove MIDI Dataset, cut by `tools/make_gmd_fills.py` | CC-BY 4.0, see `THIRD_PARTY_LICENSES.md` |
| Brush kit, `assets/brushes/` | recordings listed in its README | CC0 1.0 |
| Sampled kits | recordings listed in `tools/drumkit/recipes.py`; not in the repository, `tools/make_drum_kits.py` builds them | CC0 1.0 |

## Rules for contributions

- Nothing taken out of another product: no samples, MIDI, patterns, presets, scripts or names, in any
  format. "Just the notes" and re-encoded copies are no exception.
- No code ported from a proprietary product, and no constants or measurements read out of one. How
  GrooveMind plays and sounds has to come from music, from open recordings, or from listening.
- New recordings or data need a licence that allows redistribution. Say where they come from in
  `DATASETS.md` or `THIRD_PARTY_LICENSES.md`.
- Documentation may refer to other products factually ("in this host the side chain is there"). Do not
  name features, styles or drummers after them.
- Packs you make for yourself, from your own MIDI for example, stay on your machine. Git ignores
  every pack in `Expansions/` except the one that comes with GrooveMind.

## Checking

`python3 tools/check_content.py` looks for packs and for file formats that do not belong here. It runs as
the `ContentPolicy` CTest. With `--history <branch>` it goes through every commit of a branch, since a push
publishes old versions of files, too. It goes by the names of files, so it cannot replace a look at them.
