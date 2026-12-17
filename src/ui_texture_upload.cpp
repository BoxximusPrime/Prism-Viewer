#include "ui.h"
#include "ui_elements.h"
#include "local_textures.h"
#include "texture_upload.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <mutex>
#include <thread>
// Texture upload (Upload > Upload Texture... in the inventory window), as the reference viewer's image upload: choose a file,
// see it at the size it will have, name it, and upload it for the price the region asks. The encode and the two requests run
// on a thread of their own; the window follows them each frame.
namespace prism {
namespace {
constexpr const char* preview_image="texture-upload-preview.png";
}

struct Ui::TextureUploadState {
    texture::Image image;                 // as it will be uploaded
    std::string file_name;
    std::string folder;                   // where it goes; empty: the Textures folder
    std::int32_t price=-1;                // what the region asked when the window opened
    bool busy=false;
    std::mutex mutex;
    std::optional<session::Session::NewFileResult> price_reply,upload_reply;
    std::jthread worker;
};

void Ui::bind_texture_upload(Rml::ElementDocument* document) {
    document->GetElementById("inventory-upload-texture")->AddEventListener("click",this);
    document->GetElementById("texture-upload")->AddEventListener("windowclose",this);
    for(const char* id:{"texture-upload-send","texture-upload-cancel"})document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("texture-upload-name")->AddEventListener("change",this);
}

// Chooses a file, prepares it and opens the window; asks the region what it will cost.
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
    const auto loaded=local::load_image_file(path,texture_upload::max_side,16);
    if(!loaded.image){inventory_notice_=loaded.error.empty() ? "That image could not be read" : loaded.error;inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};return;}
    close_texture_upload();
    auto state=std::make_shared<TextureUploadState>();
    state->image=texture_upload::prepare(*loaded.image);
    state->file_name=path.stem().string();
    state->folder=std::move(target);
    texture_upload_=state;
    renderer_.set_avatar_image(preview_image,std::make_shared<texture::Image>(state->image));
    auto* image=kept_element("texture-upload-image");image->SetAttribute("src",std::string(preview_image));
    // The preview keeps the texture's shape inside a square.
    const float longest=float(std::max(state->image.width,state->image.height));
    image->SetProperty("width",std::to_string(int(240.f*state->image.width/longest))+"dp");
    image->SetProperty("height",std::to_string(int(240.f*state->image.height/longest))+"dp");
    static_cast<Rml::ElementFormControlInput*>(kept_element("texture-upload-name"))->SetValue(state->file_name.substr(0,63));
    static_cast<Rml::ElementFormControlInput*>(kept_element("texture-upload-description"))->SetValue("");
    text("texture-upload-size",std::to_string(state->image.width)+" × "+std::to_string(state->image.height)+(texture_upload::has_alpha(state->image) ? " · alpha" : ""));
    text("texture-upload-status","");
    render_texture_upload();
    auto* window=static_cast<UiWindow*>(kept_element("texture-upload"));
    if(!window->IsOpen())window->SetOpen(true);
    window->Focus();
    // The price: the region says it when asked; nothing is charged until an image is sent.
    const auto folder=inventory_model_->folder_for_asset(0).value_or(session::Uuid{});
    state->worker=std::jthread([state,session=session_,folder](std::stop_token stop) {
        auto reply=session->upload_new_file(texture_upload::new_file_body(folder,"Texture","",10),{},false,std::nullopt,stop);
        std::lock_guard lock(state->mutex);state->price_reply=std::move(reply);
    });
}

void Ui::render_texture_upload() {
    auto state=texture_upload_;if(!state || !document_)return;
    auto* send=kept_element("texture-upload-send");
    text("texture-upload-send",state->price>=0 ? "Upload (L$"+std::to_string(state->price)+")" : "Upload");
    const bool named=!static_cast<Rml::ElementFormControlInput*>(kept_element("texture-upload-name"))->GetValue().empty();
    if(!state->busy && state->price>=0 && named)send->RemoveAttribute("disabled");else send->SetAttribute("disabled","");
}

void Ui::close_texture_upload() {
    // A running upload goes on to the end (it may already be paid for); the window just stops showing it.
    if(auto state=std::exchange(texture_upload_,nullptr);state && !state->busy && state->worker.joinable())state->worker.request_stop();
    renderer_.remove_avatar_image(preview_image);
    if(document_)if(auto* window=static_cast<UiWindow*>(kept_element("texture-upload"));window && window->IsOpen())window->SetOpen(false,false);
}

void Ui::update_texture_upload() {
    auto state=texture_upload_;if(!state)return;
    std::optional<session::Session::NewFileResult> price,upload;
    {std::lock_guard lock(state->mutex);price.swap(state->price_reply);upload.swap(state->upload_reply);}
    if(price) {
        if(price->ok && price->price>=0){state->price=price->price;text("texture-upload-status","");}
        else text("texture-upload-status",price->error.empty() ? "Uploads are not available here." : price->error);
        render_texture_upload();
    }
    if(upload) {
        state->busy=false;
        if(upload->ok) {
            const auto name=static_cast<Rml::ElementFormControlInput*>(kept_element("texture-upload-name"))->GetValue();
            inventory_notice_="Uploaded "+name;inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
            if(inventory_model_)if(const auto folder=inventory_model_->folder_for_asset(0))inventory_model_->refresh(session::inventory_uuid(*folder));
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
    auto name=static_cast<Rml::ElementFormControlInput*>(kept_element("texture-upload-name"))->GetValue();
    auto description=static_cast<Rml::ElementFormControlInput*>(kept_element("texture-upload-description"))->GetValue();
    if(name.empty())return;
    if(const auto balance=session_->money_balance();balance && *balance<state->price) {
        text("texture-upload-status","You have L$"+std::to_string(*balance)+"; this upload costs L$"+std::to_string(state->price)+".");return;
    }
    state->busy=true;text("texture-upload-status","Uploading...");render_texture_upload();
    auto folder=inventory_model_->folder_for_asset(0).value_or(session::Uuid{});
    if(!state->folder.empty() && !inventory_model_->placeholder(inventory_model_->resolve(state->folder)))
        if(const auto chosen=session::parse_uuid(inventory_model_->resolve(state->folder)))folder=*chosen;
    if(state->worker.joinable())state->worker.join();
    state->worker=std::jthread([state,session=session_,folder,name=std::move(name),description=std::move(description)](std::stop_token stop) {
        session::Session::NewFileResult reply;
        const auto bytes=texture_upload::encode_j2c(state->image);
        if(!bytes)reply.error="The image could not be encoded.";
        else reply=session->upload_new_file(texture_upload::new_file_body(folder,name,description,state->price),*bytes,true,state->price,stop);
        std::lock_guard lock(state->mutex);state->upload_reply=std::move(reply);
    });
}

bool Ui::texture_upload_event(Rml::Event& event) {
    const auto& id=event.GetCurrentElement()->GetId();
    if(id=="inventory-upload-texture") {
        kept_element("inventory-upload-menu")->SetClass("gone",true);
        open_texture_upload();return true;
    }
    if(id=="texture-upload" || id=="texture-upload-cancel") {if(id!="texture-upload" || event.GetType()=="windowclose")close_texture_upload();return true;}
    if(id=="texture-upload-send"){if(!event.GetCurrentElement()->HasAttribute("disabled"))send_texture_upload();return true;}
    if(id=="texture-upload-name"){render_texture_upload();return true;}
    return false;
}

}
