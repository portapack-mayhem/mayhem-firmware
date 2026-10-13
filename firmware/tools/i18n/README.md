# UI translations

Language packs live on the SD card in `/I18N/*.ppl` and are picked in
**Settings > Language**. The firmware keeps no per-language data in flash.
While a pack is loaded it uses about 1.8 KB of heap. Glyphs and strings
are read from the SD card when they are drawn.

## How it works

- Translations are found by looking up the **exact English text**, using an
  FNV-1a hash of it. Apps need no changes. Text gets translated when it is
  set on a widget (`Text`, `Button`, `Labels`, `Checkbox`, menus, titles,
  modal messages), and again when it is drawn, through `Painter::draw_string`.
  The draw-time step covers custom `paint()` code and `OptionsField` values.
  Only the displayed text changes: `selected_index_name()` still returns
  English to the app.
- Every pack has a 1 KB membership filter that is kept in RAM. Text with no
  translation, such as frequencies, counters and file names, is almost
  always rejected without reading the SD card. Text with fewer than 2 ASCII
  letters is never looked up.
- The build tool turns everything except printable ASCII into 2-byte codes.
  The lead byte is 0x80-0x9F, a range the fonts draw as blank; the trail
  byte is 0x20-0xFF. A code is drawn as one glyph 2 cells wide: 16x16 for
  the 8x16 font, 10x8 for the 5x8 font. Because the byte count equals the
  cell count, existing layout math that uses `length() * 8` still works.
  - Kana, kanji and Hangul are one glyph each (2 cells), from Fusion Pixel.
  - Accented Latin (French, German, Hungarian, Vietnamese) is drawn in tiles
    that hold 2 letters, paired with a neighbouring letter, so each letter
    still takes 1 cell. The letters are composed from the firmware's own
    fonts, so they match the rest of the UI. This also gives the 5x8 font
    accented letters, which it doesn't have otherwise. A lone accented
    letter with no neighbour takes 2 cells.
- A translation must be no wider (in cells) than the English text, or up to
  9 cells for app and settings menu entries. Run
  `./build_lang_pack.py --check po/<lang>.po` to check this, along with
  spacing, colons and line breaks.

## Adding or updating a language

1. `./extract_strings.py` writes `po/messages.pot`, which lists every candidate
   string with its source line and location. Copy the entries you translate
   into `po/<lang>.po`. Leave out the ones you don't translate.
2. Add the language to `make_packs.sh` if it's new. Pick the Fusion Pixel
   variant that matches the script (`latin`, `ja`, `ko`, ...).
3. `./make_packs.sh` downloads the fonts once and rebuilds the `.ppl` files
   in `sdcard/I18N`.

One English string can only have one translation. If the same word needs two
different translations in two places, change the English text at one of
them.

Kana, kanji and Hangul come from [Fusion Pixel Font](https://github.com/TakWolf/fusion-pixel-font)
(SIL OFL 1.1). The license and notes ship next to the packs as
`sdcard/I18N/OFL.txt` and `FONTS.txt`.

Scripts that stack marks vertically (Thai, Devanagari, ...) are not supported.
