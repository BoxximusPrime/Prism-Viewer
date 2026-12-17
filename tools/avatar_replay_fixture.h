#pragma once
#include "avatar_snapshot.h"
#include <algorithm>
#include <stdexcept>

namespace prism::avatar::benchmark {
// Private replay pseudonyms have a four-byte identity. No live UUID is accepted.
inline session::Uuid identity(session::Uuid id,unsigned copy) {
    if(copy>=64 || std::any_of(id.begin()+4,id.end(),[](auto b){return b!=0;}))
        throw std::runtime_error("Crowd fixture requires pseudonymized replay identities");
    id[13]=0xea;id[14]=0xfc;id[15]=std::uint8_t(copy+1);return id;
}
inline session::Uuid original(session::Uuid id) {
    if(id[13]==0xea && id[14]==0xfc && id[15]>=1 && id[15]<=64)id[13]=id[14]=id[15]=0;
    return id;
}
class Crowd {
public:
    explicit Crowd(unsigned count):count_(count) {if(count>64)throw std::runtime_error("Crowd fixture limit");}
    std::shared_ptr<const AvatarFrame> frame(std::shared_ptr<const AvatarFrame> input) {
        if(!count_ || !input)return input;
        if(input==source_)return expanded_;
        source_=input;auto result=std::make_shared<AvatarFrame>(*input);result->avatars.clear();
        if(!input->avatars.empty())for(unsigned i=0;i<count_;++i) {
            auto item=std::make_shared<AvatarInput>(*input->avatars[i%input->avatars.size()]);
            item->id=identity(item->id,i);
            const auto x=2.5f*float(i%8),y=2.5f*float(i/8);
            if(item->pose) {item->pose->position[0]+=x;item->pose->position[1]+=y;}
            item->motion.sample.position[0]+=x;item->motion.sample.position[1]+=y;
            result->avatars.push_back(std::move(item));
        }
        std::sort(result->avatars.begin(),result->avatars.end(),[](const auto& a,const auto& b){return a->id<b->id;});
        expanded_=result;return result;
    }
    AvatarChanges changes(AvatarChanges input) {
        if(!count_ || !input.frame)return input;
        AvatarChanges result;result.frame=frame(input.frame);
        if(!input.frame->avatars.empty())for(const auto& command:input.commands)for(unsigned i=0;i<count_;++i) {
            const auto& actor=*input.frame->avatars[i%input.frame->avatars.size()];
            if(actor.id!=command.id || actor.lifetime!=command.lifetime)continue;
            auto copy=command;copy.id=identity(copy.id,i);
            result.commands.push_back(std::move(copy));
            if(result.commands.size()>AvatarExchange::command_limit)throw std::runtime_error("Crowd fixture command limit");
        }
        return result;
    }
private:
    unsigned count_;
    std::shared_ptr<const AvatarFrame> source_,expanded_;
};
}
