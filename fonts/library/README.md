# Fonts for "Get fonts"

The device reads `catalog.txt` in this folder from the `main` branch and downloads the files listed there to
`metalio/e-ink/fonts_ttf` on the memory card. Each file is checked against its size and SHA-256.

All fonts are under the SIL Open Font License 1.1; each family's licence is next to it (`*-OFL.txt`). They come from
<https://github.com/google/fonts>. Files made from variable fonts are fixed at the regular and bold weights.
Every file has all Vietnamese letters.

To change the set, edit `tools/build_font_library.py` and run it; do not edit `catalog.txt` by hand. A new family
appears on devices without a firmware update. Test: `python3 tools/test_compact_font_refresh.py`.
