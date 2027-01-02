#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include <utility>

namespace ml_library {
struct Group {
    std::string key, label;
    int count = 0;
    std::string cover_path{}, cover_sort_key{};
};

// Preserve accents and names as stored; normalize ASCII case and whitespace only.
inline std::string AuthorName(const std::string& raw) {
    std::string out;
    bool space=false;
    for(unsigned char c:raw) {
        if(c==' ' || c=='\t' || c=='\r' || c=='\n') {space=!out.empty(); continue;}
        if(space) out+=' ';
        space=false;
        out+=static_cast<char>(c);
    }
    return out;
}
inline std::string Fold(std::string s) {
    for(char& c:s) if(c>='A' && c<='Z') c=static_cast<char>(c-'A'+'a');
    return s;
}
inline Group AuthorGroup(const std::string& raw) {
    auto name=AuthorName(raw);
    auto key=Fold(name);
    if(key.empty() || key=="unknown" || key=="unknown author" || key=="unknown authors" || key=="n/a")
        return {"U","Unknown authors",0};
    return {"A:"+key,name,0};
}
inline Group CollectionGroup(const std::string& path,const std::string& root) {
    const std::string prefix=root+"/";
    if(path.compare(0,prefix.size(),prefix)!=0) return {"U","Uncollected",0};
    const auto rel=path.substr(prefix.size());
    const auto slash=rel.rfind('/');
    if(slash==std::string::npos) return {"U","Uncollected",0};
    const auto folder=rel.substr(0,slash);
    return {"C:"+folder,folder,0};
}
// std::sort with `less` on the key of each item, made once and not for every comparison. The order is the one that sorting
// the items themselves gives, also for equal keys: the same comparisons have the same results.
template <typename T, typename MakeKey, typename Less>
void SortByKey(std::vector<T>& items, MakeKey make_key, Less less) {
    struct Row { decltype(make_key(items.front())) key; uint32_t index; };
    std::vector<Row> rows;
    rows.reserve(items.size());
    for(size_t i=0;i<items.size();++i) rows.push_back({make_key(items[i]),static_cast<uint32_t>(i)});
    std::sort(rows.begin(),rows.end(),[&](const Row& a,const Row& b){return less(a.key,b.key);});
    std::vector<T> sorted;
    sorted.reserve(items.size());
    for(const Row& row:rows) sorted.push_back(std::move(items[row.index]));
    items=std::move(sorted);
}
// `index`: the place of every key in `groups`.
inline void AddGroup(std::vector<Group>& groups,Group group,std::unordered_map<std::string,size_t>& index) {
    const auto [place,is_new]=index.try_emplace(group.key,groups.size());
    if(is_new){group.count=1;groups.push_back(std::move(group));}
    else {
        auto* it=&groups[place->second];
        ++it->count;
        // The first EPUB in title order represents the group. Preserve the
        // original order for equal titles, just like the stable book sort.
        if(!group.cover_path.empty() && (it->cover_path.empty() || group.cover_sort_key<it->cover_sort_key)) {
            it->cover_path=std::move(group.cover_path);
            it->cover_sort_key=std::move(group.cover_sort_key);
        }
    }
}
inline void SortGroups(std::vector<Group>& groups) {
    struct Key { bool unknown; std::string label; };
    SortByKey(groups,[](const Group& g){return Key{g.key=="U",Fold(g.label)};},[](const Key& a,const Key& b){
        return a.unknown!=b.unknown?b.unknown:a.label<b.label;
    });
}
// Original SD-relative parent for import. The canonical book root stays intact.
inline std::string ImportFolder(const std::string& path,const std::string& mount) {
    const std::string prefix=mount+"/";
    if(path.compare(0,prefix.size(),prefix)!=0) return {};
    const auto rel=path.substr(prefix.size());
    const auto slash=rel.rfind('/');
    return slash==std::string::npos?std::string():rel.substr(0,slash);
}
}
