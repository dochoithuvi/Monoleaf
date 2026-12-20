# Credits

Monoleaf is built from Cloud Zao's **Metalio E-Ink4-Plus** firmware:
https://github.com/CloudZao/Metalio-E-INK4-Plus (commit `6ef40d7`, v2.0.90).

The files in `overlay/main/` are modified versions of that source code. The original code is released under the
MIT license; its full text and copyright notice are in the `LICENSE` file of the Cloud Zao repository and remain in
the source tree used for every build.


The font partition image (`overlay/main/assets/fonts/font.fontpack`) contains glyphs rendered from
**Be Vietnam Pro** (https://github.com/bettergui/BeVietnamPro), © The Be Vietnam Pro Project Authors, licensed under
the SIL Open Font License 1.1 (`fonts/BeVietnamPro-OFL.txt`), and MiSans glyphs from the stock firmware's font pack.

The Thai fallback font compiled into the application (`overlay/main/ui/home/monoleaf_thai_font.cc`, from
`fonts/fallback/NotoSerifThai-Thai-Regular.ttf`) is a subset of **Noto Serif Thai** (https://github.com/notofonts/thai),
© 2022 The Noto Project Authors, licensed under the SIL Open Font License 1.1 (`fonts/fallback/NotoSerifThai-OFL.txt`):
the Regular instance of the variable font, Thai block only, without hinting or OpenType layout tables
(`tools/build_fallback_font.py`).

Hyphenation (`hyphenation/*.bin`, compiled into `overlay/main/business/reader/hyphenation_tries.cc` for English,
Italian, French, Spanish, Portuguese and Latin) uses the pattern automata of **hypher** by Typst
(https://github.com/typst/hypher, MIT or Apache-2.0, `hyphenation/LICENSE-MIT-hypher`), built from the TeX hyphenation
patterns of the hyph-utf8 project. Each language's own licence and copyright notice is listed in `hyphenation/NOTICE`.
Only languages under MIT, BSD-3-Clause or all-permissive terms are built into the firmware; the other files can be
copied to the microSD card (`metalio/e-ink/hyphenation/`) by the user.

## Multilingual interface glyph bank (1.5.3)
`fonts/fallback/NotoSans-UI-30.ef` is generated from Noto Sans Thai Regular and Noto Sans CJK JP Regular (SIL Open Font License 1.1). The distributed bitmap fragment is a derived font resource, not a bundled full TTC/TTF. Source attribution and license terms are in the accompanying `NotoSansThai-license.txt` and `NotoSansCJK-JP-license.txt`. Rebuild with `tools/build_ui_fallback.py`.
