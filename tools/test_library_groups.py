"""Compile the actual pure C++ library grouping helpers on the host."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[1]
source=r'''
#include "monoleaf_library_groups.h"
#include <cassert>
int main(){
    using namespace ml_library;
    std::vector<Group> authors;
    for(auto name:{"Jane Austen"," jane  AUSTEN ","","  ","Unknown Author","Nguyễn Nhật Ánh","Nguyen Nhat Anh"})
        AddGroup(authors,AuthorGroup(name));
    SortGroups(authors);
    assert(authors.size()==4);
    assert(authors.front().key=="A:jane austen"&&authors.front().count==2);
    assert(authors.back().label=="Unknown authors"&&authors.back().count==3);
    std::vector<Group> folders;
    for(auto path:{"/sd/books/a.epub","/sd/books/Fiction/a.epub","/sd/books/Fiction/b.epub","/sd/books/Fiction/Mystery/c.epub","/sd/books/Other/Mystery/d.epub"})
        AddGroup(folders,CollectionGroup(path,"/sd/books"));
    SortGroups(folders);
    assert(folders.size()==4&&folders[0].label=="Fiction"&&folders[0].count==2);
    assert(folders[1].label=="Fiction/Mystery"&&folders[2].label=="Other/Mystery");
    assert(folders.back().label=="Uncollected");
    assert(CollectionGroup("/sd/books2/a.epub","/sd/books").key=="U");
    assert(ImportFolder("/sd/Fiction/Mystery/a.epub","/sd")=="Fiction/Mystery");
    assert(ImportFolder("/sd/a.epub","/sd").empty());
}
'''
with tempfile.TemporaryDirectory() as d:
    cpp=Path(d)/"test.cc"; exe=Path(d)/"test"
    cpp.write_text(source)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-I",str(root/"overlay/main/business/reader"),str(cpp),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print("PASS: authors, unknown grouping, nested collections and import paths")
