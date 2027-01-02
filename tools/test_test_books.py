"""Trial builds: the test books are valid EPUBs, and removing them leaves everything else."""
from pathlib import Path
import subprocess
import tempfile
import zipfile
import xml.dom.minidom

ROOT = Path(__file__).resolve().parents[1] / "overlay/main"
with tempfile.TemporaryDirectory() as tmp:
    books = Path(tmp) / "books"
    books.mkdir()
    (books / "mine.epub").write_text("mine")
    (Path(tmp) / "t.cc").write_text('''#include <cassert>
#include <fstream>
#include "ui/home/monoleaf_test_books.h"
int main(int, char** a) {
    using namespace test_books;
    assert(Wanted("test2800") == 2800 && Wanted("test5000") == 5000 && Wanted("test0") == 0 && Wanted("") < 0 && Wanted("test") < 0);
    const std::string books = a[1], what = a[2];
    if (what == "make") { for (int n = 0; n < 2; ++n) for (int i = 1; i <= kAll; ++i) assert(Make(books, i)); }
    else for (int i = 1; i <= kAll; ++i) assert(Remove(books, i));
}''')
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined", "-I", str(ROOT), f"{tmp}/t.cc", "-o", f"{tmp}/t"], check=True)
    subprocess.run([f"{tmp}/t", str(books), "make"], check=True)
    made = sorted(books.rglob("*.epub"))
    assert len(made) == 5001 and len(list((books / "Monoleaf-test-A").iterdir())) == 2800 and len(list((books / "Monoleaf-test-B").iterdir())) == 44
    for path in made[::97]:
        if path.name == "mine.epub":
            continue
        with zipfile.ZipFile(path) as z:
            assert z.testzip() is None and z.namelist()[0] == "mimetype" and z.read("mimetype") == b"application/epub+zip"
            for name in z.namelist()[1:]:
                xml.dom.minidom.parseString(z.read(name))
            assert path.stem.encode() in z.read("c.opf")
    (books / "Monoleaf-test-B/01/kept.epub").write_text("kept")
    subprocess.run([f"{tmp}/t", str(books), "remove"], check=True)
    assert sorted(p.name for p in books.rglob("*") if p.is_file()) == ["kept.epub", "mine.epub"] and not (books / "Monoleaf-test-A").exists()
print("PASS test books: valid, and only they are removed")
