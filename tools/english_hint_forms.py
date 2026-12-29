"""The forms of a short English meaning: "hate" above "loathed" becomes "hated", "small house" above "cottages" "small houses".

Only what the meanings in dictionaries/additions/Word-Hints-English.txt and those of WordNet need; tools/test_word_hints.py knows
the hard cases. `often` tells whether a word that was put together exists, and is the word -> frequency of wordfreq.
"""
import re

IRREGULAR = {}  # verb -> (past, participle)
for line in """arise arose arisen;be was been;bear bore borne;beat beat beaten;become became become;begin began begun;bend bent bent;
bet bet bet;bind bound bound;bite bit bitten;bleed bled bled;blow blew blown;break broke broken;breed bred bred;bring brought brought;
build built built;burst burst burst;buy bought bought;cast cast cast;catch caught caught;choose chose chosen;cling clung clung;
come came come;cost cost cost;creep crept crept;cut cut cut;deal dealt dealt;dig dug dug;do did done;draw drew drawn;drink drank drunk;
drive drove driven;eat ate eaten;fall fell fallen;feed fed fed;feel felt felt;fight fought fought;find found found;flee fled fled;
fling flung flung;fly flew flown;forbid forbade forbidden;forget forgot forgotten;forgive forgave forgiven;foretell foretold foretold;
freeze froze frozen;get got got;give gave given;go went gone;grind ground ground;grow grew grown;hang hung hung;have had had;hear heard heard;
hide hid hidden;hit hit hit;hold held held;hurt hurt hurt;keep kept kept;know knew known;lay laid laid;lead led led;leave left left;
lend lent lent;let let let;lie lay lain;light lit lit;lose lost lost;make made made;mean meant meant;meet met met;mislead misled misled;
overcome overcame overcome;overrun overran overrun;pay paid paid;put put put;quit quit quit;read read read;rid rid rid;ride rode ridden;
ring rang rung;rise rose risen;run ran run;say said said;see saw seen;seek sought sought;sell sold sold;send sent sent;set set set;
sew sewed sewn;shake shook shaken;shine shone shone;shoot shot shot;show showed shown;shrink shrank shrunk;shut shut shut;sing sang sung;
sink sank sunk;sit sat sat;sleep slept slept;slide slid slid;speak spoke spoken;speed sped sped;spend spent spent;spin spun spun;
split split split;spread spread spread;stand stood stood;steal stole stolen;stick stuck stuck;strike struck struck;sweep swept swept;
swell swelled swollen;swim swam swum;swing swung swung;take took taken;teach taught taught;tear tore torn;tell told told;
think thought thought;throw threw thrown;tread trod trodden;understand understood understood;upset upset upset;wake woke woken;
wear wore worn;weave wove woven;weep wept wept;win won won;wind wound wound;withdraw withdrew withdrawn;write wrote written""".replace("\n", "").split(";"):
    verb, past, participle = line.split()
    IRREGULAR[verb] = past, participle
DOUBLED = set("admit begin commit compel control deter equip forbid forget occur omit permit prefer propel put quit refer regret rebel submit "
              "transfer upset".split())
PLURALS = {"man": "men", "woman": "women", "person": "people", "child": "children", "foot": "feet", "tooth": "teeth", "goose": "geese",
           "mouse": "mice", "ox": "oxen", "wife": "wives", "knife": "knives", "life": "lives", "half": "halves", "leaf": "leaves",
           "shelf": "shelves", "wolf": "wolves", "thief": "thieves", "calf": "calves", "loaf": "loaves", "sheep": "sheep", "fish": "fish"}
AFTER_NOUN = {"of", "for", "in", "with", "who", "on", "between", "over", "under", "from", "to", "that", "above", "by", "around", "at",
              "against", "after", "one", "whose", "living", "eating", "acting", "entering", "walking", "dying", "without", "among"}
# These begin a meaning that is no noun with something about it: "being alone", "what is left".
NO_PLURAL = {"being", "making", "saying", "stealing", "lying", "putting", "looking", "avoiding", "going", "not", "what", "lack",
             "source", "burnt", "dried", "leftover", "one", "getting", "getting", "raising", "flowing", "dying", "defensive", "kind", "loss"}
LONG_VOWELS = re.compile(r"[aeiou]{2}|[aeiou][^aeiou]e$")


def syllables(word: str) -> int:
    return max(1, len(re.findall(r"[aeiouy]+", re.sub(r"(?<=[^aeiouyl])e$", "", word))))


def double(word: str) -> str:
    """The word with its last letter doubled, when "ing" needs it: stop, stopp-ing."""
    short = re.search(r"[^aeiou](u?[aeiou])[bdfgklmnprtvz]$|^[aeiou][bdgmnprt]$", word)
    if word in DOUBLED or short and syllables(word) == 1 and not re.search(r"[aeiou]{2}[^aeiou]$", word.replace("qu", "q")):
        return word + word[-1]
    return word


def verb(word: str, form: str) -> str:
    """form: s, ing, past, participle"""
    if form == "s":
        if word in ("be", "have"):
            return {"be": "is", "have": "has"}[word]
        if re.search(r"[^aeiou]y$", word):
            return word[:-1] + "ies"
        return word + ("es" if re.search(r"(s|x|z|ch|sh|[^aeiou]o)$", word) else "s")
    if form == "ing":
        if word.endswith("ie"):
            return word[:-2] + "ying"
        if re.search(r"[^eoy]e$", word) and word not in ("be", "singe"):
            return word[:-1] + "ing"
        return double(word) + "ing"
    known = re.sub(r"^(re|un|over|out|mis|with|fore|under)(?=[a-z]{3})", "", word)
    if word not in IRREGULAR and known in IRREGULAR and word not in ("relay", "rebind"):
        return word[:-len(known)] + IRREGULAR[known][form == "participle"]
    if word in IRREGULAR:
        return IRREGULAR[word][form == "participle"]
    if word.endswith("e"):
        return word + "d"
    if re.search(r"[^aeiou]y$", word):
        return word[:-1] + "ied"
    return double(word) + "ed"


def plural(word: str) -> str:
    if word in PLURALS:
        return PLURALS[word]
    if re.search(r"[^aeiou]y$", word):
        return word[:-1] + "ies"
    if word.endswith("wife"):
        return word[:-2] + "ves"
    if word.endswith("man"):
        return word[:-2] + "en"
    return word + ("es" if re.search(r"(s|x|z|ch|sh)$", word) else "s")


def verbs(meaning: str, form: str) -> str:
    """The meaning of a verb: its first word is the verb."""
    first, *rest = meaning.split(" ")
    if len(rest) == 2 and rest[0] in ("or", "and"):
        return f"{verb(first, form)} {rest[0]} {verb(rest[1], form)}"
    return " ".join([verb(first.rstrip(","), form) + ("," if first.endswith(",") else "")] + rest)


def nouns(meaning: str, often: dict) -> str:
    """The meaning of a noun, for more than one of it. Left as it is when there is no such form ("great anger")."""
    words = meaning.split(" ")
    if words[0] in NO_PLURAL or "," in meaning:
        return meaning
    end = next((i for i, w in enumerate(words) if i and w in AFTER_NOUN), len(words))
    if "or" in words:
        i = words.index("or")
        places = [i - 1, i + 1] if len(words) == 3 else []
    else:
        places = [end - 1]
    for at in places:
        word, whole = words[at], plural(words[at])
        if word.endswith("'s") or (word.endswith("s") and not word.endswith("ss")):
            continue
        if often.get(whole, 0) < 0.02 * often.get(word, 0) or word in ("water", "blood", "money", "clothing", "food", "love", "light", "anger", "sadness",
                                                                                    "desire", "talk", "rain", "trouble", "luck"):
            continue
        words[at] = whole
        if words[at + 1:at + 2] == ["who"] and re.search(r"[^s]s$", words[at + 2]):  # a person who begs, people who beg
            words[at + 2] = re.sub(r"(?<=ch|sh)es$|(?<=ss|zz)es$|s$", "", re.sub(r"ies$", "ys", words[at + 2]))
    return " ".join(words)


def compared(meaning: str, form: str) -> str:
    """The meaning of an adjective, form: er, est"""
    text = re.sub(r"^very ", "", meaning)
    if text.startswith("not "):
        return ("less " if form == "er" else "least ") + text[4:]
    if re.fullmatch(r"[a-z]+", text) and (syllables(text) == 1 or syllables(text) == 2 and re.search(r"[^aeiou](y|le|ow)$", text)) and not text.endswith("ed"):
        if text in ("bad", "good", "evil"):
            return {"bad": "worse", "good": "better", "evil": "more evil"}[text] if form == "er" else \
                {"bad": "worst", "good": "best", "evil": "most evil"}[text]
        stem = text[:-1] + "i" if re.search(r"[^aeiou]y$", text) else text[:-1] if text.endswith("e") else double(text)
        return stem + form
    return ("more " if form == "er" else "most ") + text


def adverb(meaning: str, often: dict):
    """gloomy: gloomily. None when there is no such word."""
    if not re.fullmatch(r"[a-z]+", meaning):
        return None
    if meaning.endswith("y"):
        word = meaning[:-1] + "ily"
    elif re.search(r"[^aeiou]le$", meaning):
        word = meaning[:-1] + "y"
    else:
        word = meaning + ("ally" if meaning.endswith("ic") else "ly")
    return word if often.get(word, 0) >= 100 else None


def form_of(form: str, base: str, kind: str, irregular: bool) -> str:
    """How `form` was made from the word `base`."""
    if kind == "n":
        return "s"
    if kind == "a":
        return "est" if form.endswith("est") else "er"
    if form.endswith("ing") and not base.endswith("ing"):
        return "ing"
    if form.endswith("s") and not irregular:
        return "s"
    if irregular and (re.search(r"(n|ne)$", form) or form in ("begun", "drunk", "rung", "shrunk", "sprung", "stunk", "sung", "sunk", "swum")):
        return "participle"
    return "past"


def fit(meaning: str, form: str, base: str, kind: str, irregular: bool, often: dict) -> str:
    """The meaning of `base`, in the form that `form` is of it."""
    how = form_of(form, base, kind, irregular)
    if kind == "n":
        return nouns(meaning, often)
    return compared(meaning, how) if kind == "a" else verbs(meaning, how)
