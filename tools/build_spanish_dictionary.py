"""Build dictionaries/library/English-Spanish.*: the English-Spanish set of "Get dictionaries" (StarDict, not compressed).

Usage: build_spanish_dictionary.py <eng-spa.tei> <wn-data-spa.tab> <wn-data-eng.tab> <wn3.1.dict.tar.gz>
                                   <wordfreq-3.1.1-py3-none-any.whl>

- eng-spa.tei: the English-Spanish dictionary of WikDict in FreeDict, from Wiktionary (CC BY-SA 4.0).
- wn-data-*.tab: the Spanish WordNet of the Multilingual Central Repository 3.0 (CC BY 3.0) and the numbers of WordNet 3.0, both
  from github.com/omwn/omw-data. They are for the words that WikDict lacks.
- WordNet 3.1 of Princeton University: definitions of these words, which part of speech and which meaning is the usual one,
  inflected forms.
- How common a Spanish word is, which helps with the order of the meanings: wordfreq 3.1.1 of Robyn Speer (CC BY-SA 4.0).

The licence goes next to the files, and into the set itself as the entry 00-database-info. Only the lines of this set change in
catalog.txt.
"""
from collections import defaultdict
from pathlib import Path
import re
import sys

from build_dictionary_library import OUT, Book, clean, numbered, plain, shown
from build_word_hints import Spanish, WordNet, catalog, frequencies, wikdict

NAME, STEM = "English–Spanish", "English-Spanish"
TITLES = {"n": "sustantivo", "v": "verbo", "adj": "adjetivo", "adv": "adverbio", "pn": "nombre propio", "a": "adjetivo",
          "r": "adverbio", "interjection": "interjección", "prefix": "prefijo", "suffix": "sufijo", "preposition": "preposición",
          "postposition": "posposición", "numeral": "numeral", "pronoun": "pronombre", "conjunction": "conjunción",
          "determiner": "determinante", "article": "artículo", "particle": "partícula", "symbol": "símbolo"}
LICENCE = (
    "English–Spanish dictionary for Monoleaf.\n\n"
    "Text: the English-español FreeDict+WikDict dictionary, edition {edition} (https://freedict.org, http://www.wikdict.com/), "
    "Copyright (C) 2014-2026 Karl Bartel (WikDict), Copyright (C) 2002-2026 Wiktionary contributors, licensed under Creative "
    "Commons Attribution-ShareAlike 4.0 International (https://creativecommons.org/licenses/by-sa/4.0/). Its data come from "
    "https://www.wiktionary.org/ through DBnary (http://kaiko.getalp.org/about-dbnary/): Gilles Sérasset (2015), DBnary: "
    "Wiktionary as a Lemon-Based Multilingual Lexical Resource in RDF, Semantic Web Journal 6(4). The history of an entry of "
    "Wiktionary names its authors.\n\n"
    "Entries marked [WordNet]: Spanish words of the Multilingual Central Repository 3.0 (http://adimen.si.ehu.es/web/MCR/), "
    "licensed under Creative Commons Attribution 3.0 (https://creativecommons.org/licenses/by/3.0/): Aitor Gonzalez-Agirre, "
    "Egoitz Laparra and German Rigau (2012), Multilingual Central Repository version 3.0, Proceedings of the 6th Global WordNet "
    "Conference; as in the Open Multilingual Wordnet (https://github.com/omwn/omw-data). Their definitions, and the irregular "
    "forms of words: WordNet 3.1, Copyright 2011 by Princeton University "
    "(https://wordnet.princeton.edu/license-and-commercial-use).\n\n"
    "Changes: single words only, one entry for each word, usual meanings first (told with WordNet 3.1 and with wordfreq 3.1.1 by "
    "Robyn Speer, https://github.com/rspeer/wordfreq, CC BY-SA 4.0), at most two sounds; inflected forms lead to their word. This set is "
    "offered under the licence CC BY-SA 4.0, without any warranty.")


def groups(index: Path):
    """The words that lead to one text in a set of this library: a word and its forms."""
    raw, at, out = index.read_bytes(), 0, defaultdict(list)
    while at < len(raw):
        end = raw.index(b"\0", at)
        out[raw[end + 1:end + 9]].append(raw[at:end].decode())
        at = end + 9
    return [words for words in out.values() if len(words) > 1]


def build(source: Path, spanish_net: Path, english_net: Path, princeton: Path, wheel: Path):
    net = WordNet(princeton)
    spanish = Spanish(source, spanish_net, english_net, net, frequencies(wheel, "es"))
    parts, sounds = defaultdict(list), {}
    for word, kind, heard, senses in wikdict(source):
        word = plain(word)
        kind_there = Spanish.KINDS.get(kind)
        votes = spanish.votes(word, kind_there)

        def order(sense):  # WikDict has the meanings by the alphabet: the usual ones first
            texts, definitions = sense
            return -(spanish.usual(word, kind_there, texts, definitions) + spanish.common(texts[0]) +
                     max(votes.get(t, 0) for t in texts))
        lines = []
        for texts, definitions in sorted(senses, key=order):
            texts = [re.sub(r"^([^()]*\([^()]*\)[^()]*)\)$", r"\1", clean(t)) for t in texts]
            lines.append(", ".join(texts) + "".join(f"\n   {clean(d)}" for d in definitions))
        if not shown(word) or not lines:
            continue
        sounds.setdefault(word, " ".join(list(dict.fromkeys(heard))[:2]))
        usual = net.kinds(word)
        rank = usual.index(kind_there) if kind_there in usual else 9
        parts[word].append((rank, "\n".join(x for x in (TITLES.get(kind, ""), *numbered(lines)) if x)))
    book = Book()
    for word, found in parts.items():
        book.texts[word] = "\n".join(x for x in (sounds[word], *(t for _, t in sorted(found, key=lambda f: f[0]))) if x)
    added = 0
    for word, kinds in net.uses.items():
        if word in parts or word.capitalize() in parts or word.upper() in parts or not shown(word):
            continue
        found, own = [], word
        for kind in net.kinds(word):
            lines = []
            for sense in kinds[kind]:
                names = [n for n in net.synsets[sense][0] if n.lower() == word]
                texts = list(dict.fromkeys(spanish.synsets.get(sense, [])))
                if texts and names:
                    own = own if word in names else names[0]
                    about = re.split(r'; "', net.synsets[sense][2])[0]
                    lines.append(", ".join(texts) + f"\n   {clean(about)}")
            if lines:
                found.append("\n".join((f"{TITLES[kind]} [WordNet]", *numbered(lines))))
        if found:
            book.texts[own] = "\n".join(found)
            added += 1
    for form, bases in net.exceptions.items():  # went, better, mice
        for base in dict.fromkeys(bases.values()):
            book.lead(form, base)
    for words in groups(OUT / "WordNet.idx"):  # women, which these lists lack
        for form in words:
            if form not in book.texts and form not in net.exceptions:
                for word in words:
                    if word in book.texts:
                        book.lead(form, word)
    princeton_licence = (OUT / "WordNet-LICENSE.txt").read_text(encoding="utf-8").split("\n\nChanges for Monoleaf")[0].strip()
    edition = re.search(r"<edition>([\d.]+)</edition>", source.read_text(encoding="utf-8")[:4000])[1]
    lines = book.save(STEM, NAME, "FreeDict, WikDict, WordNet",
                      "FreeDict+WikDict and the Spanish WordNet, CC BY-SA 4.0. See the entry 00-database-info.",
                      LICENCE.format(edition=edition) + "\n\nThe licence of WordNet:\n\n" + princeton_licence)
    catalog(OUT / "catalog.txt", lines, before="family|English (WordNet")
    print(f"of them only in WordNet: {added}")


if __name__ == "__main__":
    build(*(Path(a) for a in sys.argv[1:6]))
