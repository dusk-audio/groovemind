# GrooveMind Expansions & MiniPaks (`.gmpak`)

Drop MiniPak folders into `Expansions/` next to the GrooveMind plugin or in
`~/.local/share/Dusk Audio/GrooveMind/Expansions/` (macOS: `~/Library/Application Support/Dusk Audio/GrooveMind/Expansions/`,
Windows: `%APPDATA%/Dusk Audio/GrooveMind/Expansions/`).

GrooveMind also automatically indexes drum SFZ kits installed in **Dusk Studio's**
managed SFZ library (`sfz-library-locations.json` / `packs/*/.dusk-pack.json`).

## MiniPak Folder Layout

```text
MyStudioGrooves.gmpak/
  manifest.json
  styles/
    afrobeat.json
  drummers/
    kofi.json
  kits/
    vintage_kit.sfz
    samples/
      kick_v1_rr1.wav
      ...
```

## Example `manifest.json`

```json
{
  "id": "com.example.studio-grooves",
  "name": "Studio Grooves MiniPak",
  "version": "1.0.0",
  "author": "Dusk Audio",
  "description": "Adds procedural Afrobeat style, custom drummer model, and multi-RR SFZ drum kit.",
  "styles": ["styles/afrobeat.json"],
  "drummers": ["drummers/kofi.json"],
  "kits": [
    {
      "name": "Vintage Studio Kit",
      "sfz": "kits/vintage_kit.sfz",
      "keymap": "gm"
    }
  ]
}
```
