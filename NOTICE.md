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

## Dictionaries for download

The files in `dictionaries/library/` are not part of the firmware; a device downloads them when its owner asks for them. They are built by `tools/build_dictionary_library.py`, the English–Spanish set by `tools/build_spanish_dictionary.py`. The licence of a set is next to its files, and inside the set as the entry `00-database-info`.

- **English–Vietnamese**: the English entries of the Vietnamese Wiktionary (https://vi.wiktionary.org) by its contributors, licensed under Creative Commons Attribution-ShareAlike 4.0 (https://creativecommons.org/licenses/by-sa/4.0/). Most of them were imported, with his permission, from the English-Vietnamese database of the Free Vietnamese Dictionary Project of Ho Ngoc Duc, © 1997-2003 The Free Vietnamese Dictionary Project (https://vi.wiktionary.org/wiki/Wiktionary:Nguồn_gốc/FVDP). Data read with Wiktextract (https://kaikki.org/viwiktionary/). Words that are missing there are in `dictionaries/additions/English-Vietnamese.txt`: from the translations of the English Wiktionary (https://en.wiktionary.org) by its contributors, CC BY-SA 4.0, and, marked [Monoleaf] in the set, written for Monoleaf with the help of a language model. The set is offered under the same licence.
- **English–Spanish**: the English-español FreeDict+WikDict dictionary (https://freedict.org, http://www.wikdict.com/), © 2014-2026 Karl Bartel (WikDict), © 2002-2026 Wiktionary contributors, with data of Wiktionary read through DBnary (http://kaiko.getalp.org/about-dbnary/), licensed under CC BY-SA 4.0. Words that it lacks are from the Spanish WordNet of the **Multilingual Central Repository 3.0** (http://adimen.si.ehu.es/web/MCR/; Aitor Gonzalez-Agirre, Egoitz Laparra and German Rigau, GWC 2012), licensed under Creative Commons Attribution 3.0 (https://creativecommons.org/licenses/by/3.0/), as in the Open Multilingual Wordnet (https://github.com/omwn/omw-data), with definitions of WordNet 3.1. The order of the meanings was made with WordNet 3.1 and wordfreq (below). The set is offered under CC BY-SA 4.0.
- **WordNet 3.1**, © 2011 by Princeton University, under the WordNet licence (`dictionaries/library/WordNet-LICENSE.txt`).
- **Word hints** (`Word-Hints-*.hints`), built by `tools/build_word_hints.py`. The Vietnamese meanings are from the Vietnamese Wiktionary as above, some written for Monoleaf with the help of a language model (`dictionaries/additions/Word-Hints-Vietnamese.txt`, CC BY-SA 4.0), the English ones were written for Monoleaf with the help of a language model (`dictionaries/additions/Word-Hints-English.txt`, CC BY-SA 4.0) or are from WordNet 3.1 as above, the Spanish ones from FreeDict+WikDict and the Multilingual Central Repository 3.0 as above; those that were not written for Monoleaf were chosen by a program and shortened. How rare a word is comes from **wordfreq** 3.1.1 by Robyn Speer (https://github.com/rspeer/wordfreq): code under Apache-2.0, data under Creative Commons Attribution-ShareAlike 4.0, with data of SUBTLEX (Marc Brysbaert and others), Google Books Ngrams, the Leeds Internet Corpus, Wikipedia, ParaCrawl and OpenSubtitles (OPUS). All lists are licensed under CC BY-SA 4.0; the credits are also in each file.
