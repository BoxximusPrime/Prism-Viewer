#include "avatar_content.h"
#include <fstream>
#include <functional>
#include <set>
#include <stdexcept>

namespace prism::avatar {
AvatarContent load_avatar_content(const std::filesystem::path& directory) {
    const auto require=[](bool ok,const char* text){if(!ok) throw std::runtime_error(text);};
    std::size_t loaded_bytes=0;
    const auto read=[&](std::string_view file) {
        const std::filesystem::path relative(file);
        require(!file.empty() && relative==relative.filename(),"Avatar content filename is not local");
        const auto path=directory/relative;const auto size=std::filesystem::file_size(path);
        require(size>0 && size<=system_mesh_file_limit && size<=16*1024*1024-loaded_bytes,"Avatar content exceeds packaged data bound");
        std::ifstream input(path,std::ios::binary);require(bool(input),"Avatar content file unavailable");
        std::string data(std::size_t(size),'\0');input.read(data.data(),std::streamsize(data.size()));
        require(input.gcount()==std::streamsize(data.size()),"Avatar content file truncated");loaded_bytes+=data.size();return data;
    };
    AvatarContent result;
    result.definition=std::make_shared<AvatarDefinition>(decode_definition(read("avatar_skeleton.xml"),read("avatar_lad.xml")));
    std::map<std::string,std::shared_ptr<const SystemMesh>,std::less<>> meshes;
    std::map<std::string,std::string,std::less<>> references;
    for(const auto& mesh:result.definition->meshes) {
        const auto [it,inserted]=references.emplace(mesh.file,mesh.reference);
        require(inserted || it->second==mesh.reference,"Avatar mesh reference conflict");
    }
    std::set<std::string,std::less<>> loading;
    std::function<std::shared_ptr<const SystemMesh>(const std::string&)> load=[&](const std::string& name) {
        if(const auto found=meshes.find(name);found!=meshes.end()) return found->second;
        require(loading.size()<16 && loading.insert(name).second,"Avatar mesh reference cycle");
        const auto reference=references.find(name);require(reference!=references.end(),"Avatar mesh reference not declared");
        const auto parent=reference->second.empty() ? std::shared_ptr<const SystemMesh>{} : load(reference->second);
        const auto bytes=read(name);
        auto decoded=decode_system_mesh({reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()},parent);
        require(bool(decoded.mesh),"Invalid packaged avatar mesh");loading.erase(name);meshes.emplace(name,decoded.mesh);return decoded.mesh;
    };
    for(unsigned index=0;index<result.definition->meshes.size();++index)
        result.parts.push_back(std::make_shared<SystemPart>(resolve_system_part(*result.definition,index,load(result.definition->meshes[index].file))));
    return result;
}
}
