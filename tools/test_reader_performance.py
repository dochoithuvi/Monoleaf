"""Compare the actual UTF-8 word wrapping planner with the previous release.

Host microbenchmark only: no E-Ink, SD, NVS or device page-turn times are measured.
Run with the previous release's vertical_text.h, extracted from its Git tag.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--baseline-header", type=Path, required=True)
parser.add_argument("--baseline-label", required=True)
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
header = root / "overlay/main/business/reader/vertical_text.h"
baseline = args.baseline_header.read_text()
assert "ReaderPlanEnglishBreak" in baseline
# Guard the actual pagination paths, default, reset and preference wiring.
reader = (header.parent / "book_session.cc").read_text()
prefs = (header.parent / "book_reader_prefs.cc").read_text()
# 1.5.0: each path plans once without Liang points, then again with them when the word does not fit.
# 1.7.6: laying out a chapter takes the same widths from its memo; the other path still asks the font.
for width in ("glyph_width", "letter_width"):
    assert reader.count(f"opens_line, {width}, text_style_.hyphenation);") == 1
    assert reader.count(f"opens_line, {width}, text_style_.hyphenation, &points);") == 1
assert "return known ? known->width : step_of(letter);" in reader
assert "const auto step_of = [&](uint32_t letter) { return LayoutGlyphWidth(letter); };" in reader
assert "ReaderHyphenationFingerprint(h, vertical_writing_, text_style_.hyphenation)" in reader
assert 'settings.GetInt("hyphenation", 1)' in prefs  # 1.5.0: on by default (book language)
assert 'settings.SetInt("hyphenation", p->ival)' in prefs
assert "BookReaderPrefsSetHyphenation(1);" in prefs
source = r'''
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>
#include <string_view>
#include <vector>
#include "current.h"
namespace previous {
#include "baseline.h"
}
struct Input {
    std::string word;
    int available;
    size_t capacity;
    bool empty_line;
};
static int Width(uint32_t cp) {
    return cp == '-' ? 5 : (cp >= 0x300 && cp <= 0x36f ? 0 : 7 + int(cp % 5));
}
struct Result { size_t prefix; bool move, hyphen; };
static bool Equal(Result a, Result b) {
    return a.prefix == b.prefix && a.move == b.move && a.hyphen == b.hyphen;
}
[[gnu::noinline]] static Result Current(const Input& in, bool enabled) {
    auto p = ReaderPlanEnglishBreak(in.word, in.available, in.capacity, in.empty_line, Width, enabled);
    return {p.prefix,p.move_word,p.hyphen};
}
[[gnu::noinline]] static Result Baseline(const Input& in, bool enabled) {
#if BASELINE_HAS_OPTION
    auto p = previous::ReaderPlanEnglishBreak(in.word, in.available, in.capacity, in.empty_line, Width, enabled);
#else
    (void)enabled;
    auto p = previous::ReaderPlanEnglishBreak(in.word, in.available, in.capacity, in.empty_line, Width);
#endif
    return {p.prefix,p.move_word,p.hyphen};
}
static std::vector<Input> Corpus() {
    std::vector<Input> cases;
    const std::vector<std::string> words = {
        "a","reading","extraordinary","pneumonoultramicroscopicsilicovolcanoconiosis",
        u8"Việt",u8"nghiêng",u8"trường",u8"đường",u8"người",u8"chuyện",
        u8"điệnthoạiviễnthông",u8"café",u8"nguyễn",u8"l’homme","don't",
        u8"Überraschung",u8"σύγχρονος",u8"программирование","20261216"
    };
    std::mt19937 rng(105);
    for (size_t i = 0; i < 24000; ++i) {
        // Include normal reader widths, forced narrow lines and byte-capacity edges.
        int width = (i % 4 == 0) ? int(rng() % 101) : 60 + int(rng() % 351);
        size_t capacity = i % 5 ? 512 : rng() % 50;
        cases.push_back({words[rng() % words.size()], width, capacity, (i % 3) != 0});
    }
    return cases;
}
static void Test(const std::vector<Input>& cases) {
    for(uint32_t fp : {0u,1u,0xffffffffu,0x48595030u,0x42524b33u}) {
        assert(ReaderHyphenationFingerprint(fp,false,true)==fp);
        assert(ReaderHyphenationFingerprint(fp,true,false)==fp);
        assert(ReaderHyphenationFingerprint(fp,true,true)==fp);
        assert(ReaderHyphenationFingerprint(fp,false,false)!=fp);
    }
    assert(ReaderWordEnd("well-known",0)==4);
    assert(ReaderWordEnd(u8"l’homme",0)==std::string(u8"l’homme").size());
    auto fit = Current({u8"Việt",200,512,false},false);
    assert(fit.prefix==std::string(u8"Việt").size() && !fit.move && !fit.hyphen);
    assert(Current({"reading",1,512,false},false).move);
    const auto on = Current({"abcdefghijk",31,512,true},true);
    const auto off = Current({"abcdefghijk",31,512,true},false);
    assert(on.hyphen && !off.hyphen && off.prefix>=on.prefix);
    int synth_calls = 0, glyph_calls = 0;
    const auto counter = [&](uint32_t cp) { ++glyph_calls; synth_calls += cp == '-'; return Width(cp); };
    ReaderPlanEnglishBreak("reading",200,512,false,counter,false);
    assert(synth_calls==0 && glyph_calls==7);
    ReaderPlanEnglishBreak("reading",200,512,false,counter,true);
    assert(synth_calls==1 && glyph_calls==15);
    for(const auto& in:cases) {
        const auto enabled=Current(in,true);
        const auto disabled=Current(in,false);
        const auto old=Baseline(in,true);
        assert(Equal(enabled,old)); // opt-in must preserve previous behavior
        assert(!disabled.hyphen && disabled.move==enabled.move);
        assert(disabled.prefix>=enabled.prefix && disabled.prefix<=in.word.size());
        if(disabled.move) assert(disabled.prefix==0);
        else assert(disabled.prefix>0);
        // Every prefix ends at a UTF-8 code point boundary (not a continuation byte).
        for(auto p:{enabled.prefix,disabled.prefix}) {
            assert(p==in.word.size() || (static_cast<unsigned char>(in.word[p])&0xc0)!=0x80);
        }
        if(!enabled.hyphen) assert(Equal(disabled,enabled));
    }
}
using Planner=Result(*)(const Input&,bool);
static volatile uint64_t sink=0;
static double Measure(const std::vector<Input>& inputs,Planner planner,bool mode) {
    std::uint64_t checksum=0;
    constexpr int repeats=12;
    const auto start=std::chrono::steady_clock::now();
    for(int r=0;r<repeats;++r) for(const auto& in:inputs) {
        const auto p=planner(in,mode);
        checksum+=p.prefix+31*p.move+71*p.hyphen;
    }
    const auto end=std::chrono::steady_clock::now();
    sink=checksum;
    return std::chrono::duration<double,std::nano>(end-start).count()/(inputs.size()*repeats);
}
static double Median(std::vector<double> v) {
    std::sort(v.begin(),v.end()); return v[v.size()/2];
}
int main() {
    const auto corpus=Corpus();
    Test(corpus);
    std::cout<<"PASS: "<<corpus.size()<<" UTF-8 wrap cases; opt-in legacy equivalence, default off, source boundaries, cache fingerprint, glyph lookup counts\n";
    std::vector<double> base,base_enabled,enabled,disabled,ratio_off,ratio_on;
    // Warm up and alternate ordering to reduce CPU frequency / scheduler bias.
    Measure(corpus,Baseline,false); Measure(corpus,Current,false); Measure(corpus,Current,true);
    for(int i=0;i<9;++i) {
        double b,be,e,d;
        if(i%2==0) {
            b=Measure(corpus,Baseline,false); d=Measure(corpus,Current,false);
            be=Measure(corpus,Baseline,true); e=Measure(corpus,Current,true);
        } else {
            e=Measure(corpus,Current,true); be=Measure(corpus,Baseline,true);
            d=Measure(corpus,Current,false); b=Measure(corpus,Baseline,false);
        }
        base.push_back(b);base_enabled.push_back(be);enabled.push_back(e);disabled.push_back(d);
        ratio_off.push_back(d/b);ratio_on.push_back(e/be);
    }
    const double ro=Median(ratio_off), re=Median(ratio_on);
    std::cout<<std::fixed<<std::setprecision(2)
             <<"Previous default: "<<Median(base)<<" ns/word\n"
             <<"Current default (off): "<<Median(disabled)<<" ns/word; ratio "<<ro<<"x\n"
             <<"Previous enabled: "<<Median(base_enabled)<<" ns/word\n"
             <<"Current enabled: "<<Median(enabled)<<" ns/word; ratio "<<re<<"x\n"
             <<"Host gate: median paired ratios must be <= 1.25x in both modes.\n";
    return ro<=1.25 && re<=1.25 ? 0 : 1;
}
'''
print(f"Reader word-wrap host benchmark vs {args.baseline_label}", flush=True)
with tempfile.TemporaryDirectory() as temp:
    temp = Path(temp)
    # GCC may treat byte-identical pragma-once headers as a single file even
    # when included from two paths. Both copies must compile in their namespaces.
    (temp / "current.h").write_text(header.read_text().replace("#pragma once", "", 1))
    (temp / "baseline.h").write_text(baseline.replace("#pragma once", "", 1))
    (temp / "test.cc").write_text(source)
    option = int("bool hyphenation" in baseline)
    subprocess.run(["g++", "-std=c++17", "-O2", "-Wall", "-Wextra",
                    f"-DBASELINE_HAS_OPTION={option}", "-I", str(header.parent), str(temp / "test.cc"),
                    "-o", str(temp / "test")], check=True)
    subprocess.run([str(temp / "test")], check=True)
