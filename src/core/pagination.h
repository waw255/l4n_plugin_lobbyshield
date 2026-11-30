#pragma once
#include <algorithm>
#include <cstddef>

namespace lobbyscreening {
struct PageRange {
    std::size_t begin=0, end=0, pages=1;
    bool controls() const { return pages>1; }
    int size() const { return static_cast<int>(end-begin); }
};
struct ListPage {
    std::size_t index=0;
    int limit=0, jump=1;
    bool scroll_reset=true;
    void select(std::size_t value) { if(index!=value) { index=value; scroll_reset=true; } jump=static_cast<int>(index+1); }
    void reset() { select(0); scroll_reset=true; }
    PageRange range(std::size_t total,int per_page) {
        per_page=(std::max)(1,per_page);
        if(limit!=per_page) { limit=per_page; reset(); }
        const auto pages=total?1+(total-1)/per_page:1;
        if(index>=pages) select(pages-1);
        const auto begin=index*static_cast<std::size_t>(per_page);
        return {begin,(std::min)(total,begin+per_page),pages};
    }
};
}
