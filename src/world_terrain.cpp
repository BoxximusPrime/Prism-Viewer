#include "world_scene.h"
#include <cmath>

namespace prism::world {
void WorldScene::set_terrain(std::uint64_t region,const session::TerrainSettings& settings) {
    if (!session::valid_terrain(settings)) return;
    auto& land=land_[region];
    land.ids=settings.textures;
    std::erase_if(land.assets,[&](const auto& entry) {
        return std::find(land.ids.begin(),land.ids.end(),entry.first)==land.ids.end();
    });
    for (const auto& id:land.ids) if (id!=session::Uuid{}) land.assets.try_emplace(id);
    land.pending=true;
}
void WorldScene::bind_terrain(std::uint64_t region) {
    auto& land=land_[region];
    auto surface=std::make_shared<material::BoundSurface>();
    surface->model=material::SurfaceModel::terrain; surface->alpha=material::SurfaceAlpha::opaque;
    std::shared_ptr<const material::BoundTerrain> layers;
    if (land.pbr) {
        auto next=std::make_shared<material::BoundTerrain>();
        for (unsigned layer=0;layer<4;++layer) {
            const auto found=land.assets.find(land.ids[layer]);
            const auto* pbr=found==land.assets.end() ? nullptr : found->second.material.value.get();
            if (!pbr) {(*next)[layer].model=material::SurfaceModel::pbr; (*next)[layer].metallic=0; continue;}
            const auto source=material::resolve_surface(TextureFace{},true,pbr,&land.overrides.layers[layer],nullptr);
            std::array<std::uint64_t,6> handles; handles.fill(no_texture);
            for (unsigned slot=0;slot<material::slot_count;++slot) if (source.textures[slot].image) {
                const auto image=land.textures.find({*source.textures[slot].image,texture_role(slot)});
                if (image!=land.textures.end() && image->second.ready) handles[slot]=image->second.handle;
            }
            auto& bound=(*next)[layer]; bound=material::bind_surface(source,handles);
            // Terrain UVs start at the region origin, without the object's unit-square V offset.
            for (unsigned slot=0;slot<material::slot_count;++slot) {
                const auto& t=source.textures[slot].transform;
                const auto c=std::cos(t.rotation),s=std::sin(t.rotation);
                bound.textures[slot].uv={{c*t.scale[0],-s*t.scale[1],t.offset[0],0},{s*t.scale[0],c*t.scale[1],t.offset[1],0}};
            }
        }
        layers=land.material && *land.material==*next ? land.material : std::move(next);
    } else {
        std::uint64_t fallback=no_texture;
        for (const auto& id:land.ids) {
            const auto found=land.textures.find({id,TextureRole::color});
            if (found!=land.textures.end() && found->second.ready) {fallback=found->second.handle; break;}
        }
        for (unsigned slot=0;slot<4;++slot) {
            const auto found=land.textures.find({land.ids[slot],TextureRole::color});
            auto& texture=surface->textures[slot];
            texture.handle=found!=land.textures.end() && found->second.ready ? found->second.handle : fallback;
            texture.present=texture.handle!=no_texture; texture.sampling=material::SamplingClass::color;
        }
    }
    if (land.surface && *land.surface==*surface && land.material==layers) return;
    ++static_scene_revision_;
    land.surface=std::move(surface); land.material=std::move(layers);
    for (auto& [id,entry]:terrain_) if (terrain_regions_.at(id)==region) {
        entry.instance.faces.resize(1); entry.instance.faces[0].surface=land.surface; entry.instance.faces[0].terrain=land.material;
        ++entry.instance.content_revision;
    }
}
void WorldScene::update_terrain(Renderer& renderer,const streaming::AssetClient& assets) {
    for (auto& [region,land]:land_) {
        if (!land.pending) continue;
        land.pending=false;
        std::set<TextureKey> required;
        bool classic=false,pbr=false;
        for (auto& [id,root]:land.assets) {
            const TextureKey key{id,TextureRole::color}; required.insert(key);
            auto& image=land.textures[key]; classic|=image.ready;
            // A terrain UUID identifies either an image or a material. Probe the material after image rejection.
            if (image.failed && assets) {
                if (!root.request) root.request=assets.request_material(id,60);
                root.material=root.request.snapshot();
                land.pending|=root.material.status().needs_poll();
            }
            pbr|=bool(root.material.value);
        }
        land.pbr=!classic && pbr;
        if (land.pbr) for (unsigned layer=0;layer<4;++layer) {
            const auto root=land.assets.find(land.ids[layer]);
            if (root==land.assets.end() || !root->second.material.value) continue;
            const auto material=material::apply(*root->second.material.value,land.overrides.layers[layer]);
            for (unsigned slot=0;slot<material::slot_count;++slot) if (const auto& image=material.textures[slot].image)
                required.insert({*image,texture_role(slot)});
        }
        std::erase_if(land.textures,[&](const auto& entry) {
            if (required.contains(entry.first)) return false;
            if (entry.second.handle!=no_texture) retiring_textures_.push_back(entry.second.handle);
            return true;
        });
        for (const auto& key:required) {
            auto& texture=land.textures[key];
            if (texture.ready || texture.failed) continue;
            if (texture.handle!=no_texture) {
                if (renderer.texture_ready(texture.handle)) {texture.ready=true; land.pending=true; continue;}
            } else if (assets) {
                if (!texture.request) texture.request=assets.request_texture(key.id,{60,land.pbr ? 2048u : 1024u,
                    key.role==TextureRole::color ? texture::Sampling::srgb_mips : texture::Sampling::linear_mips});
                const auto asset=texture.request.snapshot();
                if (!asset.status().usable() && !asset.status().needs_poll()) {texture.failed=true; land.pending=true; continue;}
                if (asset.status().final() && asset.image) {
                    Renderer::Admission admission;
                    if (const auto handle=renderer.add_texture(asset.image,&admission)) {texture.handle=*handle; texture.residency_full=false;}
                    else texture.residency_full=admission==Renderer::Admission::residency_full;
                }
            }
            land.pending=true;
        }
        bind_terrain(region);
    }
}
}
