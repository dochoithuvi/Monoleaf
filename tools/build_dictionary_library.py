"""Build dictionaries/library: the sets offered by "Get dictionaries" on the device (StarDict, not compressed).

Usage: build_dictionary_library.py <raw-wiktextract-data.jsonl.gz of kaikki.org/viwiktionary> <wn3.1.dict.tar.gz>

- English-Vietnamese: the English entries of the Vietnamese Wiktionary (CC BY-SA 4.0). Most of them come from the Free
  Vietnamese Dictionary Project of Ho Ngoc Duc, who allowed it: vi.wiktionary.org/wiki/Wiktionary:Nguồn_gốc/FVDP
  Common words that are missing there ("new", "problem") are in dictionaries/additions/English-Vietnamese.txt.
- WordNet 3.1 of Princeton University (WordNet licence).

The licence goes next to the files, and into the set itself as the entry 00-database-info. An inflected form leads to
the entry of its word: a second line of the index points to the text that is there already, so it costs no space.
"""
from collections import defaultdict
from pathlib import Path
import gzip
import hashlib
import json
import re
import struct
import sys
import tarfile

from build_word_hints import catalog

OUT = Path(__file__).resolve().parents[1] / "dictionaries/library"
SPACE = re.compile(r"\s+")


def clean(text: str) -> str:
    # What is left of old markup: [[]], [[|]], [[Mỹ><thgt]].
    text = re.sub(r"\[\[([^\]]*)\]\]", lambda m: "" if not m[1] or re.search(r"[|<>]", m[1]) else m[1], text)
    return SPACE.sub(" ", text).strip()


def plain(word: str) -> str:
    """The apostrophe and hyphen that the device looks for."""
    return word.replace("\u2019", "'").replace("\u2010", "-").replace("\u2011", "-")


def shown(word: str) -> bool:
    """One word, as a held finger finds it in a book. Groups of words would only make the download longer."""
    return 0 < len(word.encode()) < 200 and not re.search(r"\s", word) and any(c.isalnum() for c in word)


class Book:
    def __init__(self):
        self.texts = {}                 # word -> text
        self.leads = defaultdict(list)  # inflected form -> its words, in the order they were met

    def lead(self, form: str, word: str):
        if form != word and shown(form) and word not in self.leads[form]:
            self.leads[form].append(word)

    def save(self, stem: str, name: str, note: str, about: str, licence: str) -> list:
        text, index, places = bytearray(), [], {}

        def add(word: str, data: str):
            data = data.encode()
            index.append((word, len(text), len(data)))
            text.extend(data)
            return index[-1][1:]

        for word, data in sorted(self.texts.items()):
            places[word] = add(word, data)
        count = len(self.texts)
        for form, words in sorted(self.leads.items()):
            words = [w for w in words if w in places]
            if not words:
                continue
            if form not in places:
                add(form, "→ " + ", ".join(words))
            index.extend((form, *places[w]) for w in words)
        add("00-database-info", licence)
        # The order of StarDict: without the case of ASCII letters, then by bytes. Entries of one word stay as they are.
        def order(entry):
            raw = entry[0].encode()
            return bytes(c + 32 if 65 <= c <= 90 else c for c in raw), raw
        index.sort(key=order)
        packed = b"".join(w.encode() + b"\0" + struct.pack(">II", at, size) for w, at, size in index)
        info = (f"StarDict's dict ifo file\nversion=2.4.2\nbookname={name}\nwordcount={len(index)}\n"
                f"idxfilesize={len(packed)}\nsametypesequence=m\ndescription={about}\n").encode()
        assert len(info) < 4096
        lines = [f"family|{name}|{note}"]
        for extension, data in ((".dict", bytes(text)), (".idx", packed), (".ifo", info)):
            (OUT / (stem + extension)).write_bytes(data)
            lines.append(f"file|{stem}{extension}|{len(data)}|{hashlib.sha256(data).hexdigest()}")
        (OUT / f"{stem}-LICENSE.txt").write_text(licence + "\n", encoding="utf-8")
        print(f"{stem}: {count} words, {len(index)} lines of the index, {len(text)} + {len(packed)} bytes")
        return lines


def numbered(lines: list) -> list:
    return lines if len(lines) == 1 else [f"{i}. {line}" for i, line in enumerate(lines, 1)]


def vietnamese(source: Path) -> Book:
    book, found = Book(), defaultdict(lambda: {"sound": "", "parts": []})
    with gzip.open(source, "rt", encoding="utf-8") as lines:
        for line in lines:
            entry = json.loads(line)
            word = plain(entry.get("word", ""))
            if entry.get("lang_code") != "en" or not shown(word):
                continue
            for form in entry.get("forms", []):
                if "romanization" not in form.get("tags", []):
                    book.lead(plain(form.get("form", "")), word)
            senses = []
            for sense in entry["senses"]:
                for base in sense.get("form_of", []):
                    book.lead(word, plain(base["word"]))
                gloss = clean("; ".join(sense.get("glosses", [])))
                if not gloss:
                    continue
                labels = [clean(x) for x in sense.get("raw_tags", []) if clean(x)]
                senses.append([(f"({', '.join(labels)}) " if labels else "") + gloss] +
                              [f"   {clean(x['text'])}" + (f" — {clean(x['translation'])}" if x.get("translation") else "")
                               for x in sense.get("examples", [])[:3] if x.get("text")])
            if not senses:
                continue
            here = found[word]
            sounds = [clean(x["ipa"]) for x in entry.get("sounds", []) if x.get("ipa")]
            sounds = [x for x in sounds if x[:1] in "/["] or [f"/{x}/" for x in sounds]
            here["sound"] = here["sound"] or next(iter(sounds), "")
            heads = numbered([s[0] for s in senses])
            here["parts"].append("\n".join([entry.get("pos_title") or "", *(
                "\n".join([head, *s[1:]]) for head, s in zip(heads, senses))]).strip())
    for word, here in found.items():
        book.texts[word] = "\n".join(x for x in (here["sound"], *here["parts"]) if x)
    return book


def additions(book: Book, source: Path) -> int:
    """Words that the set does not have. What it has stays as it is."""
    titles = {"n": "Danh từ", "v": "Động từ", "a": "Tính từ", "r": "Phó từ", "i": "Thán từ", "p": "Giới từ", "pn": "Danh từ riêng",
              "x": ""}
    count = 0
    for line in source.read_text(encoding="utf-8").splitlines():
        if line.startswith("#"):
            continue
        word, who, *parts = line.split("\t")
        assert shown(word) and who in ("W", "M", ">"), line
        if word in book.texts:
            continue
        if who == ">":
            assert parts[0] in book.texts, line
            book.lead(word, parts[0])
        else:
            assert parts and len(parts) % 2 == 0, line
            mark = " [Monoleaf]" if who == "M" else ""
            book.texts[word] = "\n".join("\n".join(x for x in ((titles[kind] + mark).strip(), *numbered(meanings.split(" | "))) if x)
                                        for kind, meanings in zip(parts[::2], parts[1::2]))
        count += 1
    return count


def wordnet(source: Path):
    kinds = (("noun", "noun"), ("verb", "verb"), ("adj", "adjective"), ("adv", "adverb"))
    book, parts = Book(), defaultdict(list)
    with tarfile.open(source) as tar:
        def read(name):
            return tar.extractfile(f"dict/{name}").read()
        licence = "\n".join(re.sub(r"^ +\d+ ?", "", line).rstrip() for line in
                            read("data.noun").decode("ascii").split("\n") if line.startswith("  "))
        for rank, (kind, title) in enumerate(kinds):
            data = read("data." + kind)
            for line in read("index." + kind).decode("ascii").splitlines():
                if line.startswith(" "):
                    continue
                fields = line.split()
                lemma, senses = fields[0], int(fields[2])
                if "_" in lemma:
                    continue
                tagged, offsets = int(fields[-senses - 1]), fields[-senses:]
                by_case = defaultdict(list)  # "may" and "May" are two words
                for offset in offsets:
                    at = int(offset)
                    record, gloss = data[at:data.index(b"\n", at)].decode("ascii").split(" | ", 1)
                    record = record.split(" ")
                    names = [re.sub(r"\((a|p|ip)\)$", "", record[4 + 2 * i]) for i in range(int(record[3], 16))]
                    own = next(n for n in names if n.lower() == lemma)
                    others = [n.replace("_", " ") for n in names if n.lower() != lemma]
                    gloss = re.sub(r"`([^`']+)'", "\u201c\\1\u201d", clean(gloss))
                    by_case[own].append(gloss + (f"\n   = {', '.join(others)}" if others else ""))
                for own, glosses in by_case.items():
                    parts[own].append((-tagged, rank, "\n".join([title, *numbered(glosses)])))
            for line in read(kind + ".exc").decode("ascii").splitlines():
                form, *bases = line.split()
                for base in bases:
                    if "_" not in form + base:
                        book.lead(form, base)
    for word, found in parts.items():
        book.texts[word] = "\n".join(text for _, _, text in sorted(found))
    return book, licence


def build(wiktionary: Path, princeton: Path):
    OUT.mkdir(parents=True, exist_ok=True)
    english, licence = wordnet(princeton)
    viet = vietnamese(wiktionary)
    for form, words in english.leads.items():  # went, better, mice
        for word in words:
            viet.lead(form, word)
    for form, words in list(viet.leads.items()):  # women, which the lists of WordNet lack
        for word in words:
            if not re.search(r"(s|ed|ing|er|est)$", form):
                english.lead(form, word)
    print("added:", additions(viet, OUT.parent / "additions/English-Vietnamese.txt"))
    catalog(OUT / "catalog.txt", viet.save(
        "English-Vietnamese", "English–Vietnamese", "Wiktionary, Ho Ngoc Duc",
        "English entries of the Vietnamese Wiktionary, CC BY-SA 4.0. See the entry 00-database-info.",
        "English–Vietnamese dictionary for Monoleaf.\n\n"
        "Text: the English entries of the Vietnamese Wiktionary (https://vi.wiktionary.org) by its contributors, "
        "licensed under Creative Commons Attribution-ShareAlike 4.0 International "
        "(https://creativecommons.org/licenses/by-sa/4.0/). The history of an entry names its authors.\n\n"
        "Most entries were imported with permission from the English-Vietnamese database of the Free Vietnamese "
        "Dictionary Project, compiled by Ho Ngoc Duc and other members of the project, "
        "Copyright (C) 1997-2003 The Free Vietnamese Dictionary Project: "
        "https://vi.wiktionary.org/wiki/Wiktionary:Nguồn_gốc/FVDP\n\n"
        "Read with the data of https://kaikki.org/viwiktionary/ (Wiktextract).\n\n"
        "Words that were missing there: from the translations of the English Wiktionary (https://en.wiktionary.org) by its "
        "contributors, under the same licence. Entries marked [Monoleaf] were written for this set with the help of a "
        "language model and were not checked by a translator.\n\n"
        "Changes: single words only, at most three examples for a meaning, no links, sounds or histories of words; "
        "inflected forms lead to their word, irregular ones with the lists of WordNet 3.1, "
        "Copyright 2011 by Princeton University. This set is offered under the same licence, CC BY-SA 4.0, "
        "without any warranty."))
    catalog(OUT / "catalog.txt", english.save(
        "WordNet", "English (WordNet 3.1)", "Definitions, synonyms",
        "WordNet 3.1 Copyright 2011 by Princeton University. See the entry 00-database-info for the licence.",
        licence + "\n\nChanges for Monoleaf: single words only, turned into one entry for each word."))


if __name__ == "__main__":
    build(Path(sys.argv[1]), Path(sys.argv[2]))
