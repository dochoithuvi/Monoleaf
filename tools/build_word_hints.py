"""Build dictionaries/library/Word-Hints-*.hints: the short meanings that the reader writes above rare English words.

Usage: build_word_hints.py <English-Vietnamese.dict> <wn3.1.dict.tar.gz> <wordfreq-3.1.1-py3-none-any.whl> <eng-spa.tei>
                           <wn-data-spa.tab> <wn-data-eng.tab> <output folder>

- How common a word is: wordfreq 3.1.1 of Robyn Speer (data CC BY-SA 4.0).
- Vietnamese: the first fitting meaning of the English-Vietnamese set of this library (CC BY-SA 4.0). Its .idx is next to it.
- English: a more common word with the same or a wider meaning, else a short definition, from WordNet 3.1.
- Spanish: what the English-Spanish dictionary of WikDict in FreeDict (from Wiktionary, CC BY-SA 4.0) and the Spanish WordNet
  of the Multilingual Central Repository 3.0 (CC BY 3.0, wn-data-spa.tab of github.com/omwn/omw-data) have in common first.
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
import hashlib
import math
import re
import struct
import sys
import tarfile
import unicodedata
import xml.etree.ElementTree
import zipfile

BLOCK = 16
KINDS = (("noun", "n"), ("verb", "v"), ("adj", "a"), ("adv", "r"))
# A word is this rare when its Zipf frequency (10 to the power of it: times in a billion words) is below ...
RARE = (2.75, 3.25, 3.75, 4.5)
MOST_LETTERS = {"vi": 20, "en": 25, "es": 24}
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


def frequencies(wheel: Path, language: str = "en") -> dict:
    """word -> times in a billion"""
    with zipfile.ZipFile(wheel) as archive:
        packed = unpack(gzip.decompress(archive.read(f"wordfreq/data/large_{language}.msgpack.gz")))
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


def wikdict(source: Path):
    """(word, part of speech, sounds, [(translations, definitions)]) of each entry of a dictionary of FreeDict, in its order"""
    tei = "{http://www.tei-c.org/ns/1.0}"
    for _, entry in xml.etree.ElementTree.iterparse(source):
        if entry.tag != tei + "entry":
            continue
        senses = []
        for sense in entry.findall(tei + "sense"):
            texts = [" ".join((q.text or "").replace("\\", "").split()) for q in sense.findall(f"{tei}cit/{tei}quote")]
            about = [" ".join((d.text or "").split()) for d in sense.iter(tei + "def")]
            senses.append((list(dict.fromkeys(t for t in texts if t)), [a for a in about if a]))
        yield (entry.findtext(f"{tei}form/{tei}orth"), entry.findtext(f"{tei}gramGrp/{tei}pos") or "",
               [p.text for p in entry.iter(tei + "pron") if p.text], [s for s in senses if s[0]])
        entry.clear()


class Spanish:
    """A translation is the better the more speaks for it: the first meanings in WordNet have it, it is among the first ones of
    a meaning in WikDict, whose definition is like the one in WordNet, and it is a common Spanish word."""
    KINDS = {"n": "n", "v": "v", "adj": "a", "adv": "r"}
    RUDE = re.compile(r"\b(put[ao]s?|mierd\w*|coños?|foll\w+|jod\w+|pollas?|mari[ck]\w*|cabr[oó]n\w*|vergas?|chochos?|tet(a|as|ona)|"
                      r"culos?|pendej\w*|zorras?|ching\w+|cag\w+|pinches?|conchas?|carajos?|bolleras?|sudacas?|pedos?|cacas?|"
                      r"pis|rameras?|furcias?|huevas|negratas?)\b")
    NO_END = set("a al de del en con por para que y o un una el la los las lo su como sin sobre".split())

    def __init__(self, dictionary: Path, spanish: Path, english: Path, net: WordNet, often: dict):
        self.net, self.often = net, often
        self.words = defaultdict(lambda: defaultdict(list))  # word -> part of speech -> [(translations, definitions)]
        for word, kind, _, senses in wikdict(dictionary):
            if kind in self.KINDS:
                self.words[word][self.KINDS[kind]] += senses
        # The Spanish words have the numbers of WordNet 3.0. The meanings with the same words are the same in 3.1; when there
        # are several of them, and as many as before, they are still in the same order.
        names, before, now = defaultdict(set), defaultdict(list), defaultdict(list)
        for number, what, text in self.lines(english):
            if what == "lemma":
                names[number].add(text.lower().replace("_", " "))
        for number, words in sorted(names.items()):
            before[number[-1].replace("s", "a"), frozenset(words)].append(number)
        for sense, (words, _, _) in sorted(net.synsets.items()):
            now[sense[0], frozenset(w.lower() for w in words)].append(sense)
        same = {number: sense for key, numbers in before.items() if len(numbers) == len(now[key])
                for number, sense in zip(numbers, now[key])}
        self.synsets, self.used_as = defaultdict(list), defaultdict(set)  # used_as: Spanish word -> its parts of speech
        count = 0
        for number, what, text in self.lines(spanish):
            if what.endswith("lemma"):
                count += 1
                self.used_as[text.replace("_", " ")].add(number[-1].replace("s", "a"))
                if number in same:
                    self.synsets[same[number]].append(text.replace("_", " "))
        self.matched = (len(same), len(names), sum(len(x) for x in self.synsets.values()), count)

    @staticmethod
    def lines(source: Path):
        for line in source.read_text(encoding="utf-8").splitlines():
            fields = line.split("\t")
            if not line.startswith("#") and len(fields) >= 3:
                yield fields[0], fields[1], fields[-1].strip()

    @staticmethod
    def start(gloss: str) -> str:
        return re.sub(r"\W+", " ", re.split(r'; "|"', gloss)[0]).strip().lower()

    def common(self, text: str) -> float:
        """How common a Spanish word is, 0 ... 1; the rarest word of several counts."""
        parts = [p for p in re.findall(r"[^\W\d_]+", text.lower()) if len(p) > 2] or [text.lower()]
        return min(max(math.log10(self.often.get(p, 1)) - 1, 0) for p in parts) / 4

    @staticmethod
    def plain(text: str) -> str:
        return "".join(c for c in unicodedata.normalize("NFD", text.lower()) if not unicodedata.combining(c))

    def usable(self, text: str) -> bool:
        parts = text.lower().split()
        return (1 < len(text) <= MOST_LETTERS["es"] and len(parts) <= 4 and not re.search(r"[\d()\[\]{}<>|/=;:*]", text)
                and text[-1] not in ".-" and text[0] != "-" and not self.RUDE.search(text.lower())
                and parts[-1] not in self.NO_END)

    def senses(self, word: str, kind: str) -> list:
        return [s for s in self.net.uses.get(word, {}).get(kind, []) if word in self.net.synsets[s][0]]  # not the name

    def votes(self, word: str, kind: str) -> dict:
        """Spanish word -> how much the Spanish WordNet speaks for it"""
        out = defaultdict(float)
        for sense, share in zip(self.senses(word, kind), (2.0, 1.2, 0.6, 0.3)):
            for text in self.synsets.get(sense, []):
                out[text] = max(out[text], share)
        return out

    def usual(self, word: str, kind: str, texts: list, definitions: list) -> float:
        """How usual this meaning is. WikDict has them by the alphabet."""
        said = set(re.findall(r"[a-z]{4,}", " ".join(definitions).lower()))
        alike = 0
        for sense, share in zip(self.senses(word, kind), (1.0, 0.5, 0.3, 0.2)):
            about = set(re.findall(r"[a-z]{4,}", self.start(self.net.synsets[sense][2])))
            alike = max(alike, share * len(said & about) / max(3, min(len(said), len(about))))
        return 1.5 * alike + 0.2 * min(len(definitions), 4) + 0.08 * min(len(texts), 6)

    def hint(self, word: str, kind: str):
        if any(re.search(r"\b(obscene|vulgar|offensive|slurs?|disparaging|derogatory)\b", self.net.synsets[s][2])
               for s in self.senses(word, kind)[:2]):
            return None
        score, sense_of = self.votes(word, kind), {}
        for order, (texts, definitions) in enumerate(self.words.get(word, {}).get(kind, [])):
            if any(re.search(r"\b(vulgar|slurs?|offensive|penis|vagina|sexual intercourse)\b", d) for d in definitions):
                continue
            usual = self.usual(word, kind, texts, definitions)
            for place, text in enumerate(texts):
                worth = 1.5 + usual - min(place, 5) * 0.25
                if text not in sense_of or worth > sense_of[text][0]:
                    sense_of[text] = (worth, order)
        def other_kind(text):  # "alegría" is no meaning of an adjective
            return text in self.used_as and kind not in self.used_as[text]

        known = {t: w + score.get(t, 0) - other_kind(t) for t, (w, _) in sense_of.items() if self.usable(t)}
        # The Spanish WordNet was made with programs in part: alone it counts only for words that the dictionary lacks.
        rated = sorted(((worth + 2.4 * self.common(t) - 0.4 * t.count(" "), t) for t, worth in (known or score).items()
                        if self.usable(t) and (known or self.common(t) > 0)), reverse=True)
        if not rated or rated[0][0] < 1.2:
            return None
        best = rated[0][1]
        if self.plain(best) == word:
            return None  # the reader knows it
        # A second word of the same meaning makes it clearer when both are short.
        for worth, text in rated[1:4] if known else ():
            if worth > rated[0][0] * 0.6 and len(best) + len(text) + 2 <= 18 and text[:4].lower() != best[:4].lower() and \
                    sense_of[text][1] == sense_of[best][1]:
                return f"{best}, {text}"
        return best


CREDITS = {
    "es": "English-Spanish word hints for Monoleaf, made with tools/build_word_hints.py of "
          "https://github.com/dochoithuvi/Monoleaf. Licence: Creative Commons Attribution-ShareAlike 4.0 International "
          "(https://creativecommons.org/licenses/by-sa/4.0/), without any warranty.\n\n"
          "Meanings, chosen and shortened, from two sources. First, the English-Spanish FreeDict+WikDict dictionary, Copyright "
          "(C) 2014-2026 Karl Bartel (WikDict, http://www.wikdict.com/), Copyright (C) 2002-2026 Wiktionary contributors "
          "(https://www.wiktionary.org/, through DBnary, http://kaiko.getalp.org/about-dbnary/), CC BY-SA 4.0. Second, the "
          "Spanish WordNet of the Multilingual Central Repository 3.0 (http://adimen.si.ehu.es/web/MCR/), CC BY 3.0 "
          "(https://creativecommons.org/licenses/by/3.0/): Aitor Gonzalez-Agirre, Egoitz Laparra and German Rigau, "
          "Multilingual Central Repository version 3.0, GWC 2012; as in the Open Multilingual Wordnet "
          "(https://github.com/omwn/omw-data).\n\n",
    "vi": "English-Vietnamese word hints for Monoleaf, made with tools/build_word_hints.py of "
          "https://github.com/dochoithuvi/Monoleaf. Licence: Creative Commons Attribution-ShareAlike 4.0 International "
          "(https://creativecommons.org/licenses/by-sa/4.0/), without any warranty.\n\n"
          "Meanings, shortened: the English entries of the Vietnamese Wiktionary (https://vi.wiktionary.org) by its "
          "contributors; most of them come from the Free Vietnamese Dictionary Project of Ho Ngoc Duc, Copyright (C) "
          "1997-2003 The Free Vietnamese Dictionary Project. A few are from the English Wiktionary (https://en.wiktionary.org) by its "
          "contributors, or were written for Monoleaf with the help of a language model.\n\n",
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


def lists(dictionary: Path, princeton: Path, wheel: Path, tei: Path, spanish_net: Path, english_net: Path) -> dict:
    """language -> {word: (text, how rare)}"""
    often, net, viet = frequencies(wheel), WordNet(princeton), vietnamese(dictionary)
    spanish = Spanish(tei, spanish_net, english_net, net, frequencies(wheel, "es"))
    print("Meanings of WordNet 3.0 found in 3.1: %d of %d; with them Spanish words: %d of %d" % spanish.matched)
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

    def spanish_hint(word, kinds):
        for kind in kinds:
            found = spanish.hint(word, kind)
            if found:
                return found
        return None

    out = {"vi": {}, "en": {}, "es": {}}
    candidates = {w for w in set(net.uses) | set(viet) | set(spanish.words) | set(forms) if simple.match(w) and 3 <= len(w) <= 24 and w in often}
    for word in candidates:
        own_kinds = net.kinds(word)
        bases = forms.get(word, {})
        for language, hint in (("vi", viet_hint), ("en", english_hint), ("es", spanish_hint)):
            known = [k for k in dict.fromkeys(k for k, _ in viet.get(word, []) if k)] if language == "vi" else \
                list(spanish.words.get(word, ())) if language == "es" else []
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
            if name and not net.common(word) and language != "vi":
                continue
            out[language][word] = (text, level | (0x80 if name else 0))
    return out


def catalog(path: Path, lines: list, before: str = ""):
    """Put the lines of one set, the first of them "family|name|note", in place of those that the catalogue has for it."""
    old = path.read_text(encoding="utf-8").splitlines()
    name = "|".join(lines[0].split("|")[:2]) + "|"
    begin = next((i for i, line in enumerate(old) if line.startswith(name)), None)
    if begin is None:
        begin = end = next((i for i, line in enumerate(old) if before and line.startswith(before)), len(old))
    else:
        end = next((i for i in range(begin + 1, len(old)) if old[i].startswith("family|")), len(old))
    path.write_text("\n".join(old[:begin] + lines + old[end:]) + "\n", encoding="utf-8")


def main(dictionary: Path, princeton: Path, wheel: Path, tei: Path, spanish_net: Path, english_net: Path, folder: Path):
    folder.mkdir(parents=True, exist_ok=True)
    for language, entries in lists(dictionary, princeton, wheel, tei, spanish_net, english_net).items():
        about = CREDITS[language] + SOURCES
        data = pack(entries, about)
        name = {"vi": "Word-Hints-Vietnamese", "en": "Word-Hints-English", "es": "Word-Hints-Spanish"}[language]
        (folder / f"{name}.hints").write_bytes(data)
        (folder / f"{name}-LICENSE.txt").write_text(about + "\n", encoding="utf-8")
        if (folder / "catalog.txt").exists():
            catalog(folder / "catalog.txt", [f"family|Word hints in {name[11:]}|Short meanings above rare words, {len(entries):,} words",
                                             f"file|{name}.hints|{len(data)}|{hashlib.sha256(data).hexdigest()}"])
        by_level = [sum(1 for _, r in entries.values() if r & 0x7F == i) for i in range(1, len(RARE) + 1)]
        print(f"{name}: {len(entries)} words {by_level}, {len(data)} bytes")


if __name__ == "__main__":
    main(*(Path(a) for a in sys.argv[1:8]))
