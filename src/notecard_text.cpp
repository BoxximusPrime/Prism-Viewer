#include "notecard_text.h"
#include <charconv>

namespace prism::notecard {
namespace {
constexpr std::string_view header="Linden text version ",items_header="LLEmbeddedItems version 1\n{\n",text_label="Text length ";
const std::string empty_block="LLEmbeddedItems version 1\n{\ncount 0\n}\n";
bool number(std::string_view text,std::size_t& value) {
    const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
    return error==std::errc{} && end==text.data()+text.size();
}
}

std::optional<Notecard> parse(std::string_view asset) {
    // The text ends at its first NUL (uploaded notecards may carry one).
    if(const auto nul=asset.find('\0');nul!=asset.npos)asset=asset.substr(0,nul);
    Notecard card;
    if(!asset.starts_with(header)) {card.text=std::string(asset);return card;}
    // Version, then "{", then the embedded block.
    auto at=header.size();
    const auto version_end=asset.find('\n',at);
    if(version_end==asset.npos)return std::nullopt;
    std::size_t version=0;
    if(!number(asset.substr(at,version_end-at),version) || (version!=1 && version!=2))return std::nullopt;
    at=version_end+1;
    if(!asset.substr(at).starts_with("{\n"))return std::nullopt;
    at+=2;
    if(!asset.substr(at).starts_with(items_header))return std::nullopt;
    // The block ends where the text's length line begins; no item line can start with it.
    const auto length_line=asset.find(std::string("\n")+std::string(text_label),at);
    if(length_line==asset.npos)return std::nullopt;
    card.embedded=std::string(asset.substr(at,length_line+1-at));
    if(const auto count=card.embedded.find("count ");count!=card.embedded.npos) {
        const auto end=card.embedded.find('\n',count);
        std::size_t items=0;
        if(end!=card.embedded.npos && number(std::string_view(card.embedded).substr(count+6,end-count-6),items) && items<=1000)card.items=unsigned(items);
    }
    if(card.items==0)card.embedded.clear();
    at=length_line+1+text_label.size();
    const auto line_end=asset.find('\n',at);
    std::size_t length=0;
    if(line_end==asset.npos || !number(asset.substr(at,line_end-at),length))return std::nullopt;
    at=line_end+1;
    if(length>asset.size()-at)return std::nullopt;
    card.text=std::string(asset.substr(at,length));
    return card;
}

std::string serialize(const Notecard& card) {
    std::string asset="Linden text version 2\n{\n";
    asset+=card.embedded.empty() ? empty_block : card.embedded;
    asset+=std::string(text_label)+std::to_string(card.text.size())+"\n"+card.text+"}\n";
    return asset;
}

}
