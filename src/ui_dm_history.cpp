// DM history: each conversation is kept in its own file per account and person (one JSON object per line, appended as
// messages come and go), and its last messages show above the new ones when the conversation opens again.
#include "ui.h"
#include "user_prefs.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <deque>
#include <fstream>

namespace prism {
namespace {
constexpr std::size_t history_kept=300; // shown when a conversation opens; the file is cut back to this when twice as long
std::filesystem::path history_file(const std::string& account,const session::Uuid& peer)
{
    const auto base=UserPrefs::DefaultPath();
    if(base.empty() || account.empty())return {};
    return base.parent_path()/L"dm-history"/std::filesystem::path(account)/(session::inventory_uuid(peer)+".jsonl");
}
std::deque<std::string> read_lines(const std::filesystem::path& path,std::size_t& total)
{
    std::deque<std::string> lines;total=0;
    std::ifstream in(path,std::ios::binary);std::string line;
    while(std::getline(in,line)){if(line.empty())continue;++total;lines.push_back(std::move(line));if(lines.size()>history_kept)lines.pop_front();}
    return lines;
}
}

void Ui::load_direct_history(const session::Uuid& peer,DirectConversation& conversation)
{
    if(!conversation.messages.empty())return;
    const auto path=history_file(notifications_account_,peer);if(path.empty())return;
    std::error_code error;if(!std::filesystem::exists(path,error))return;
    std::size_t total=0;
    for(const auto& line:read_lines(path,total)) {
        const auto item=nlohmann::json::parse(line,nullptr,false);
        if(!item.is_object() || !item.contains("t") || !item["t"].is_string())continue;
        if(const auto when=item.value("ts",std::int64_t{0});when>0)conversation.times[conversation.messages.size()]=when;
        conversation.messages.emplace_back(item.value("o",false),item["t"].get<std::string>());
    }
    conversation.history=conversation.saved=conversation.messages.size();conversation.history_lines=total;
}

// Each conversation's new messages are added to its file (status lines are not kept).
void Ui::save_direct_histories()
{
    if(notifications_account_.empty())return;
    const auto now=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    for(auto& [peer,conversation]:direct_messages_) {
        if(conversation.saved>=conversation.messages.size())continue;
        const auto path=history_file(notifications_account_,peer);
        if(path.empty()){conversation.saved=conversation.messages.size();continue;}
        std::error_code error;std::filesystem::create_directories(path.parent_path(),error);
        {
            std::ofstream out(path,std::ios::binary | std::ios::app);
            for(auto i=conversation.saved;i<conversation.messages.size();++i) {
                if(conversation.notices.contains(i))continue;
                const auto& [outgoing,message]=conversation.messages[i];
                const auto when=conversation.times.find(i);
                out<<nlohmann::json{{"o",outgoing},{"t",message},{"ts",when!=conversation.times.end() && when->second ? when->second : now}}.dump(-1,' ',false,nlohmann::json::error_handler_t::replace)<<'\n';
                ++conversation.history_lines;
            }
        }
        conversation.saved=conversation.messages.size();
        // Kept from growing without end: cut back to the last messages once it holds twice as many.
        if(conversation.history_lines>history_kept*2) {
            std::size_t total=0;const auto lines=read_lines(path,total);
            auto temporary=path;temporary+=L".tmp";
            {std::ofstream out(temporary,std::ios::binary | std::ios::trunc);for(const auto& line:lines)out<<line<<'\n';}
            std::filesystem::rename(temporary,path,error);
            if(!error)conversation.history_lines=lines.size();
        }
    }
}
}
