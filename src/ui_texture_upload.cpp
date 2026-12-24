#include "ui.h"
#include "ui_elements.h"
#include "avatar_textures.h"
#include "local_textures.h"
#include "sculpt_geometry.h"
#include "texture_upload.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <cmath>
#include <mutex>
#include <thread>
// Texture upload (Upload > Upload Texture... in the inventory window): choose a file, crop, turn and size it, try it on the
// own avatar, a sculpt or the selected object (seen only here), name it, and upload it for the price of its size. The crop is
// cut from the file at full size. Work on the whole image and the requests run on threads of their own; the window follows
// them each frame.
namespace prism {
namespace {
constexpr const char* preview_image="texture-upload-preview.png";
constexpr const char* turns[]{"texture-upload-left","texture-upload-right","texture-upload-mirror","texture-upload-flip"};
constexpr const char* selects[]{"texture-upload-shape","texture-upload-pixels","texture-upload-show"};
constexpr const char* checks[]{"texture-upload-alpha","texture-upload-lossless"};
constexpr unsigned file_side=8192,view_side=1024;
Rml::ElementFormControlInput* input(Rml::Element* e) {return static_cast<Rml::ElementFormControlInput*>(e);}
Rml::ElementFormControlSelect* select(Rml::Element* e) {return static_cast<Rml::ElementFormControlSelect*>(e);}
void check(Rml::Element* e,bool on) {if(on)e->SetAttribute("checked","");else e->RemoveAttribute("checked");}
std::string px(double value) {return std::to_string(value)+"px";}

int body_slot(std::string_view show) {
    using avatar::BakeSlot;
    for(const auto& [name,slot]:{std::pair{"head",BakeSlot::head},{"upper",BakeSlot::upper},{"lower",BakeSlot::lower},{"hair",BakeSlot::hair},{"skirt",BakeSlot::skirt}})
        if(show==name)return int(slot);
    return -1;
}

// The image laid over a plain skin, which is what shows through it (the bake it stands in for is not here to lay it on).
void over_plain(texture::Image& image) {
    if(image.opaque)return;
    for(std::size_t i=0;i+3<image.rgba.size();i+=4) {
        const unsigned a=image.rgba[i+3];
        for(unsigned c=0;c<3;++c)image.rgba[i+c]=std::uint8_t((image.rgba[i+c]*a+190u*(255-a)+127)/255);
        image.rgba[i+3]=255;
    }
    image.opaque=true;
}

// The sculpt (a sphere, as the reference viewer's preview) drawn square, turned by yaw and pitch.
std::shared_ptr<texture::Image> draw_sculpt(const MeshData& mesh,float yaw,float pitch) {
    constexpr int side=480;
    auto out=std::make_shared<texture::Image>();out->width=out->height=side;out->opaque=false;out->rgba.assign(std::size_t(side)*side*4,0);
    std::vector<float> depth(std::size_t(side)*side,-1e9f);
    const float cy=std::cos(yaw),sy=std::sin(yaw),cp=std::cos(pitch),sp=std::sin(pitch);
    const auto turn=[&](const DirectX::XMFLOAT3& p) {
        const float x=p.x*cy+p.z*sy,z=p.z*cy-p.x*sy;return DirectX::XMFLOAT3{x,p.y*cp-z*sp,p.y*sp+z*cp};
    };
    std::vector<DirectX::XMFLOAT3> at,normal;at.reserve(mesh.vertices.size());normal.reserve(mesh.vertices.size());
    for(const auto& v:mesh.vertices) {
        const auto p=turn(v.position);at.push_back({side*(.5f+p.x*.62f),side*(.5f-p.y*.62f),p.z});normal.push_back(turn(v.normal));
    }
    for(std::size_t i=0;i+2<mesh.indices.size();i+=3) {
        const auto ia=mesh.indices[i],ib=mesh.indices[i+1],ic=mesh.indices[i+2];const auto &a=at[ia],&b=at[ib],&c=at[ic];
        const float area=(b.x-a.x)*(c.y-a.y)-(c.x-a.x)*(b.y-a.y);if(std::abs(area)<1e-6f)continue;
        const int x0=std::max(0,int(std::floor(std::min({a.x,b.x,c.x})))),x1=std::min(side-1,int(std::ceil(std::max({a.x,b.x,c.x}))));
        const int y0=std::max(0,int(std::floor(std::min({a.y,b.y,c.y})))),y1=std::min(side-1,int(std::ceil(std::max({a.y,b.y,c.y}))));
        for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x) {
            const float fx=x+.5f,fy=y+.5f;
            const float v=((fx-a.x)*(c.y-a.y)-(c.x-a.x)*(fy-a.y))/area,w=((b.x-a.x)*(fy-a.y)-(fx-a.x)*(b.y-a.y))/area,u=1-v-w;
            if(u<0 || v<0 || w<0)continue;
            const auto pixel=std::size_t(y)*side+x;const float z=u*a.z+v*b.z+w*c.z;if(z<=depth[pixel])continue;
            depth[pixel]=z;
            const auto &na=normal[ia],&nb=normal[ib],&nc=normal[ic];
            const float nx=u*na.x+v*nb.x+w*nc.x,ny=u*na.y+v*nb.y+w*nc.y,nz=u*na.z+v*nb.z+w*nc.z,length=std::sqrt(nx*nx+ny*ny+nz*nz);
            const float light=length>1e-6f ? std::abs(nx*.35f+ny*.5f+nz*.79f)/length : .5f;
            const auto shade=std::uint8_t(std::clamp(40.f+190.f*light,0.f,255.f));
            auto* p=out->rgba.data()+pixel*4;p[0]=p[1]=p[2]=shade;p[3]=255;
        }
    }
    return out;
}
}

struct Ui::TextureUploadState {
    std::shared_ptr<const texture::Image> file,image; // as read, and as turned
    std::shared_ptr<const texture::Image> file_view,view; // the same, small, for the window
    texture_upload::Crop crop,pulled;     // in `image`'s pixels; as it was when a drag began
    Rml::Vector2f press{};                // where that drag began
    bool dragging=false;
    double aspect=0;                      // width over height; 0: any
    std::uint32_t longest=1024;           // the size asked for: the longest side
    std::vector<texture_upload::Size> sizes;
    texture_upload::Size size;
    bool filling=false;                   // the window's own changes to its controls
    Rml::Vector2f room{};                 // the preview's size it was last laid out for
    std::string show="image";
    bool trying=false,try_again=false;    // the picture to try on things is being made; and is out of date already
    std::shared_ptr<texture::Image> tried;
    std::optional<MeshData> sculpt;
    float yaw=.5f,pitch=.35f,pulled_yaw=0,pulled_pitch=0;
    std::string file_name;
    std::string folder;                   // where it goes; empty: the Textures folder
    std::int32_t asked=-1;                // the ordinary price, asked of the region when the login did not say
    std::int32_t price=-1;                // for the size chosen
    bool busy=false;
    std::mutex mutex;
    std::optional<session::Session::NewFileResult> price_reply,upload_reply;
    std::stop_source stop;
};

void Ui::bind_texture_upload(Rml::ElementDocument* document) {
    document->GetElementById("inventory-upload-texture")->AddEventListener("click",this);
    document->GetElementById("texture-upload")->AddEventListener("windowclose",this);
    for(const char* id:{"texture-upload-send","texture-upload-cancel","texture-upload-reset"})document->GetElementById(id)->AddEventListener("click",this);
    for(const char* id:turns)document->GetElementById(id)->AddEventListener("click",this);
    for(const char* id:{"texture-upload-name",selects[0],selects[1],selects[2],checks[0],checks[1]})document->GetElementById(id)->AddEventListener("change",this);
    for(const char* id:{"texture-upload-stage","texture-upload-crop","texture-upload-handle-nw","texture-upload-handle-n","texture-upload-handle-ne","texture-upload-handle-w",
                        "texture-upload-handle-e","texture-upload-handle-sw","texture-upload-handle-s","texture-upload-handle-se"})
        for(const char* type:{"mousedown","drag","dragend"})document->GetElementById(id)->AddEventListener(type,this);
}

void Ui::open_texture_upload(std::string target) {
    using Microsoft::WRL::ComPtr;
    if(!session_ || !inventory_model_)return;
    ComPtr<IFileOpenDialog> dialog;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog))))return;
    const COMDLG_FILTERSPEC types[]{{L"Images",L"*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.gif;*.tif;*.tiff;*.webp"},{L"All files",L"*.*"}};
    dialog->SetFileTypes(2,types);dialog->SetTitle(L"Upload an image as a texture");
    DWORD options=0;dialog->GetOptions(&options);dialog->SetOptions(options|FOS_FILEMUSTEXIST|FOS_FORCEFILESYSTEM);
    if(FAILED(dialog->Show(window_)))return;
    ComPtr<IShellItem> item;PWSTR wide=nullptr;
    if(FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&wide)))return;
    const std::filesystem::path path(wide);CoTaskMemFree(wide);
    load_texture_upload(path,std::move(target));
}

bool Ui::load_texture_upload(const std::filesystem::path& path,std::string target) {
    auto loaded=local::load_image_file(path,file_side,view_side);
    if(!loaded.image){inventory_notice_=loaded.error.empty() ? "That image could not be read" : loaded.error;inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};return false;}
    close_texture_upload();
    auto state=std::make_shared<TextureUploadState>();
    state->file=state->image=loaded.image;state->file_view=state->view=loaded.thumbnail;
    state->crop={0,0,double(loaded.image->width),double(loaded.image->height)};
    state->file_name=path.stem().string();
    state->folder=std::move(target);
    texture_upload_=state;
    state->filling=true;
    input(kept_element("texture-upload-name"))->SetValue(state->file_name.substr(0,63));
    input(kept_element("texture-upload-description"))->SetValue("");
    select(kept_element("texture-upload-shape"))->SetValue("0");select(kept_element("texture-upload-show"))->SetValue("image");
    check(kept_element("texture-upload-alpha"),texture_upload::empty_alpha(*state->image));check(kept_element("texture-upload-lossless"),true);
    kept_element("texture-upload-alpha-row")->SetClass("gone",state->image->opaque);
    state->filling=false;
    text("texture-upload-status","");
    auto* window=static_cast<UiWindow*>(kept_element("texture-upload"));
    window->SetOpen(true);
    window->Focus();
    show_texture_upload_view();
    texture_upload_changed();
    // The login names the prices; where it did not, the region says the ordinary one. Nothing is charged until an image is sent.
    if(session_ && inventory_model_ && !session_->texture_upload_price(1)) {
        const auto folder=inventory_model_->folder_for_asset(0).value_or(session::Uuid{});
        upload_threads_.emplace_back([state,session=session_,folder](std::stop_token ending) {
            std::stop_callback quit(ending,[&]{state->stop.request_stop();});
            auto reply=session->upload_new_file(texture_upload::new_file_body(folder,"Texture","",10),{},false,std::nullopt,state->stop.get_token());
            std::lock_guard lock(state->mutex);state->price_reply=std::move(reply);
        });
    }
    return true;
}

// The picture for the window: the image as turned, or the sculpt it makes.
void Ui::show_texture_upload_view() {
    auto state=texture_upload_;if(!state || !document_)return;
    const bool sculpt=state->show=="sculpt" && state->sculpt;
    kept_element("texture-upload-stage")->SetClass("sculpt",sculpt);
    renderer_.set_avatar_image(preview_image,sculpt ? draw_sculpt(*state->sculpt,state->yaw,state->pitch) : std::make_shared<texture::Image>(*state->view));
    kept_element("texture-upload-image")->SetAttribute("src",std::string(preview_image));
    state->room={};place_texture_crop();
}

void Ui::place_texture_crop() {
    auto state=texture_upload_;if(!state || !document_)return;
    const auto room=kept_element("texture-upload-preview")->GetBox().GetSize(Rml::BoxArea::Content);
    state->room=room;if(room.x<1 || room.y<1)return;
    auto* stage=kept_element("texture-upload-stage");
    const bool sculpt=stage->IsClassSet("sculpt");
    const double wide=sculpt ? 1 : state->image->width,high=sculpt ? 1 : state->image->height;
    // A margin, so the handles at the image's corners can be taken hold of.
    const double margin=sculpt ? 0 : 10*context_->GetDensityIndependentPixelRatio();
    const double scale=std::min(std::max(1.,room.x-2*margin)/wide,std::max(1.,room.y-2*margin)/high),w=wide*scale,h=high*scale;
    stage->SetProperty("left",px((room.x-w)/2));stage->SetProperty("top",px((room.y-h)/2));stage->SetProperty("width",px(w));stage->SetProperty("height",px(h));
    if(sculpt)return;
    const auto place=[&](const char* id,double x,double y,double width,double height) {
        auto* e=kept_element(id);e->SetProperty("left",px(x));e->SetProperty("top",px(y));e->SetProperty("width",px(std::max(0.,width)));e->SetProperty("height",px(std::max(0.,height)));
    };
    const double x=state->crop.x*scale,y=state->crop.y*scale,cw=state->crop.width*scale,ch=state->crop.height*scale;
    place("texture-upload-crop",x,y,cw,ch);
    place("texture-upload-shade-top",0,0,w,y);place("texture-upload-shade-bottom",0,y+ch,w,h-y-ch);
    place("texture-upload-shade-left",0,y,x,ch);place("texture-upload-shade-right",x+cw,y,w-x-cw,ch);
    // A handle's middle sits on the crop's edge (inside its one pixel border).
    const double half=8*context_->GetDensityIndependentPixelRatio()+1;
    for(const char* name:{"nw","n","ne","w","e","sw","s","se"}) {
        auto* e=kept_element((std::string("texture-upload-handle-")+name).c_str());
        const int hx=e->GetAttribute<int>("data-x",0),hy=e->GetAttribute<int>("data-y",0);
        e->SetProperty("left",px((hx+1)*.5*cw-half));e->SetProperty("top",px((hy+1)*.5*ch-half));
    }
    text("texture-upload-size",std::to_string(std::lround(state->crop.width))+" × "+std::to_string(std::lround(state->crop.height)));
}

void Ui::texture_upload_changed() {
    auto state=texture_upload_;if(!state || !document_)return;
    // A large size is offered only where its price is known, or nothing can be uploaded anyway.
    auto sizes=texture_upload::sizes(state->crop);
    if(session_ && !session_->texture_upload_price(texture_upload::large_area+1))std::erase_if(sizes,[](const auto& s){return s.width*s.height>texture_upload::large_area;});
    state->size=sizes.back();
    for(const auto& size:sizes)if(std::max(size.width,size.height)<=state->longest){state->size=size;break;}
    state->sizes=std::move(sizes);
    render_texture_upload();
    try_texture_upload();
}

// Makes the picture as it will be uploaded, for what it is being tried on.
void Ui::try_texture_upload() {
    auto state=texture_upload_;if(!state || state->show=="image")return;
    if(state->trying){state->try_again=true;return;}
    state->trying=true;state->try_again=false;
    const bool drop=kept_element("texture-upload-alpha")->HasAttribute("checked");
    upload_threads_.emplace_back([state,image=state->image,crop=state->crop,size=state->size,drop](std::stop_token) {
        auto made=std::make_shared<texture::Image>(texture_upload::prepare(*image,crop,size,drop));
        std::lock_guard lock(state->mutex);state->tried=std::move(made);
    });
}

void Ui::render_texture_upload() {
    auto state=texture_upload_;if(!state || !document_)return;
    const auto price=[&](const texture_upload::Size& size)->std::int32_t {
        const auto pixels=std::uint64_t(size.width)*size.height;
        if(session_)if(const auto known=session_->texture_upload_price(pixels))return std::int32_t(*known);
        return pixels<=texture_upload::large_area ? state->asked : -1;
    };
    state->filling=true;
    auto* pixels=select(kept_element("texture-upload-pixels"));pixels->RemoveAll();int chosen=0;
    for(std::size_t i=0;i<state->sizes.size();++i) {
        const auto& size=state->sizes[i];const auto cost=price(size);
        pixels->Add(std::to_string(size.width)+" × "+std::to_string(size.height)+(cost>=0 ? " · L$"+std::to_string(cost) : ""),std::to_string(std::max(size.width,size.height)));
        if(size==state->size)chosen=int(i);
    }
    pixels->SetSelection(chosen);
    state->filling=false;
    const bool exact=state->size.width*state->size.height<=texture_upload::lossless_area;
    kept_element("texture-upload-lossless-row")->SetClass("gone",!exact);
    kept_element("texture-upload-checks")->SetClass("gone",!exact && state->image->opaque);
    for(const char* id:{"texture-upload-handle-n","texture-upload-handle-w","texture-upload-handle-e","texture-upload-handle-s"})kept_element(id)->SetClass("gone",state->aspect>0);
    state->price=price(state->size);
    auto* send=kept_element("texture-upload-send");
    text("texture-upload-send",state->price>=0 ? "Upload (L$"+std::to_string(state->price)+")" : "Upload");
    if(session_ && !state->busy && state->price>=0 && !input(kept_element("texture-upload-name"))->GetValue().empty())send->RemoveAttribute("disabled");else send->SetAttribute("disabled","");
}

// Takes the picture off whatever it was being tried on.
void Ui::end_texture_tries(const std::string& show) {
    if(upload_on_faces_.image)upload_on_faces_={nullptr,upload_on_faces_.revision+1};
    if(const int slot=body_slot(show);slot>=0 && !compare_.open){compare_previews_[unsigned(slot)]={};++compare_revision_;}
}

void Ui::close_texture_upload() {
    // A running upload goes on to the end (it may already be paid for); the window just stops showing it.
    if(auto state=std::exchange(texture_upload_,nullptr)) {
        if(!state->busy)state->stop.request_stop();
        end_texture_tries(state->show);
    }
    renderer_.remove_avatar_image(preview_image);
    if(document_)if(auto* window=static_cast<UiWindow*>(kept_element("texture-upload"));window && window->IsOpen())window->SetOpen(false,false);
}

void Ui::update_texture_upload() {
    auto state=texture_upload_;if(!state)return;
    std::optional<session::Session::NewFileResult> price,upload;std::shared_ptr<texture::Image> tried;
    {std::lock_guard lock(state->mutex);price.swap(state->price_reply);upload.swap(state->upload_reply);tried.swap(state->tried);}
    if(const auto room=kept_element("texture-upload-preview")->GetBox().GetSize(Rml::BoxArea::Content);room!=state->room)place_texture_crop();
    if(tried) {
        state->trying=false;
        if(state->show=="object")upload_on_faces_={std::move(tried),upload_on_faces_.revision+1};
        else if(state->show=="sculpt"){state->sculpt=world::make_sculpt(*tried,1);show_texture_upload_view();}
        else if(const int slot=body_slot(state->show);slot>=0 && !compare_.open) {
            over_plain(*tried);compare_previews_[unsigned(slot)]={std::move(tried),++compare_image_counter_};++compare_revision_;
        }
        if(state->try_again)try_texture_upload();
    }
    if(state->show=="object" && !state->busy)text("texture-upload-status",upload_selected_ ? "" : "Nothing is selected.");
    if(price) {
        if(price->ok && price->price>=0){state->asked=price->price;text("texture-upload-status","");}
        else text("texture-upload-status",price->error.empty() ? "Uploads are not available here." : price->error);
        render_texture_upload();
    }
    if(upload) {
        state->busy=false;
        if(upload->ok) {
            const auto name=input(kept_element("texture-upload-name"))->GetValue();
            inventory_notice_="Uploaded "+name;inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
            if(inventory_model_)if(const auto folder=session::parse_uuid(state->folder))inventory_model_->item_arrived(upload->item,*folder);
            inventory_revision_=UINT64_MAX;inventory_refresh_={};
            close_texture_upload();
            // The new texture opens, as the reference viewer shows what was just uploaded.
            if(upload->asset!=session::Uuid{})
                open_texture_viewer(upload->asset,name,std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
            return;
        }
        text("texture-upload-status",upload->error.empty() ? "The upload failed." : upload->error);
        render_texture_upload();
    }
}

void Ui::send_texture_upload() {
    auto state=texture_upload_;if(!state || state->busy || state->price<0 || !session_ || !inventory_model_)return;
    auto name=input(kept_element("texture-upload-name"))->GetValue();
    auto description=input(kept_element("texture-upload-description"))->GetValue();
    if(name.empty())return;
    if(const auto balance=session_->money_balance();balance && *balance<state->price) {
        text("texture-upload-status","You have L$"+std::to_string(*balance)+"; this upload costs L$"+std::to_string(state->price)+".");return;
    }
    state->busy=true;text("texture-upload-status","Uploading...");render_texture_upload();
    auto folder=inventory_model_->folder_for_asset(0).value_or(session::Uuid{});
    if(!state->folder.empty() && !inventory_model_->placeholder(inventory_model_->resolve(state->folder)))
        if(const auto chosen=session::parse_uuid(inventory_model_->resolve(state->folder)))folder=*chosen;
    state->folder=session::inventory_uuid(folder); // where it went, for the reply
    const bool drop=kept_element("texture-upload-alpha")->HasAttribute("checked");
    const bool lossless=state->size.width*state->size.height<=texture_upload::lossless_area && kept_element("texture-upload-lossless")->HasAttribute("checked");
    upload_threads_.emplace_back([state,session=session_,folder,name=std::move(name),description=std::move(description),image=state->image,crop=state->crop,size=state->size,price=state->price,drop,lossless](std::stop_token ending) {
        std::stop_callback quit(ending,[&]{state->stop.request_stop();});
        session::Session::NewFileResult reply;
        const auto bytes=texture_upload::encode_j2c(texture_upload::prepare(*image,crop,size,drop),lossless);
        if(!bytes)reply.error="The image could not be encoded.";
        else reply=session->upload_new_file(texture_upload::new_file_body(folder,name,description,price),*bytes,true,price,state->stop.get_token());
        std::lock_guard lock(state->mutex);state->upload_reply=std::move(reply);
    });
}

bool Ui::texture_upload_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto& type=event.GetType();
    if(id=="inventory-upload-texture") {
        kept_element("inventory-upload-menu")->SetClass("gone",true);
        open_texture_upload();return true;
    }
    if(!id.starts_with("texture-upload"))return false;
    if(id=="texture-upload" || id=="texture-upload-cancel") {if(id!="texture-upload" || type=="windowclose")close_texture_upload();return true;}
    auto state=texture_upload_;if(!state)return true;
    if(id=="texture-upload-send"){if(!current->HasAttribute("disabled"))send_texture_upload();return true;}
    if(type=="change") {
        if(state->filling)return true;
        if(id=="texture-upload-name")render_texture_upload();
        else if(id=="texture-upload-shape") {
            state->aspect=std::atof(select(current)->GetValue().c_str());
            state->crop=texture_upload::shaped_crop(state->crop,state->image->width,state->image->height,state->aspect);
            place_texture_crop();texture_upload_changed();
        } else if(id=="texture-upload-pixels") {
            const auto longest=std::uint32_t(std::atoi(select(current)->GetValue().c_str()));
            if(longest && longest!=std::max(state->size.width,state->size.height)){state->longest=longest;texture_upload_changed();}
        } else if(id=="texture-upload-show") {
            const auto before=std::exchange(state->show,std::string(select(current)->GetValue()));
            if(before==state->show)return true;
            end_texture_tries(before);state->sculpt.reset();text("texture-upload-status","");
            if(before=="sculpt")show_texture_upload_view();
            try_texture_upload();
        } else if(id=="texture-upload-alpha")try_texture_upload();
        return true;
    }
    for(unsigned n=0;n<4;++n)if(id==turns[n]) {
        const auto turn=texture_upload::Turn(n);const double w=state->image->width,h=state->image->height;const auto c=state->crop;
        state->image=std::make_shared<texture::Image>(texture_upload::turned(*state->image,turn));
        state->view=std::make_shared<texture::Image>(texture_upload::turned(*state->view,turn));
        switch(turn) {
        case texture_upload::Turn::left: state->crop={c.y,w-c.x-c.width,c.height,c.width};break;
        case texture_upload::Turn::right: state->crop={h-c.y-c.height,c.x,c.height,c.width};break;
        case texture_upload::Turn::mirror: state->crop.x=w-c.x-c.width;break;
        case texture_upload::Turn::flip: state->crop.y=h-c.y-c.height;break;
        }
        if(n<2 && state->aspect>0) {
            state->aspect=1/state->aspect;state->filling=true;
            select(kept_element("texture-upload-shape"))->SetValue(state->aspect>1.5 ? "2" : state->aspect<.75 ? "0.5" : "1");state->filling=false;
        }
        show_texture_upload_view();texture_upload_changed();return true;
    }
    if(id=="texture-upload-reset") {
        state->image=state->file;state->view=state->file_view;state->crop={0,0,double(state->image->width),double(state->image->height)};
        state->aspect=0;state->filling=true;select(kept_element("texture-upload-shape"))->SetValue("0");state->filling=false;
        show_texture_upload_view();texture_upload_changed();return true;
    }
    // The crop: pulled by a handle or moved whole; the sculpt: turned.
    if(type!="mousedown" && type!="drag" && type!="dragend")return true;
    const bool sculpt=kept_element("texture-upload-stage")->IsClassSet("sculpt");
    if(!sculpt && id=="texture-upload-stage")return true;
    if(sculpt && id!="texture-upload-stage")return true;
    // RmlUi cannot stop a drag from going on to the elements around it: a handle's would also move the box it is on.
    if(type!="mousedown" && event.GetTargetElement()!=current)return true;
    const Rml::Vector2f mouse{event.GetParameter<float>("mouse_x",0.f),event.GetParameter<float>("mouse_y",0.f)};
    if(type=="mousedown"){state->press=mouse;state->pulled=state->crop;state->pulled_yaw=state->yaw;state->pulled_pitch=state->pitch;return true;}
    const auto moved=mouse-state->press;
    if(sculpt) {
        if(type=="dragend")return true;
        state->yaw=state->pulled_yaw+moved.x*.01f;state->pitch=std::clamp(state->pulled_pitch+moved.y*.01f,-1.5f,1.5f);show_texture_upload_view();return true;
    }
    const double scale=kept_element("texture-upload-stage")->GetBox().GetSize(Rml::BoxArea::Content).x/state->image->width;
    if(scale>0)state->crop=texture_upload::drag_crop(state->pulled,current->GetAttribute<int>("data-x",0),current->GetAttribute<int>("data-y",0),moved.x/scale,moved.y/scale,
                                                     state->image->width,state->image->height,state->aspect);
    place_texture_crop();
    if(type=="dragend")texture_upload_changed();
    return true;
}

}
