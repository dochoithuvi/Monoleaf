"""Build dictionaries/library/Word-Hints-*.hints: the short meanings that the reader writes above rare English words.

Usage: build_word_hints.py <English-Vietnamese.dict> <wn3.1.dict.tar.gz> <wordfreq-3.1.1-py3-none-any.whl> <output folder>

- How common a word is: wordfreq 3.1.1 of Robyn Speer (data CC BY-SA 4.0).
- Vietnamese: the first fitting meaning of the English-Vietnamese set of this library (CC BY-SA 4.0). Its .idx is next to it.
- English: a more common word with the same or a wider meaning, else a short definition, from WordNet 3.1.
- Which part of speech a word mostly has, and which word an inflected form belongs to: WordNet 3.1.

A list is read by business/reader/monoleaf_word_hints.h:
  "MLHINTS1", then little-endian u32: words, blocks, bytes of words, bytes of texts, FNV-1a of these numbers and of all that follows
  blocks of 16 words: u32 where each begins in the words
  words, sorted by bytes: u8 letters shared with the word before (0 for the first of a block), u8 further letters, these
  letters, u8 how rare (1 the rarest ... 4; bit 7: also a name), u24 where its text begins
  texts, UTF-8, each ended by a zero byte; the first one names the sources and the licence
"""
from collections import defaultdict
from pathlib import Path
import gzip
import math
import re
import struct
import sys
import tarfile
import zipfile

BLOCK = 16
KINDS = (("noun", "n"), ("verb", "v"), ("adj", "a"), ("adv", "r"))
# A word is this rare when its Zipf frequency (10 to the power of it: times in a billion words) is below ...
RARE = (2.75, 3.25, 3.75, 4.5)
MOST_LETTERS = {"vi": 20, "en": 25}
MOST_DEFINITION = 32


def unpack(raw: bytes):
    """The little of MessagePack that wordfreq uses."""
    def read(at):
        c = raw[at]
        if c < 0x80:
            return c, at + 1
        if c < 0x90 or c in (0xDE, 0xDF):
            n, at = (c & 15, at + 1) if c < 0x90 else (int.from_bytes(raw[at + 1:at + (3 if c == 0xDE else 5)], "big"),
                                                         at + (3 if c == 0xDE else 5))
            out = {}
            for _ in range(n):
                key, at = read(at)
                out[key], at = read(at)
            return out, at
        if c < 0xA0 or c in (0xDC, 0xDD):
            n, at = (c & 15, at + 1) if c < 0xA0 else (int.from_bytes(raw[at + 1:at + (3 if c == 0xDC else 5)], "big"),
                                                         at + (3 if c == 0xDC else 5))
            out = []
            for _ in range(n):
                item, at = read(at)
                out.append(item)
            return out, at
        if c < 0xC0:
            size, at = c & 31, at + 1
        elif c in (0xD9, 0xDA):
            wide = 1 if c == 0xD9 else 2
            size, at = int.from_bytes(raw[at + 1:at + 1 + wide], "big"), at + 1 + wide
        elif c in (0xCC, 0xCD, 0xCE):
            wide = 1 << (c - 0xCC)
            return int.from_bytes(raw[at + 1:at + 1 + wide], "big"), at + 1 + wide
        else:
            raise ValueError(f"MessagePack type {c:#x}")
        return raw[at:at + size].decode("utf-8"), at + size
    return read(0)[0]


def frequencies(wheel: Path) -> dict:
    """word -> times in a billion"""
    with zipfile.ZipFile(wheel) as archive:
        packed = unpack(gzip.decompress(archive.read("wordfreq/data/large_en.msgpack.gz")))
    assert packed[0]["format"] == "cB"
    # List number i has the words with a frequency of -i centibels.
    return {word: 10 ** (9 - i / 100) for i, words in enumerate(packed[1:]) for word in words}


class WordNet:
    def __init__(self, source: Path):
        self.uses, self.mostly = defaultdict(dict), defaultdict(set)  # mostly: the first meaning as each part of speech
        self.satellites, self.things = set(), set()
        self.synsets, self.names, self.exceptions = {}, set(), defaultdict(dict)
        with tarfile.open(source) as tar:
            def read(name):
                return tar.extractfile(f"dict/{name}").read().decode("ascii")
            for title, kind in KINDS:
                for line in read("data." + title).splitlines():
                    if line.startswith("  "):
                        continue
                    record, gloss = line.split(" | ", 1)
                    record = record.split(" ")
                    count = int(record[3], 16)
                    words = [re.sub(r"\((a|p|ip)\)$", "", record[4 + 2 * i]).replace("_", " ") for i in range(count)]
                    at = 4 + 2 * count
                    pointers = [(record[at + 1 + 4 * i], record[at + 2 + 4 * i], record[at + 3 + 4 * i].replace("s", "a"))
                                for i in range(int(record[at]))]
                    self.synsets[kind, record[0]] = (words, pointers, gloss.strip())
                    if record[2] == "s":
                        self.satellites.add((kind, record[0]))
                    # animal, artifact, body, food, object, person, plant, substance
                    if kind == "n" and record[1] in ("05", "06", "08", "13", "17", "18", "20", "27"):
                        self.things.add((kind, record[0]))
                    self.names.update(w.lower() for w in words if w[:1].isupper() and " " not in w)
                for line in read("index." + title).splitlines():
                    if line.startswith(" "):
                        continue
                    fields = line.split()
                    senses = int(fields[2])
                    self.mostly[fields[0].replace("_", " ")].add((kind, fields[-senses]))
                    if "_" not in fields[0]:
                        self.uses[fields[0]][kind] = [(kind, x) for x in fields[-senses:]]
                for line in read(title + ".exc").splitlines():
                    form, *bases = line.split()
                    for base in bases:
                        if "_" not in form + base:
                            self.exceptions[form].setdefault(kind, base)
            counts = defaultdict(int)
            for line in read("cntlist.rev").splitlines() if "dict/cntlist.rev" in tar.getnames() else ():
                sense, _, count = line.split()
                lemma, rest = sense.split("%")
                counts[lemma, {"1": "n", "2": "v", "3": "a", "4": "r", "5": "a"}[rest[0]]] += int(count)
        self.counts = counts

    def common(self, word: str) -> bool:
        """Has a meaning that is no name."""
        return any(any(w == word for w in self.synsets[s][0]) for senses in self.uses.get(word, {}).values() for s in senses)

    def kinds(self, word: str) -> list:
        """Its parts of speech, the usual one first."""
        order = "nvar"
        return sorted(self.uses.get(word, {}), key=lambda k: (-self.counts[word, k], order.index(k)))

    def bases(self, form: str) -> dict:
        """part of speech -> the word that this is a form of"""
        out = dict(self.exceptions.get(form, {}))
        rules = (("n", "ses", "s"), ("n", "xes", "x"), ("n", "zes", "z"), ("n", "ches", "ch"), ("n", "shes", "sh"),
                 ("n", "ies", "y"), ("n", "men", "man"), ("n", "s", ""),
                 ("v", "ies", "y"), ("v", "es", "e"), ("v", "es", ""), ("v", "s", ""), ("v", "ed", "e"), ("v", "ed", ""),
                 ("v", "ing", "e"), ("v", "ing", ""), ("a", "er", ""), ("a", "est", ""), ("a", "er", "e"), ("a", "est", "e"))
        for kind, end, base in rules:
            if kind not in out and form.endswith(end) and len(form) > len(end) + 1:
                word = form[:-len(end)] + base
                if kind in self.uses.get(word, {}) and not form.endswith("ss"):
                    out[kind] = word
                elif len(word) > 3 and word[-1] == word[-2] and kind in self.uses.get(word[:-1], {}):
                    out[kind] = word[:-1]
        return out


VI_KINDS = (("danh từ", "n"), ("nội động từ", "v"), ("ngoại động từ", "v"), ("động từ", "v"), ("tính từ", "a"),
            ("phó từ", "r"), ("trạng từ", "r"), ("trợ động từ", ""), ("giới từ", ""), ("liên từ", ""), ("thán từ", ""),
            ("đại từ", ""), ("mạo từ", ""), ("từ hạn định", ""))


def vietnamese(dictionary: Path) -> dict:
    """word -> [(part of speech, meaning)] in the order of the dictionary"""
    index, text = dictionary.with_suffix(".idx").read_bytes(), dictionary.read_bytes()
    out, at = defaultdict(list), 0
    texts = defaultdict(list)
    while at < len(index):
        end = index.index(b"\0", at)
        begin, size = struct.unpack(">II", index[end + 1:end + 9])
        texts[begin, size].append(index[at:end].decode())
        at = end + 9
    # Inflected forms lead to the text of their word. The texts are in the order of the words they belong to.
    ordered = sorted(texts)
    after = [chr(0x10FFFF)] * (len(ordered) + 1)
    for i in range(len(ordered) - 1, -1, -1):
        after[i] = texts[ordered[i]][0] if len(texts[ordered[i]]) == 1 and texts[ordered[i]][0] < after[i + 1] else after[i + 1]
    alone = {words[0] for words in texts.values() if len(words) == 1}  # "mice" has a text of its own
    before = ""
    for i, (begin, size) in enumerate(ordered):
        words = texts[begin, size]
        words = [w for w in words if w not in alone] or words if len(words) > 1 else words
        word = min([w for w in words if before < w < after[i + 1]] or words, key=len)
        if len(words) == 1:
            before = word
        kind = None
        for line in text[begin:begin + size].decode().split("\n"):
            low = line.lower().strip()
            title = next((k for name, k in VI_KINDS if low.startswith(name)), None)
            if title is not None and len(low) < 60 and not re.match(r"\d+\. ", line):
                kind = title
            elif kind is not None and line and not line.startswith("   ") and not line.startswith("/"):
                out[word].append((kind, re.sub(r"^\d+\. ", "", line)))
    return out


def syllables(text: str) -> list:
    return re.findall(r"[^\W\d_]+", text.lower())


class Vietnamese:
    """Which meaning of the dictionary is the usual one? Its order does not tell. The words that WordNet has for the first
    meanings of the English word do: their Vietnamese meanings share words with the right one."""

    def __init__(self, viet: dict, net: "WordNet"):
        self.viet, self.net = viet, net
        self.in_words = defaultdict(int)
        for meanings in viet.values():
            for syllable in {x for _, text in meanings for x in syllables(text)}:
                self.in_words[syllable] += 1
        self.total = len(viet)

    def weight(self, syllable: str) -> float:
        return math.log(self.total / (1 + self.in_words[syllable]))

    def around(self, word: str, kind: str) -> dict:
        """syllable -> how strongly the neighbours of the word speak for it"""
        out = defaultdict(float)
        for rank, sense in enumerate(self.net.uses.get(word, {}).get(kind, [])[:2]):
            words, pointers, _ = self.net.synsets[sense]
            near = [(n, 1.0) for n in words] + [(n, 0.6) for sign, at, k in pointers if sign in "@&"
                                                for n in self.net.synsets[k, at][0][:3]]
            for name, share in near:
                if name != word and " " not in name:
                    own = {x for k, text in self.viet.get(name.lower(), [])[:6] if k == kind for x in syllables(text)}
                    for syllable in own:
                        out[syllable] = max(out[syllable], share * (1.0 if rank == 0 else 0.6))
        return out

    def hint(self, word: str, kind: str):
        best, near = None, None
        for order, (own, text) in enumerate(m for m in self.viet.get(word, []) if m[0] == kind):
            if re.search(r"\b(của|như) [a-z]+\.?$", text) and \
                    re.search(r"(quá khứ|số nhiều|ngôi thứ|so sánh|phân từ|như)", text.lower()):
                continue
            label = bool(re.match(r"\s*\((?![^)]*thuộc)[^)]*\)", text)) or bool(re.search(r"\([^)]*(học|hàng hải|từ lóng)\)", text))
            for i, short in self.parts(text):
                near = self.around(word, kind) if near is None else near
                own_words = syllables(short)
                weights = sum(self.weight(x) for x in own_words) or 1
                fits = sum(self.weight(x) * near.get(x, 0) for x in own_words) / weights
                score = min(order, 6) * 0.8 + i * 0.7 + label * 2 - fits * 5
                if best is None or score < best[0]:
                    best = (score, short)
        return best[1] if best else None

    @staticmethod
    def parts(text: str):
        for _ in range(3):  # also one inside another
            text = re.sub(r"\([^()]*\)|\[[^\[\]]*\]", " ", text)
        text = re.sub(r"[(\[].*", " ", text)
        text = re.sub(r"\.\.\.|…", ", ", text)
        parts = [re.sub(r"\s+", " ", p).strip(" .-–:'\"“”") for p in re.split(r"[,;:/=]|\. |\bhoặc\b", text)]
        parts = [p for p in parts if p and not re.search(r"[(){}\[\]|<>_]", p) and not p.lower().startswith("của ")
                 and not re.fullmatch(r"[a-zA-Z]{5,}", p)]  # another English word
        limit = MOST_LETTERS["vi"]
        for i, short in enumerate(parts[:4]):
            for lead in ("một cách ", "tình trạng ", "trạng thái ", "hành động ", "người mà "):
                if len(short) > limit and short.lower().startswith(lead):
                    short = short[len(lead):]
            if 1 < len(short) <= limit:
                short = short[0].lower() + short[1:] if not short[1:2].isupper() else short
                # A second word makes the meaning clearer when both are very short.
                if i + 1 < len(parts) and len(short) + len(parts[i + 1]) + 2 <= 13:
                    short += ", " + parts[i + 1][0].lower() + parts[i + 1][1:]
                yield i, short


# A long definition may end before one of these words, by part of speech: "small shallow dish | for holding a cup".
# What comes after "of", "to" or a preposition that belongs to a verb or an adjective cannot go.
CUT_BEFORE = {"n": set("that which who whose where when for with used having made by from in on at usually especially typically often "
                       "such worn covering consisting containing characterized intended designed located".split()),
              "v": set("by with in when while as so usually especially often".split()), "a": set("especially usually often as".split())}
CUT_BEFORE["r"] = CUT_BEFORE["a"]
# A definition that is cut may not hold one of these, whose own words would be missing, nor end with one of those.
OPEN = set("that which who whose where when while is are to be being having either both not".split())
NO_END = set("a an the be being very any some its his their one more less another all part and or of to in on at by from for with as "
             "into than usually especially often such used".split())
VAGUE = set("express move change act make be have get do communicate treat cause give go say use put take person artifact whole "
            "object thing substance matter organism food device instrument structure place part unit group work".split())


class English:
    def __init__(self, net: WordNet, zipf):
        self.net, self.zipf = net, zipf

    @staticmethod
    def shorter(gloss: str, kind: str):
        """A definition, or a beginning of it that says enough by itself, or None."""
        text = re.sub(r"^(\([^)]*\)\s*)+", "", gloss)
        text = re.split(r"; |: ", text)[0]
        whole = not re.search(r"\([^)]*\)?.*\w", text)  # words in brackets cut it, too
        text = re.split(r"\s*\(", text)[0].strip(" ;:,\"")
        text = re.sub(r"^(a|an|the|to|of or) ", "", text)
        if re.search(r"\b(usage|in combination|e\.g\.?|i\.e\.?)(\W|$)|\b(much|with|for|in|the|a|or|and)$", text) or \
                (kind != "v" and text.endswith(" of")):
            return None
        if re.match(r"(any|one|either|each) of |.*\b(terms?|name|word|abbreviation) (for|of|used)\b", text):
            return None
        words = text.split()
        if len(text) <= MOST_DEFINITION:
            return text if words and (whole or (len(words) > 1 and words[-1] not in NO_END)) else None
        for end in range(len(words) - 1, 1, -1):  # one word would say too little, or something else
            part, last = " ".join(words[:end]), words[end - 1]
            if len(part) > MOST_DEFINITION or not (last.endswith(",") or words[end] in CUT_BEFORE[kind]):
                continue
            if last.strip(",") not in NO_END and not re.search(r"(ed|ing)$", last) and not OPEN & set(words[:end]):
                return part.strip(",")
        return None

    def hint(self, word: str, kind: str):
        own = self.zipf(word)
        stem = word[:5]
        for order, sense in enumerate(self.net.uses[word][kind][:2]):
            words, pointers, gloss = self.net.synsets[sense]
            if word not in words:
                continue  # the name
            if re.search(r"\b(obscene|vulgar|offensive|slurs?|disparaging|derogatory)\b", gloss):
                return None  # nothing to print over a page

            def usable(names, least, of=(sense,)):
                # Only words that mostly mean this: "blow" also means "squander", but nobody would think of it.
                names = [n for n in names if self.net.mostly.get(n, set()) & set(of) and n not in VAGUE]
                names = [n for n in names if n != word and n.islower() and not n.startswith(stem) and len(n) <= MOST_LETTERS["en"]]
                names = [n for n in names if not (" " in n and len(n) > 14)]
                rated = [(min(self.zipf(part) for part in n.split()), n) for n in names]
                rated = [r for r in rated if r[0] >= least]
                return max(rated)[1] if rated else None

            found = usable(words, max(own + 0.8, 3.6))
            if found:
                return found
            near = [(k, at) for sign, at, k in pointers if sign == "&" and sense in self.net.satellites]
            found = usable([n for x in near for n in self.net.synsets[x][0]], max(own + 0.8, 3.8), near)
            if found:
                return found
            definition = self.shorter(gloss, kind)
            if definition and stem not in definition:
                return definition
            wider = [(k, at) for sign, at, k in pointers if sign == "@"]
            found = usable([n for x in wider for n in self.net.synsets[x][0]], max(own + 0.5, 3.4), wider)
            if found and kind == "v":
                return found
            if found and sense in self.net.things:
                return "kind of " + found if len(found) <= 14 else found
        return None


CREDITS = {
    "vi": "English-Vietnamese word hints for Monoleaf, made with tools/build_word_hints.py of "
          "https://github.com/dochoithuvi/Monoleaf. Licence: Creative Commons Attribution-ShareAlike 4.0 International "
          "(https://creativecommons.org/licenses/by-sa/4.0/), without any warranty.\n\n"
          "Meanings, shortened: the English entries of the Vietnamese Wiktionary (https://vi.wiktionary.org) by its "
          "contributors; most of them come from the Free Vietnamese Dictionary Project of Ho Ngoc Duc, Copyright (C) "
          "1997-2003 The Free Vietnamese Dictionary Project.\n\n",
    "en": "English word hints for Monoleaf, made with tools/build_word_hints.py of "
          "https://github.com/dochoithuvi/Monoleaf. Licence: Creative Commons Attribution-ShareAlike 4.0 International "
          "(https://creativecommons.org/licenses/by-sa/4.0/), without any warranty; for the meanings also the licence of "
          "WordNet.\n\nMeanings, shortened: WordNet 3.1.\n\n",
}
SOURCES = ("Forms, parts of speech and the usual meaning of a word: WordNet 3.1, Copyright 2011 by Princeton University "
           "(https://wordnet.princeton.edu/license-and-commercial-use).\n\n"
           "How common a word is: wordfreq 3.1.1 by Robyn Speer (https://github.com/rspeer/wordfreq), data under CC BY-SA "
           "4.0, from many sources, among them Google Books Ngrams (http://books.google.com/ngrams), Wikipedia, the Leeds "
           "Internet Corpus, ParaCrawl, OpenSubtitles (http://www.opensubtitles.org/) through OPUS, and the freely "
           "available word lists SUBTLEX by Marc Brysbaert et al. "
           "(http://crr.ugent.be/programs-data/subtitle-frequencies).")


def pack(entries: dict, about: str) -> bytes:
    texts, places = bytearray(about.encode() + b"\0"), {}  # the credits stay with the list
    for text in sorted({t for t, _ in entries.values()}):
        places[text] = len(texts)
        texts += text.encode() + b"\0"
    assert len(texts) < 1 << 24
    words, blocks, before = bytearray(), [], b""
    ordered = sorted((w.encode(), v) for w, v in entries.items())
    for i, (word, (text, rare)) in enumerate(ordered):
        shared = 0
        if i % BLOCK == 0:
            blocks.append(len(words))
        else:
            while shared < min(len(word), len(before)) and word[shared] == before[shared]:
                shared += 1
        words += bytes((shared, len(word) - shared)) + word[shared:] + bytes((rare,)) + places[text].to_bytes(3, "little")
        before = word
    body = b"".join(struct.pack("<I", b) for b in blocks) + bytes(words) + bytes(texts)
    total = 2166136261
    numbers = struct.pack("<4I", len(ordered), len(blocks), len(words), len(texts))
    for byte in numbers + body:
        total = (total ^ byte) * 16777619 & 0xFFFFFFFF
    return b"MLHINTS1" + numbers + struct.pack("<I", total) + body


def lists(dictionary: Path, princeton: Path, wheel: Path) -> dict:
    """language -> {word: (text, how rare)}"""
    often, net, viet = frequencies(wheel), WordNet(princeton), vietnamese(dictionary)
    simple = re.compile(r"[a-z]+(?:['-][a-z]+)*\Z")
    forms = defaultdict(dict)  # form -> part of speech -> word
    for form in often:
        if simple.match(form) and len(form) > 2:
            bases = net.bases(form)
            if bases:
                forms[form] = bases
    family = defaultdict(float)  # a word is as common as all its forms together
    for word in set(net.uses) | set(viet):
        family[word] += often.get(word, 0)
    for form, bases in forms.items():
        for base in set(bases.values()) - {form}:
            family[base] += often[form] / len(set(bases.values()))

    def zipf(word):
        return math.log10(max(family.get(word, 0), often.get(word, 0), 1))
    english, vietnam = English(net, zipf), Vietnamese(viet, net)

    def rare(word):
        z = zipf(word)
        return next((i + 1 for i, most in enumerate(RARE) if z < most), 0)

    def viet_hint(word, kinds):
        for kind in kinds:
            found = vietnam.hint(word, kind)
            if found:
                return found
        return None

    def english_hint(word, kinds):
        for kind in kinds:
            if kind in net.uses.get(word, {}):
                found = english.hint(word, kind)
                if found:
                    return found
        return None

    out = {"vi": {}, "en": {}}
    candidates = {w for w in set(net.uses) | set(viet) | set(forms) if simple.match(w) and 3 <= len(w) <= 24 and w in often}
    for word in candidates:
        own_kinds = net.kinds(word)
        bases = forms.get(word, {})
        for language, hint in (("vi", viet_hint), ("en", english_hint)):
            known = [k for k in dict.fromkeys(k for k, _ in viet.get(word, []) if k)] if language == "vi" else []
            text = None
            # "reeling" is mostly "reel" and only then a word of its own.
            verb_form = bases.get("v") if re.search(r"(ed|ing)$", word) or word in net.exceptions else None
            # "jagged" is more common than "jag": a word of its own.
            own_word = own_kinds and often[word] > 1.5 * often.get(verb_form or "", 0)
            if verb_form and verb_form != word and not net.counts[word, "a"] and not net.counts[word, "n"] and not own_word:
                level, text = rare(verb_form), hint(verb_form, "v")
                if not level:
                    continue
            if text is None and (own_kinds or known):
                level = rare(word)
                text = hint(word, own_kinds + [k for k in known if k not in own_kinds])
            if text is None and not own_word:
                for kind, base in bases.items():
                    if base != word and (level := rare(base)):
                        text = hint(base, kind)
                        break
            if text is None or not level or text.lower() == word:
                continue
            # A form is never rarer than its word.
            level = max([level] + [rare(b) or 9 for b in bases.values()])
            if level == 9:
                continue
            name = word in net.names
            if name and not net.common(word) and language == "en":
                continue
            out[language][word] = (text, level | (0x80 if name else 0))
    return out


def main(dictionary: Path, princeton: Path, wheel: Path, folder: Path):
    folder.mkdir(parents=True, exist_ok=True)
    for language, entries in lists(dictionary, princeton, wheel).items():
        about = CREDITS[language] + SOURCES
        data = pack(entries, about)
        name = {"vi": "Word-Hints-Vietnamese", "en": "Word-Hints-English"}[language]
        (folder / f"{name}.hints").write_bytes(data)
        (folder / f"{name}-LICENSE.txt").write_text(about + "\n", encoding="utf-8")
        by_level = [sum(1 for _, r in entries.values() if r & 0x7F == i) for i in range(1, len(RARE) + 1)]
        print(f"{name}: {len(entries)} words {by_level}, {len(data)} bytes")


if __name__ == "__main__":
    main(*(Path(a) for a in sys.argv[1:5]))
