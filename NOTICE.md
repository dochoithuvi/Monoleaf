# Credits

Monoleaf is built from Cloud Zao's **Metalio E-Ink4-Plus** firmware:
https://github.com/CloudZao/Metalio-E-INK4-Plus (commit `6ef40d7`, v2.0.90).

The files in `overlay/main/` are modified versions of that source code. The original code is released under the
MIT license; its full text and copyright notice are in the `LICENSE` file of the Cloud Zao repository and remain in
the source tree used for every build.


The font partition image (`overlay/main/assets/fonts/font.fontpack`) contains glyphs rendered from
**Be Vietnam Pro** (https://github.com/bettergui/BeVietnamPro), © The Be Vietnam Pro Project Authors, licensed under
the SIL Open Font License 1.1 (`fonts/BeVietnamPro-OFL.txt`), and MiSans glyphs from the stock firmware's font pack.

## Dictionaries for download

The files in `dictionaries/library/` are not part of the firmware; a device downloads them when its owner asks for them. They are built by `tools/build_dictionary_library.py`, the English–Spanish set by `tools/build_spanish_dictionary.py`, of the branch `feat/atelier-1.0`. The licence of a set is next to its files, and inside the set as the entry `00-database-info`.

- **English–Vietnamese**: the English entries of the Vietnamese Wiktionary (https://vi.wiktionary.org) by its contributors, licensed under Creative Commons Attribution-ShareAlike 4.0 (https://creativecommons.org/licenses/by-sa/4.0/). Most of them were imported, with his permission, from the English-Vietnamese database of the Free Vietnamese Dictionary Project of Ho Ngoc Duc, © 1997-2003 The Free Vietnamese Dictionary Project (https://vi.wiktionary.org/wiki/Wiktionary:Nguồn_gốc/FVDP). Data read with Wiktextract (https://kaikki.org/viwiktionary/). Words that are missing there are in `dictionaries/additions/English-Vietnamese.txt` of that branch: from the translations of the English Wiktionary (https://en.wiktionary.org) by its contributors, CC BY-SA 4.0, and, marked [Monoleaf] in the set, written for Monoleaf with the help of a language model. The set is offered under the same licence.
- **English–Spanish**: the English-español FreeDict+WikDict dictionary (https://freedict.org, http://www.wikdict.com/), © 2014-2026 Karl Bartel (WikDict), © 2002-2026 Wiktionary contributors, with data of Wiktionary read through DBnary (http://kaiko.getalp.org/about-dbnary/), licensed under CC BY-SA 4.0. Words that it lacks are from the Spanish WordNet of the **Multilingual Central Repository 3.0** (http://adimen.si.ehu.es/web/MCR/; Aitor Gonzalez-Agirre, Egoitz Laparra and German Rigau, GWC 2012), licensed under Creative Commons Attribution 3.0 (https://creativecommons.org/licenses/by/3.0/), as in the Open Multilingual Wordnet (https://github.com/omwn/omw-data), with definitions of WordNet 3.1. The order of the meanings was made with WordNet 3.1 and wordfreq (below). The set is offered under CC BY-SA 4.0.
- **WordNet 3.1**, © 2011 by Princeton University, under the WordNet licence (`dictionaries/library/WordNet-LICENSE.txt`).
- **Word hints** (`Word-Hints-*.hints`), built by `tools/build_word_hints.py`. The Vietnamese meanings are from the Vietnamese Wiktionary as above, some written for Monoleaf with the help of a language model (CC BY-SA 4.0), the English ones were written for Monoleaf with the help of a language model (`dictionaries/additions/Word-Hints-English.txt` of the same branch, CC BY-SA 4.0) or are from WordNet 3.1 as above, the Spanish ones from FreeDict+WikDict and the Multilingual Central Repository 3.0 as above; those that were not written for Monoleaf were chosen by a program and shortened. How rare a word is comes from **wordfreq** 3.1.1 by Robyn Speer (https://github.com/rspeer/wordfreq): code under Apache-2.0, data under Creative Commons Attribution-ShareAlike 4.0, with data of SUBTLEX (Marc Brysbaert and others), Google Books Ngrams, the Leeds Internet Corpus, Wikipedia, ParaCrawl and OpenSubtitles (OPUS). All lists are licensed under CC BY-SA 4.0; the credits are also in each file.
