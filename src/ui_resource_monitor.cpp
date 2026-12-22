// Resource monitor window (F6, or Settings > Performance > Frame): what the viewer uses, from ResourceMonitor's half-second
// samples (resource_monitor.h) and its per-frame times. The window only reads; opening it switches the monitor on,
// which also has the renderer and the frame loop measure every frame as a capture does.
#include "ui.h"
#include "ui_elements.h"
#include "resource_monitor.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/RenderManager.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace prism {
namespace {
using namespace monitor;
constexpr const char* pages[]{"overview","bottleneck","frame","subsystems","threads","memory","network","disk","scene","region"};
constexpr const char* page_titles[]{"Overview","Bottleneck","Frame time","Subsystems","Threads","Memory","Network","Disk","Scene","Region"};
constexpr std::array<const char*,cpu_part_count> cpu_colors{"c0","c1","c3","c2","c5","c4","c7","c8"};
constexpr std::array<const char*,gpu_part_count> gpu_colors{"c0","c2","c4","c3","c7","c5","c1","c6","c8"};
constexpr std::array<const char*,video_part_count> video_colors{"c0","c3","c2","c4","c8"};
const std::array<Rml::Colourb,10> palette{Rml::Colourb(124,140,240),Rml::Colourb(240,107,168),Rml::Colourb(242,200,75),Rml::Colourb(155,123,242),
    Rml::Colourb(79,216,196),Rml::Colourb(201,184,251),Rml::Colourb(74,222,128),Rml::Colourb(245,158,91),Rml::Colourb(107,114,128),Rml::Colourb(221,226,230)};
Rml::Colourb color(const char* name) {return name[1]=='w' ? palette[9] : palette[unsigned(name[1]-'0')];}

std::string format(const char* pattern,double value) {char text[64];std::snprintf(text,sizeof(text),pattern,value);return text;}
std::string ms(double v) {return format(v<10 ? "%.1f ms" : "%.0f ms",v);}
std::string ms2(double v) {return format(v<10 ? "%.2f ms" : "%.1f ms",v);}
std::string gb(std::uint64_t bytes) {return format("%.2f GB",double(bytes)/1e9);}
std::string size(std::uint64_t bytes) {
    const double b=double(bytes);
    return b>=1e9 ? format("%.2f GB",b/1e9) : b>=1e6 ? format("%.0f MB",b/1e6) : format("%.0f KB",b/1e3);
}
std::string kbps(double v) {return v>=1000 ? format("%.1f Mb/s",v/1000) : format(v<10 ? "%.1f kb/s" : "%.0f kb/s",v);}
std::string kBps(double v) {return v>=1000 ? format("%.1f MB/s",v/1000) : format(v<10 ? "%.1f KB/s" : "%.0f KB/s",v);}
std::string count(std::uint64_t value) {
    auto text=std::to_string(value);
    for(std::size_t i=text.size();i>3;i-=3)text.insert(i-3,",");
    return text;
}
std::string escape(const std::string& text) {
    std::string out;out.reserve(text.size());
    for(const char c:text) {if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else if(c=='&')out+="&amp;";else out+=c;}
    return out;
}
std::string percent_width(double share) {return format("%.2f%%",std::clamp(share,0.,1.)*100.);}

struct Part {std::string name;double value;const char* color;std::string text;};
// A heading, a stacked bar of the parts and their legend.
std::string breakdown(const std::string& title,const std::string& note,const std::vector<Part>& parts,double total) {
    std::string rml="<div class=\"monitor-breakdown-head\"><span>"+escape(title)+"</span><span>"+escape(note)+"</span></div><div class=\"monitor-bar\">";
    if(total>0)for(const auto& part:parts)if(part.value>0)
        rml+="<div class=\"monitor-segment "+std::string(part.color)+"\" style=\"width: "+percent_width(part.value/total)+";\"></div>";
    rml+="</div><div class=\"monitor-legend\">";
    for(const auto& part:parts)
        rml+="<div class=\"monitor-legend-row\"><span class=\"monitor-dot "+std::string(part.color)+"\"></span><span class=\"monitor-legend-name\">"+
             escape(part.name)+"</span><span class=\"monitor-legend-value\">"+escape(part.text)+"</span></div>";
    return rml+"</div>";
}
// Rows carry their series' index, for hovering one to pick it out in its chart (Ui::update_resource_monitor).
std::string legend(const std::vector<Part>& parts,int hovered=-1) {
    std::string rml;
    for(std::size_t i=0;i<parts.size();++i) {
        const auto& part=parts[i];
        rml+="<div class=\"monitor-legend-row"+std::string(int(i)==hovered ? " hover" : "")+"\" data-series=\""+std::to_string(i)+"\"><span class=\"monitor-dot "+std::string(part.color)+"\"></span><span class=\"monitor-legend-name\">"+
             escape(part.name)+"</span><span class=\"monitor-legend-value\">"+escape(part.text)+"</span></div>";
    }
    return rml;
}
// A chart's key: coloured names, and the scale's top at the right.
std::string key(const std::vector<std::pair<std::string,const char*>>& series,const std::string& scale) {
    std::string rml;
    for(const auto& [name,c]:series)rml+="<div class=\"monitor-key-item\"><span class=\"monitor-dot "+std::string(c)+"\"></span><span>"+escape(name)+"</span></div>";
    return rml+"<div class=\"monitor-key-scale\">"+escape(scale)+"</div>";
}
std::string stats(const std::vector<std::pair<std::string,std::string>>& items) {
    std::string rml;
    for(const auto& [label,value]:items)
        rml+="<div class=\"monitor-stat\"><div class=\"monitor-stat-label\">"+escape(label)+"</div><div class=\"monitor-stat-value\">"+escape(value)+"</div></div>";
    return rml;
}
std::string meter(double share,const char* c=nullptr) {
    return "<div class=\"monitor-meter\"><div class=\"monitor-meter-fill"+(c ? " "+std::string(c) : std::string())+"\" style=\"width: "+percent_width(share)+";\"></div></div>";
}
float nice_ceiling(float value) {
    if(!(value>0))return 1.f;
    const float magnitude=std::pow(10.f,std::floor(std::log10(value)));
    for(const float step:{1.f,2.f,2.5f,5.f,10.f})if(value<=step*magnitude)return step*magnitude;
    return 10.f*magnitude;
}
std::string scale_ms(float ceiling) {return ceiling<10 ? format("%.1f ms",ceiling) : format("%.0f ms",ceiling);}

const char* limit_name(Analysis::Limit limit) {
    switch(limit) {
    case Analysis::limit_gpu:return "Graphics card";case Analysis::limit_app:return "Application thread";case Analysis::limit_draw:return "Render thread";
    case Analysis::limit_capped:return "Vertical sync";case Analysis::limit_unmeasured:return "Waiting";default:return "Measuring";
    }
}
}

Analysis monitor::analyse(const std::deque<Sample>& samples,std::size_t window) {
    Analysis a;
    double frames=0,total=0,gpu=0,gpu_frames=0,wait=0,present=0;unsigned vsync=0,overlapped=0;
    for(auto it=samples.rbegin();it!=samples.rend() && a.samples<window;++it) {
        const auto& s=*it;if(!s.frames || s.fps<=0)continue;
        const double n=s.frames;++a.samples;
        frames+=n;total+=n*1000./s.fps;wait+=n*s.gpu_wait_ms;present+=n*s.present_ms;vsync+=s.vsync;overlapped+=s.render_thread;
        for(unsigned i=0;i<cpu_part_count;++i)a.cpu[i]+=float(n*s.cpu[i]);
        if(s.gpu_valid) {gpu_frames+=n;gpu+=n*s.gpu_ms;for(unsigned i=0;i<gpu_part_count;++i)a.gpu_parts[i]+=float(n*s.gpu[i]);}
    }
    if(!frames)return a;
    for(auto& v:a.cpu)v=float(v/frames);
    if(gpu_frames) {a.gpu_valid=true;a.gpu=float(gpu/gpu_frames);for(auto& v:a.gpu_parts)v=float(v/gpu_frames);}
    a.frame=float(total/frames);a.wait=float(wait/frames);a.present=float(present/frames);
    a.vsync=2*vsync>a.samples;a.render_thread=2*overlapped>a.samples;
    float work=0;for(unsigned i=0;i<cpu_waiting;++i)work+=a.cpu[i];
    a.draw=a.render_thread ? a.cpu[cpu_culling]+a.cpu[cpu_encoding] : 0.f;
    a.app=work-a.draw;
    a.cpu_path=a.render_thread ? std::max(a.app,a.draw) : work;
    a.busiest=std::max(a.gpu,a.cpu_path);
    if(a.busiest<=0) {a.limit=Analysis::limit_unmeasured;return a;}
    if(a.vsync && a.busiest<.85f*a.frame) {a.limit=Analysis::limit_capped;a.overhead=0;return a;}
    a.overhead=std::max(0.f,a.frame-a.busiest);
    if(a.busiest<.6f*a.frame)a.limit=Analysis::limit_unmeasured;
    else if(a.gpu>=.95f*a.cpu_path)a.limit=Analysis::limit_gpu;
    else a.limit=a.render_thread && a.draw>a.app ? Analysis::limit_draw : Analysis::limit_app;
    return a;
}

void UiChart::Set(Mode mode,std::vector<Series> series,std::size_t slots,float ceiling,float marker) {
    mode_=mode;series_=std::move(series);slots_=std::max<std::size_t>(2,slots);marker_=marker;
    if(ceiling<=0) {
        float peak=0;
        if(mode_==Mode::stacked) {
            std::size_t longest=0;for(const auto& s:series_)longest=std::max(longest,s.values.size());
            for(std::size_t i=0;i<longest;++i) {
                float sum=0;for(const auto& s:series_)if(i<s.values.size())sum+=std::max(0.f,s.values[s.values.size()-1-i]);
                peak=std::max(peak,sum);
            }
        } else for(const auto& s:series_)for(const float v:s.values)peak=std::max(peak,v);
        ceiling=nice_ceiling(std::max(peak*1.1f,marker*1.1f));
    }
    ceiling_=ceiling;dirty_=true;
}

void UiChart::OnRender() {
    const float opacity=GetComputedValues().opacity();
    const auto grid=GetComputedValues().color();
    if(opacity_!=opacity || grid_!=grid) {opacity_=opacity;grid_=grid;dirty_=true;}
    if(dirty_) {
        auto mesh=geometry_.Release(Rml::Geometry::ReleaseMode::ClearMesh);
        const float dp=Rml::ElementUtilities::GetDensityIndependentPixelRatio(this);
        const auto origin=GetBox().GetPosition(Rml::BoxArea::Content);
        const auto box=GetBox().GetSize(Rml::BoxArea::Content);
        const float width=std::max(1.f,box.x),height=std::max(1.f,box.y-dp);
        for(int i=0;i<=3;++i)Rml::MeshUtilities::GenerateQuad(mesh,origin+Rml::Vector2f(0,std::round(height*float(i)/3.f)),{width,dp},grid.ToPremultiplied(opacity));
        if(marker_>0 && marker_<ceiling_)
            Rml::MeshUtilities::GenerateQuad(mesh,origin+Rml::Vector2f(0,std::round(height*(1.f-marker_/ceiling_))),{width,dp},Rml::Colourb(242,200,75,90).ToPremultiplied(opacity));
        const float step=width/float(slots_-1);
        const auto x=[&](std::size_t count,std::size_t i){return origin.x+width-float(count-1-i)*step;};
        const auto y=[&](float v){return origin.y+height*(1.f-std::clamp(v/ceiling_,0.f,1.f));};
        const auto quad=[&](Rml::Vector2f a,Rml::Vector2f b,Rml::Vector2f c,Rml::Vector2f d,Rml::ColourbPremultiplied top,Rml::ColourbPremultiplied bottom) {
            const int index=int(mesh.vertices.size());
            mesh.vertices.insert(mesh.vertices.end(),{{a,top,{}},{b,top,{}},{c,bottom,{}},{d,bottom,{}}});
            mesh.indices.insert(mesh.indices.end(),{index,index+1,index+2,index,index+2,index+3});
        };
        const auto line=[&](Rml::Vector2f a,Rml::Vector2f b,Rml::Colourb c) {
            const auto delta=b-a;const float length=delta.Magnitude();if(length<.001f)return;
            const Rml::Vector2f normal(-delta.y/length,delta.x/length);
            const auto solid=c.ToPremultiplied(opacity);const Rml::ColourbPremultiplied clear(0,0,0,0);
            quad(a+normal*-.6f*dp,b+normal*-.6f*dp,b+normal*.6f*dp,a+normal*.6f*dp,solid,solid);
            quad(a+normal*.6f*dp,b+normal*.6f*dp,b+normal*1.3f*dp,a+normal*1.3f*dp,solid,clear);
            quad(a+normal*-1.3f*dp,b+normal*-1.3f*dp,b+normal*-.6f*dp,a+normal*-.6f*dp,clear,solid);
        };
        const float base=origin.y+height;
        if(mode_==Mode::stacked) {
            std::size_t n=0;for(const auto& s:series_)n=std::max(n,s.values.size());
            n=std::min(n,slots_);
            std::vector<float> below(n,0.f),above(n,0.f);
            for(const auto& s:series_) {
                for(std::size_t i=0;i<n;++i) {
                    const std::size_t at=s.values.size()>=n ? s.values.size()-n+i : i;
                    above[i]=below[i]+(at<s.values.size() ? std::max(0.f,s.values[at]) : 0.f);
                }
                Rml::Colourb fill=s.color;fill.alpha=highlight_<0 ? 200 : int(&s-series_.data())==highlight_ ? 240 : 38;
                const auto c=fill.ToPremultiplied(opacity);
                for(std::size_t i=1;i<n;++i)
                    quad({x(n,i-1),y(above[i-1])},{x(n,i),y(above[i])},{x(n,i),y(below[i])},{x(n,i-1),y(below[i-1])},c,c);
                below=above;
            }
        } else for(const auto& s:series_) {
            const std::size_t n=std::min(s.values.size(),slots_);
            const std::size_t first=s.values.size()-n;
            if(s.fill) {
                Rml::Colourb top=s.color;top.alpha=70;Rml::Colourb bottom=s.color;bottom.alpha=8;
                for(std::size_t i=1;i<n;++i) {
                    const float y0=y(s.values[first+i-1]),y1=y(s.values[first+i]);
                    const int index=int(mesh.vertices.size());
                    const auto t=top.ToPremultiplied(opacity),b=bottom.ToPremultiplied(opacity);
                    mesh.vertices.insert(mesh.vertices.end(),{{{x(n,i-1),y0},t,{}},{{x(n,i),y1},t,{}},{{x(n,i),base},b,{}},{{x(n,i-1),base},b,{}}});
                    mesh.indices.insert(mesh.indices.end(),{index,index+1,index+2,index,index+2,index+3});
                }
            }
            Rml::Colourb stroke=s.color;if(highlight_>=0 && int(&s-series_.data())!=highlight_)stroke.alpha=60;
            for(std::size_t i=1;i<n;++i)line({x(n,i-1),y(s.values[first+i-1])},{x(n,i),y(s.values[first+i])},stroke);
        }
        geometry_=GetRenderManager()->MakeGeometry(std::move(mesh));
        dirty_=false;
    }
    geometry_.Render(GetAbsoluteOffset(Rml::BoxArea::Border));
}

// Replaces an element's contents only when they changed: each replacement lays the window out again.
void Ui::monitor_rml(const char* id,const std::string& rml) {
    auto& shown=monitor_rml_[id];
    if(shown==rml)return;
    shown=rml;kept_element(id)->SetInnerRML(rml);
}

void Ui::bind_resource_monitor(Rml::ElementDocument* document) {
    monitor_rml_.clear();monitor_hover_={-1,-1};
    for(const char* page:pages)document->GetElementById(std::string("monitor-tab-")+page)->AddEventListener("click",this);
    document->GetElementById("monitor-pause")->AddEventListener("click",this);
    document->GetElementById("resource-monitor")->AddEventListener("windowclose",this);
    if(auto* button=document->GetElementById("monitor-open"))button->AddEventListener("click",this);
    if(auto* fps=document->GetElementById("top-fps"))fps->AddEventListener("click",this); // the top bar's frame rate opens it
    monitor_shown_serial_=UINT64_MAX;monitor_chart_refresh_={};
    // A reload keeps the window as it was.
    for(const char* page:pages) {
        const bool shown=monitor_page_==page;
        document->GetElementById(std::string("monitor-tab-")+page)->SetClass("selected",shown);
        document->GetElementById(std::string("monitor-page-")+page)->SetClass("gone",!shown);
    }
    if(monitor_visible_)static_cast<UiWindow*>(document->GetElementById("resource-monitor"))->SetOpen(true,false);
}

void Ui::set_resource_monitor_open(bool open) {
    if(open==monitor_visible_)return;
    monitor_visible_=open;
    ResourceMonitor::instance().set_active(open);
    monitor_samples_.clear();monitor_threads_.clear();monitor_frames_.clear();monitor_frame_count_=0;
    monitor_shown_serial_=UINT64_MAX;monitor_chart_refresh_={};monitor_paused_=false;monitor_cost_ms_=0;
    if(!document_)return;
    static_cast<UiWindow*>(kept_element("resource-monitor"))->SetOpen(open);
    text("monitor-pause","Pause");text("monitor-live","Live");kept_element("monitor-live")->SetClass("paused",false);
    if(open)show_monitor_page(monitor_page_);
}

void Ui::show_monitor_page(const std::string& page) {
    monitor_page_=page;
    monitor_hover_={-1,-1};
    for(const char* id:{"monitor-cpu-history","monitor-gpu-history"})static_cast<UiChart*>(kept_element(id))->SetHighlight(-1);
    for(std::size_t i=0;i<std::size(pages);++i) {
        const bool shown=page==pages[i];
        kept_element(std::string("monitor-tab-")+pages[i])->SetClass("selected",shown);
        kept_element(std::string("monitor-page-")+pages[i])->SetClass("gone",!shown);
        if(shown)text("monitor-title",page_titles[i]);
    }
    monitor_shown_serial_=UINT64_MAX;monitor_chart_refresh_={};
}

bool Ui::resource_monitor_event(Rml::Event& event) {
    const auto& id=event.GetCurrentElement()->GetId();
    const auto type=event.GetType();
    if(id=="resource-monitor" && type=="windowclose") {set_resource_monitor_open(false);return true;}
    if(type!="click")return false;
    if(id=="monitor-open") {if(restore_window("resource-monitor"))return true;set_resource_monitor_open(!monitor_visible_);return true;}
    if(id=="top-fps") {set_resource_monitor_open(true);static_cast<UiWindow*>(kept_element("resource-monitor"))->Activate();return true;}
    if(id=="monitor-pause") {
        monitor_paused_=!monitor_paused_;
        text("monitor-pause",monitor_paused_ ? "Resume" : "Pause");text("monitor-live",monitor_paused_ ? "Paused" : "Live");
        kept_element("monitor-live")->SetClass("paused",monitor_paused_);
        monitor_shown_serial_=UINT64_MAX;
        return true;
    }
    if(id.starts_with("monitor-tab-")) {show_monitor_page(id.substr(12));return true;}
    return false;
}

void Ui::update_resource_monitor() {
    if(!monitor_visible_ || !document_)return;
    if(monitor_page_=="frame")update_monitor_hover();
    if(monitor_paused_)return;
    const auto started=std::chrono::steady_clock::now();
    auto& monitor=ResourceMonitor::instance();
    monitor_frame_count_=monitor.take_frames(monitor_frame_count_,monitor_frames_);
    const auto serial=monitor.serial();
    if(serial!=monitor_shown_serial_) {
        monitor_shown_serial_=serial;
        monitor.copy(monitor_samples_,monitor_threads_);
        render_resource_monitor();
    }
    if(started>=monitor_chart_refresh_) {
        monitor_chart_refresh_=started+std::chrono::milliseconds(50);
        if(monitor_page_=="overview" || monitor_page_=="frame") {
            const bool detail=monitor_page_=="frame";
            const std::size_t slots=detail ? ResourceMonitor::frame_history : 400;
            std::vector<float> interval,work,gpu;
            const std::size_t n=std::min(slots,monitor_frames_.size());
            for(auto it=monitor_frames_.end()-std::ptrdiff_t(n);it!=monitor_frames_.end();++it) {
                interval.push_back(it->interval);work.push_back(it->work);gpu.push_back(it->gpu_valid ? it->gpu : 0.f);
            }
            const float median=monitor_samples_.empty() ? 0.f : monitor_samples_.back().frame_ms;
            auto* chart=static_cast<UiChart*>(kept_element(detail ? "monitor-frame-detail-chart" : "monitor-frame-chart"));
            chart->Set(UiChart::Mode::lines,{{std::move(gpu),color("c3")},{std::move(work),color("c4")},{std::move(interval),color("cw")}},slots,0.f,median);
            monitor_rml(detail ? "monitor-frame-detail-key" : "monitor-frame-key",
                key({{"Frame","cw"},{"Application thread work","c4"},{"Graphics card","c3"}},scale_ms(chart->Ceiling())));
        }
    }
    const double spent=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    monitor_cost_ms_=monitor_cost_ms_>0 ? monitor_cost_ms_*.95+spent*.05 : spent;
}

// The legend row under the pointer on the Frame time page picks out its series in the chart above it.
void Ui::update_monitor_hover() {
    const char* legends[2]{"monitor-cpu-history-key","monitor-gpu-history-key"};
    const char* charts[2]{"monitor-cpu-history","monitor-gpu-history"};
    auto* hovered=context_->GetHoverElement();
    for(int k=0;k<2;++k) {
        auto* container=kept_element(legends[k]);
        int series=-1;
        for(auto* element=hovered;element && element!=container;element=element->GetParentNode())
            if(element->GetParentNode()==container) {series=element->GetAttribute<int>("data-series",-1);break;}
        if(series==monitor_hover_[k])continue;
        monitor_hover_[k]=series;
        static_cast<UiChart*>(kept_element(charts[k]))->SetHighlight(series);
        container->SetClass("hovering",series>=0);
        for(int i=0;i<container->GetNumChildren();++i)container->GetChild(i)->SetClass("hover",i==series);
        // The cached contents now differ from the rows' classes; the next sample writes them again.
        monitor_rml_.erase(legends[k]);
    }
}

void Ui::render_resource_monitor() {
    if(monitor_samples_.empty())return;
    const auto& s=monitor_samples_.back();
    const auto cores=ResourceMonitor::instance().logical_cores();
    const auto series=[&](auto get){std::vector<float> v;v.reserve(monitor_samples_.size());for(const auto& x:monitor_samples_)v.push_back(float(get(x)));return v;};
    const auto history=ResourceMonitor::history;
    std::uint64_t peak_private=0;for(const auto& x:monitor_samples_)peak_private=std::max(peak_private,x.private_bytes);
    const float net_in=s.udp_in_kbps+s.http_in_kbps,net_out=s.udp_out_kbps+s.http_out_kbps;
    const bool region=s.region_age>=0;
    // The sidebar and the footer, on every page.
    text("monitor-tab-overview-detail",format("%.0f FPS",s.fps)+" · "+format("%.1f %% processor",s.process_percent));
    text("monitor-tab-frame-detail",ms(s.frame_ms)+" median · 1% "+ms(s.frame_low_ms));
    const auto analysis=analyse(monitor_samples_);
    text("monitor-tab-bottleneck-detail",analysis.limit==Analysis::limit_none ? "Measuring" :
        std::string(limit_name(analysis.limit))+" · "+format("%.1f",analysis.limit==Analysis::limit_gpu ? analysis.gpu : analysis.limit==Analysis::limit_app ? analysis.app :
            analysis.limit==Analysis::limit_draw ? analysis.draw : analysis.busiest)+" of "+ms(analysis.frame));
    {
        unsigned top=0;for(unsigned i=1;i<subsystem_count;++i)if(s.subsystem_cores[i]>s.subsystem_cores[top])top=i;
        text("monitor-tab-subsystems-detail",std::to_string(subsystem_count)+" parts · "+subsystem_names[top]);
    }
    text("monitor-tab-threads-detail",format("%.1f cores",s.cores)+" of "+std::to_string(cores));
    text("monitor-tab-memory-detail",gb(s.private_bytes)+" · VRAM "+gb(s.vram));
    text("monitor-tab-network-detail","in "+kbps(net_in)+" · out "+kbps(net_out));
    text("monitor-tab-disk-detail",kBps(s.disk_read_kBps+s.disk_write_kBps)+" · cache "+gb(s.cache_bytes));
    text("monitor-tab-scene-detail",count(s.avatars)+(s.avatars==1 ? " avatar · " : " avatars · ")+count(s.instances)+" objects");
    text("monitor-tab-region-detail",region ? format("Dilation %.2f",s.region[0]) : "No statistics yet");
    text("monitor-nav-fps",format("%.0f",s.fps));
    text("monitor-nav-ms",ms(s.frame_ms));
    static_cast<UiChart*>(kept_element("monitor-nav-chart"))->Set(UiChart::Mode::lines,{{series([](const Sample& x){return x.fps;}),color("c4"),true}},history);
    text("monitor-footer-left","Every 0.5 s · 60 s of history · monitor "+ms2(monitor_cost_ms_)+" per frame");
    text("monitor-footer-right",ResourceMonitor::instance().device_name());

    if(monitor_page_=="overview") {
        text("monitor-cpu-value",format("%.1f",s.process_percent));
        text("monitor-cpu-note",format("%.1f cores",s.cores));
        text("monitor-cpu-sub",format("Machine %.0f %%",s.machine_percent));
        static_cast<UiChart*>(kept_element("monitor-cpu-chart"))->Set(UiChart::Mode::lines,{{series([](const Sample& x){return x.process_percent;}),color("c3"),true}},history);
        text("monitor-gpu-value",s.gpu_valid ? format("%.1f",s.gpu_ms) : "--");
        text("monitor-gpu-note",format("%.0f FPS",s.fps));
        text("monitor-gpu-sub","Shadows "+ms(s.gpu[gpu_shadows])+" · objects "+ms(s.gpu[gpu_objects]));
        static_cast<UiChart*>(kept_element("monitor-gpu-chart"))->Set(UiChart::Mode::lines,{{series([](const Sample& x){return x.gpu_ms;}),color("c0"),true}},history);
        text("monitor-memory-value",format("%.2f",double(s.private_bytes)/1e9));
        text("monitor-memory-note","peak "+gb(peak_private));
        text("monitor-memory-sub","Working set "+gb(s.working_set)+" · free "+gb(s.ram_available));
        static_cast<UiChart*>(kept_element("monitor-memory-spark"))->Set(UiChart::Mode::lines,{{series([](const Sample& x){return double(x.private_bytes)/1e9;}),color("c4"),true}},history);
        text("monitor-vram-value",format("%.2f",double(s.vram)/1e9));
        text("monitor-vram-note","budget "+gb(s.vram_budget));
        text("monitor-vram-sub","Textures "+gb(s.video[video_textures])+" · geometry "+gb(s.video[video_geometry]));
        static_cast<UiChart*>(kept_element("monitor-vram-chart"))->Set(UiChart::Mode::lines,{{series([](const Sample& x){return double(x.vram)/1e9;}),color("c5"),true}},history);
        text("monitor-net-value",net_in>=1000 ? format("%.1f",net_in/1000) : format(net_in<10 ? "%.1f" : "%.0f",net_in));
        text("monitor-net-unit",net_in>=1000 ? "Mb/s incoming" : "kb/s incoming");
        text("monitor-net-note",s.ping_ms>=0 ? format("ping %.0f ms",s.ping_ms) : "no ping");
        text("monitor-net-sub","Outgoing "+kbps(net_out)+" · resent "+format("%.1f %%",s.loss_percent));
        static_cast<UiChart*>(kept_element("monitor-net-spark"))->Set(UiChart::Mode::lines,{
            {series([](const Sample& x){return x.udp_in_kbps+x.http_in_kbps;}),color("c4"),true},{series([](const Sample& x){return x.udp_out_kbps+x.http_out_kbps;}),color("c1")}},history);
        const double disk=s.disk_read_kBps+s.disk_write_kBps;
        text("monitor-disk-value",disk>=1000 ? format("%.1f",disk/1000) : format("%.0f",disk));
        text("monitor-disk-unit",disk>=1000 ? "MB/s" : "KB/s");
        text("monitor-disk-note","cache "+gb(s.cache_bytes)+" / "+gb(s.cache_limit));
        text("monitor-disk-sub","Read "+kBps(s.disk_read_kBps)+" · written "+kBps(s.disk_write_kBps));
        static_cast<UiChart*>(kept_element("monitor-disk-spark"))->Set(UiChart::Mode::lines,{
            {series([](const Sample& x){return x.disk_read_kBps;}),color("c0"),true},{series([](const Sample& x){return x.disk_write_kBps;}),color("c1")}},history);
        text("monitor-frame-note",format("%.0f FPS",s.fps)+" · median "+ms(s.frame_ms)+" · 1% "+ms(s.frame_low_ms));
        std::vector<Part> cpu,gpu;
        float cpu_total=0;for(unsigned i=0;i<cpu_part_count;++i) {cpu.push_back({cpu_part_names[i],s.cpu[i],cpu_colors[i],ms(s.cpu[i])});cpu_total+=s.cpu[i];}
        for(unsigned i=0;i<gpu_part_count;++i)gpu.push_back({gpu_part_names[i],s.gpu[i],gpu_colors[i],ms(s.gpu[i])});
        monitor_rml("monitor-cpu-breakdown",breakdown("Application thread",ms(cpu_total)+", "+ms(s.cpu[cpu_waiting])+" of it waiting",cpu,cpu_total));
        monitor_rml("monitor-gpu-breakdown",breakdown("Graphics card",s.gpu_valid ? ms(s.gpu_ms) : "no timings",gpu,s.gpu_ms));
        // Biggest consumer of each resource, as a share of that resource.
        std::string rml;
        const auto row=[&](const char* resource,const std::string& name,double share,const std::string& value) {
            rml+="<div class=\"monitor-consumer\"><div class=\"monitor-consumer-resource\">"+std::string(resource)+"</div><div class=\"monitor-consumer-body\"><div class=\"monitor-consumer-name\">"+
                 escape(name)+format(" · %.0f %% of the total",share*100.)+"</div>"+meter(share)+"</div><div class=\"monitor-consumer-value\">"+escape(value)+"</div></div>";
        };
        {
            unsigned top=0;float total=0;for(unsigned i=0;i<subsystem_count;++i){total+=s.subsystem_cores[i];if(s.subsystem_cores[i]>s.subsystem_cores[top])top=i;}
            row("Processor",subsystem_names[top],total>0 ? s.subsystem_cores[top]/total : 0.,format("%.1f %%",100.*s.subsystem_cores[top]/float(cores)));
        }
        {
            unsigned top=0;for(unsigned i=0;i<gpu_part_count;++i)if(s.gpu[i]>s.gpu[top])top=i;
            row("Graphics card",gpu_part_names[top],s.gpu_ms>0 ? s.gpu[top]/s.gpu_ms : 0.,ms(s.gpu[top]));
        }
        {
            unsigned top=0;for(unsigned i=0;i<video_part_count;++i)if(s.video[i]>s.video[top])top=i;
            row("Video memory",video_part_names[top],s.vram ? double(s.video[top])/double(s.vram) : 0.,gb(s.video[top]));
        }
        {
            const bool world=s.udp_in_kbps+s.udp_out_kbps>=s.http_in_kbps+s.http_out_kbps;
            const double total=net_in+net_out,part=world ? s.udp_in_kbps+s.udp_out_kbps : s.http_in_kbps+s.http_out_kbps;
            row("Network",world ? "World (simulator)" : "Assets and services",total>0 ? part/total : 0.,kbps(part));
        }
        {
            const bool reads=s.disk_read_kBps>=s.disk_write_kBps;const double total=s.disk_read_kBps+s.disk_write_kBps;
            row("Disk",reads ? "Asset cache reads" : "Asset cache writes",total>0 ? (reads ? s.disk_read_kBps : s.disk_write_kBps)/total : 0.,kBps(reads ? s.disk_read_kBps : s.disk_write_kBps));
        }
        monitor_rml("monitor-consumers",rml);
    } else if(monitor_page_=="bottleneck") {
        render_bottleneck(analysis);
    } else if(monitor_page_=="frame") {
        unsigned stutters=0;for(const auto& x:monitor_samples_)stutters+=x.stutters;
        float worst=0;for(const auto& x:monitor_samples_)worst=std::max(worst,x.frame_max_ms);
        monitor_rml("monitor-frame-stats",stats({{"Frames per second",format("%.0f",s.fps)},{"Median frame",ms2(s.frame_ms)},
            {"1% slowest",ms2(s.frame_low_ms)},{"Worst, last minute",ms2(worst)},{"Stutters, last minute",count(stutters)},
            {"Application thread work",ms2(s.work_ms)},{"Graphics card",s.gpu_valid ? ms2(s.gpu_ms) : "--"}}));
        text("monitor-frame-detail-note",count(std::min<std::size_t>(monitor_frames_.size(),ResourceMonitor::frame_history))+" frames · median line");
        std::vector<UiChart::Series> cpu,gpu;std::vector<Part> cpu_key,gpu_key;
        for(unsigned i=0;i<cpu_waiting;++i) {
            cpu.push_back({series([i](const Sample& x){return x.cpu[i];}),color(cpu_colors[i])});
            cpu_key.push_back({cpu_part_names[i],s.cpu[i],cpu_colors[i],ms2(s.cpu[i])});
        }
        for(unsigned i=0;i<gpu_part_count;++i) {
            gpu.push_back({series([i](const Sample& x){return x.gpu[i];}),color(gpu_colors[i])});
            gpu_key.push_back({gpu_part_names[i],s.gpu[i],gpu_colors[i],ms2(s.gpu[i])});
        }
        auto* cpu_chart=static_cast<UiChart*>(kept_element("monitor-cpu-history"));cpu_chart->Set(UiChart::Mode::stacked,std::move(cpu),history);
        auto* gpu_chart=static_cast<UiChart*>(kept_element("monitor-gpu-history"));gpu_chart->Set(UiChart::Mode::stacked,std::move(gpu),history);
        text("monitor-cpu-history-note","work per frame · top "+scale_ms(cpu_chart->Ceiling()));
        text("monitor-gpu-history-note","per frame · top "+scale_ms(gpu_chart->Ceiling()));
        monitor_rml("monitor-cpu-history-key",legend(cpu_key,monitor_hover_[0]));
        monitor_rml("monitor-gpu-history-key",legend(gpu_key,monitor_hover_[1]));
    } else if(monitor_page_=="subsystems") {
        std::vector<unsigned> order(subsystem_count);for(unsigned i=0;i<subsystem_count;++i)order[i]=i;
        std::sort(order.begin(),order.end(),[&](unsigned a,unsigned b){return s.subsystem_cores[a]>s.subsystem_cores[b];});
        float peak=0;for(const float c:s.subsystem_cores)peak=std::max(peak,c);
        std::string rml="<div class=\"monitor-row monitor-columns\"><span class=\"monitor-cell-name\">Part</span><span class=\"monitor-cell-meter\"></span>"
                        "<span class=\"monitor-cell-number\">Processor</span><span class=\"monitor-cell-number\">Frame</span><span class=\"monitor-cell-number\">GPU</span></div>";
        for(const auto i:order)
            rml+="<div class=\"monitor-row\"><span class=\"monitor-cell-name\">"+std::string(subsystem_names[i])+"</span><span class=\"monitor-cell-meter\">"+
                 meter(peak>0 ? s.subsystem_cores[i]/peak : 0.)+"</span><span class=\"monitor-cell-number\">"+format("%.1f %%",100.*s.subsystem_cores[i]/float(cores))+
                 "</span><span class=\"monitor-cell-number\">"+(s.subsystem_frame_ms[i]>0 ? ms2(s.subsystem_frame_ms[i]) : "")+"</span><span class=\"monitor-cell-number\">"+
                 (s.subsystem_gpu_ms[i]>0 ? ms2(s.subsystem_gpu_ms[i]) : "")+"</span></div>";
        monitor_rml("monitor-subsystems",rml);
    } else if(monitor_page_=="threads") {
        float peak=0;for(const auto& t:monitor_threads_)peak=std::max(peak,t.cores);
        std::string rml="<div class=\"monitor-row monitor-columns\"><span class=\"monitor-cell-name\">Thread</span><span class=\"monitor-cell-group\">Part</span>"
                        "<span class=\"monitor-cell-meter\"></span><span class=\"monitor-cell-number\">Of a core</span><span class=\"monitor-cell-number\">Of the machine</span></div>";
        for(const auto& t:monitor_threads_)
            rml+="<div class=\"monitor-row\"><span class=\"monitor-cell-name\">"+escape(t.name)+(t.count>1 ? " ×"+std::to_string(t.count) : std::string())+
                 "</span><span class=\"monitor-cell-group\">"+subsystem_names[t.subsystem]+"</span><span class=\"monitor-cell-meter\">"+meter(peak>0 ? t.cores/peak : 0.)+
                 "</span><span class=\"monitor-cell-number\">"+format("%.1f %%",100.*t.cores)+"</span><span class=\"monitor-cell-number\">"+format("%.2f %%",100.*t.cores/float(cores))+"</span></div>";
        monitor_rml("monitor-threads",rml);
    } else if(monitor_page_=="memory") {
        monitor_rml("monitor-memory-stats",stats({{"Private",gb(s.private_bytes)},{"Peak, last minute",gb(peak_private)},{"Working set",gb(s.working_set)},
            {"Budgeted caches",size(s.managed)+" / "+size(s.managed_budget)},{"Machine free",gb(s.ram_available)+" / "+gb(s.ram_total)},
            {"Video memory",gb(s.vram)+" / "+gb(s.vram_budget)},{"Shared GPU memory",gb(s.vram_shared)}}));
        auto* chart=static_cast<UiChart*>(kept_element("monitor-memory-chart"));
        chart->Set(UiChart::Mode::lines,{{series([](const Sample& x){return double(x.private_bytes)/1e9;}),color("c4"),true},
            {series([](const Sample& x){return double(x.working_set)/1e9;}),color("c0")},{series([](const Sample& x){return double(x.vram)/1e9;}),color("c5")}},history);
        monitor_rml("monitor-memory-key",key({{"Private","c4"},{"Working set","c0"},{"Video memory","c5"}},format("%.1f GB",chart->Ceiling())));
        std::vector<Part> parts;
        for(unsigned i=0;i<video_part_count;++i)parts.push_back({video_part_names[i],double(s.video[i]),video_colors[i],size(s.video[i])});
        text("monitor-video-note",gb(s.vram)+" of "+gb(s.vram_budget));
        monitor_rml("monitor-video-breakdown",breakdown("In use",format("%.0f %% of the budget",s.vram_budget ? 100.*double(s.vram)/double(s.vram_budget) : 0.),parts,double(s.vram)));
    } else if(monitor_page_=="network") {
        monitor_rml("monitor-network-stats",stats({{"World in",kbps(s.udp_in_kbps)},{"World out",kbps(s.udp_out_kbps)},
            {"Assets and services in",kbps(s.http_in_kbps)},{"Assets and services out",kbps(s.http_out_kbps)},
            {"Ping",s.ping_ms>=0 ? format("%.0f ms",s.ping_ms) : "--"},{"Resent",format("%.1f %%",s.loss_percent)},
            {"Packets in",format("%.0f /s",s.packets_in)},{"Packets out",format("%.0f /s",s.packets_out)},{"Requests",format("%.1f /s",s.http_requests)}}));
        auto* chart=static_cast<UiChart*>(kept_element("monitor-network-chart"));
        chart->Set(UiChart::Mode::lines,{{series([](const Sample& x){return x.udp_in_kbps;}),color("c4"),true},{series([](const Sample& x){return x.http_in_kbps;}),color("c0"),true},
            {series([](const Sample& x){return x.udp_out_kbps+x.http_out_kbps;}),color("c1")}},history);
        monitor_rml("monitor-network-key",key({{"World in","c4"},{"Assets in","c0"},{"Out","c1"}},kbps(chart->Ceiling())));
        auto* ping=static_cast<UiChart*>(kept_element("monitor-ping-chart"));
        ping->Set(UiChart::Mode::lines,{{series([](const Sample& x){return std::max(0.f,x.ping_ms);}),color("c2"),true}},history);
        text("monitor-ping-chart-note","top "+format("%.0f ms",ping->Ceiling()));
    } else if(monitor_page_=="disk") {
        monitor_rml("monitor-disk-stats",stats({{"Read",kBps(s.disk_read_kBps)},{"Written",kBps(s.disk_write_kBps)},
            {"Asset cache",gb(s.cache_bytes)},{"Cache limit",gb(s.cache_limit)},{"Cache full",format("%.0f %%",s.cache_limit ? 100.*double(s.cache_bytes)/double(s.cache_limit) : 0.)}}));
        auto* chart=static_cast<UiChart*>(kept_element("monitor-disk-chart"));
        chart->Set(UiChart::Mode::lines,{{series([](const Sample& x){return x.disk_read_kBps;}),color("c0"),true},{series([](const Sample& x){return x.disk_write_kBps;}),color("c1"),true}},history);
        monitor_rml("monitor-disk-key",key({{"Read","c0"},{"Written","c1"}},kBps(chart->Ceiling())));
    } else if(monitor_page_=="scene") {
        monitor_rml("monitor-scene-stats",stats({{"Avatars",count(s.avatars)},{"Objects",count(s.instances)},{"In view",count(s.visible_instances)},
            {"Hidden by occlusion",count(s.occluded)},{"Draws",count(s.draws)},{"Triangles",count(s.triangles)},{"Shadow draws",count(s.shadow_draws)},
            {"Meshes on the GPU",count(s.meshes)},{"Lights",count(s.lights)},{"Particles",count(s.particles)},{"Reflection probes",count(s.probes)},
            {"Assets pending",count(s.pending)},{"Assets failed",count(s.failed)},{"Fetch queue",count(s.fetch_queued)},{"Decode queue",count(s.decode_queued)}}));
        auto* chart=static_cast<UiChart*>(kept_element("monitor-scene-chart"));
        chart->Set(UiChart::Mode::lines,{{series([](const Sample& x){return double(x.draws);}),color("c3"),true},{series([](const Sample& x){return double(x.visible_instances);}),color("c4")}},history);
        monitor_rml("monitor-scene-key",key({{"Draws","c3"},{"Objects in view","c4"}},count(std::uint64_t(chart->Ceiling()))));
    } else if(monitor_page_=="region") {
        if(!region) monitor_rml("monitor-region-stats","<div class=\"monitor-empty\">The region has not sent its statistics.</div>");
        else {
            const auto& r=s.region;
            monitor_rml("monitor-region-stats",stats({{"Time dilation",format("%.2f",r[0])},{"Simulator FPS",format("%.0f",r[1])},
                {"Physics FPS",format("%.0f",r[2])},{"Frame",ms2(r[4])},{"Spare time",ms2(r[32])},{"Scripts",ms2(r[10])},{"Physics",ms2(r[7])},
                {"Network",ms2(r[5])},{"Agents",format("%.0f",r[13])+format(" + %.0f child",r[14])},
                {"Objects",format("%.0f",r[11])+(s.object_capacity ? " / "+count(s.object_capacity) : std::string())},{"Active objects",format("%.0f",r[12])},
                {"Active scripts",format("%.0f",r[15])},{"Scripts run",format("%.0f %%",r[35])},{"Script events",format("%.0f /s",r[31])},
                {"Packets in",format("%.0f /s",r[17])},{"Packets out",format("%.0f /s",r[18])},{"Pending downloads",format("%.0f",r[19])},
                {"Updated",format("%.0f s ago",s.region_age)}}));
        }
        auto* chart=static_cast<UiChart*>(kept_element("monitor-region-chart"));
        chart->Set(UiChart::Mode::lines,{{series([](const Sample& x){return x.region_age>=0 ? x.region[1] : 0.f;}),color("c4"),true},
            {series([](const Sample& x){return x.region_age>=0 ? x.region[2] : 0.f;}),color("c0")},
            {series([](const Sample& x){return x.region_age>=0 ? 45.f*x.region[0] : 0.f;}),color("c2")}},history,0.f,45.f);
        monitor_rml("monitor-region-key",key({{"Simulator FPS","c4"},{"Physics FPS","c0"},{"Time dilation (45 = 1.0)","c2"}},format("%.0f",chart->Ceiling())));
    }
}

void Ui::render_bottleneck(const Analysis& a) {
    const auto& s=monitor_samples_.back();
    if(a.limit==Analysis::limit_none) {monitor_rml("monitor-bottleneck-verdict","<div class=\"monitor-verdict-title\">Measuring</div>");return;}
    text("monitor-bottleneck-window",format("last %.0f s",a.samples*.5)+" · "+format("%.0f FPS",1000./a.frame));
    // The verdict.
    {
        std::string title,css,line;
        const auto cpu_side=(a.render_thread ? "the processor side (both threads) needs " : "the processor side needs ")+ms(a.cpu_path);
        switch(a.limit) {
        case Analysis::limit_gpu:
            title="Graphics card bound";css="gpu";
            line="The graphics card is busy "+ms(a.gpu)+" of each "+ms(a.frame)+" frame; "+cpu_side+". Cheaper rendering raises the frame rate; processor work does not.";break;
        case Analysis::limit_app:
            title="Application thread bound";css="cpu";
            line="The application thread works "+ms(a.app)+" of each "+ms(a.frame)+" frame"+(a.render_thread ? ", the render thread "+ms(a.draw) : std::string())+
                 "; the graphics card needs "+ms(a.gpu)+". Processor work on that thread raises the frame rate.";break;
        case Analysis::limit_draw:
            title="Render thread bound";css="draw";
            line="Culling and encoding the draw take "+ms(a.draw)+" of each "+ms(a.frame)+" frame; the application thread needs "+ms(a.app)+
                 " and the graphics card "+ms(a.gpu)+".";break;
        case Analysis::limit_capped:
            title="Capped by vertical sync";css="capped";
            line="Every path finishes within "+ms(a.busiest)+", under the display's "+ms(a.frame)+". Without VSync it would run near "+
                 format("%.0f FPS",1000./a.busiest)+", limited by the "+(a.gpu>=a.cpu_path ? std::string("graphics card") : a.render_thread && a.draw>a.app ? std::string("render thread") : std::string("application thread"))+".";break;
        default:
            title="Not limited by measured work";
            line="The slowest path takes "+ms(a.busiest)+" of each "+ms(a.frame)+" frame; the rest is waiting the timers do not cover (Present "+ms(a.present)+
                 ", the frame slot "+ms(a.wait)+", the system).";break;
        }
        monitor_rml("monitor-bottleneck-verdict","<div class=\"monitor-verdict-title "+css+"\">"+escape(title)+"</div><div class=\"monitor-verdict-text\">"+escape(line)+"</div>");
    }
    // The paths against the frame.
    {
        std::string rml;
        const auto path=[&](const std::string& name,float value,bool limit) {
            rml+="<div class=\"monitor-path"+std::string(limit ? " limit" : "")+"\"><span class=\"monitor-path-name\">"+escape(name)+"</span>"+
                 meter(a.frame>0 ? value/a.frame : 0.)+"<span class=\"monitor-path-value\">"+ms2(value)+"</span></div>";
        };
        path("Frame",a.frame,false);
        path("Graphics card",a.gpu,a.limit==Analysis::limit_gpu);
        path("Application thread",a.app,a.limit==Analysis::limit_app);
        if(a.render_thread)path("Render thread",a.draw,a.limit==Analysis::limit_draw);
        path("Waiting for a frame slot",a.wait,false);
        path("Present",a.present,a.limit==Analysis::limit_capped);
        monitor_rml("monitor-bottleneck-paths",rml);
    }
    // Every part, by what halving it would gain.
    {
        struct Item {std::string name;const char* where;float ms,gain;};
        std::vector<Item> items;
        for(unsigned i=0;i<gpu_part_count;++i)if(a.gpu_parts[i]>.01f)
            items.push_back({gpu_part_names[i],"Graphics card",a.gpu_parts[i],a.gain(a.gpu-a.gpu_parts[i]/2,a.app,a.draw)});
        for(unsigned i=0;i<cpu_waiting;++i)if(a.cpu[i]>.01f) {
            const bool draw=a.draw_part(i);
            items.push_back({cpu_part_names[i],draw ? "Render thread" : "Application thread",a.cpu[i],
                draw ? a.gain(a.gpu,a.app,a.draw-a.cpu[i]/2) : a.gain(a.gpu,a.app-a.cpu[i]/2,a.draw)});
        }
        std::sort(items.begin(),items.end(),[](const Item& x,const Item& y){return std::abs(x.gain-y.gain)>.05f ? x.gain>y.gain : x.ms>y.ms;});
        if(items.size()>10)items.resize(10);
        float peak=0;for(const auto& item:items)peak=std::max(peak,item.ms);
        std::string rml="<div class=\"monitor-row monitor-columns\"><span class=\"monitor-cell-name\">Part</span><span class=\"monitor-focus-where\">Runs on</span>"
                        "<span class=\"monitor-cell-meter\"></span><span class=\"monitor-cell-number\">Per frame</span><span class=\"monitor-cell-number\">Gain</span></div>";
        for(const auto& item:items) {
            const bool helps=item.gain>=.5f;
            rml+="<div class=\"monitor-row\"><span class=\"monitor-cell-name\">"+escape(item.name)+"</span><span class=\"monitor-focus-where\">"+item.where+
                 "</span><span class=\"monitor-cell-meter\">"+meter(peak>0 ? item.ms/peak : 0.)+"</span><span class=\"monitor-cell-number\">"+ms2(item.ms)+
                 "</span><span class=\"monitor-cell-number "+(helps ? "monitor-gain" : "monitor-idle")+"\">"+(helps ? format("+%.0f FPS",item.gain) : std::string("none"))+"</span></div>";
        }
        monitor_rml("monitor-bottleneck-focus",rml);
    }
    // Stutters: each slow frame is put down to the part that rose furthest above its usual time.
    {
        const std::size_t n=monitor_frames_.size();
        std::string rml;
        if(n<30) rml="<div class=\"monitor-empty\">Measuring</div>";
        else {
            const auto median=[&](auto get){std::vector<float> v;v.reserve(n);for(const auto& f:monitor_frames_)v.push_back(get(f));
                std::nth_element(v.begin(),v.begin()+std::ptrdiff_t(n/2),v.end());return v[n/2];};
            const float typical=median([](const Frame& f){return f.interval;});
            constexpr unsigned parts=cpu_waiting+gpu_part_count;
            std::array<float,parts> usual{};
            for(unsigned i=0;i<cpu_waiting;++i)usual[i]=median([i](const Frame& f){return f.cpu[i];});
            for(unsigned i=0;i<gpu_part_count;++i)usual[cpu_waiting+i]=median([i](const Frame& f){return f.gpu_valid ? f.gpu_parts[i] : 0.f;});
            std::array<unsigned,parts+1> blamed{};std::array<float,parts+1> excess{};unsigned spikes=0;
            for(const auto& f:monitor_frames_) {
                if(!(f.interval>2.f*typical && f.interval>8.f))continue;
                ++spikes;
                unsigned worst=parts;float most=0;
                for(unsigned i=0;i<parts;++i) {
                    const float value=i<cpu_waiting ? f.cpu[i] : f.gpu_valid ? f.gpu_parts[i-cpu_waiting] : 0.f;
                    if(value-usual[i]>most) {most=value-usual[i];worst=i;}
                }
                // A rise that explains under a quarter of the extra time is not the cause.
                if(most<.25f*(f.interval-typical)) {worst=parts;most=f.interval-typical;}
                ++blamed[worst];excess[worst]+=most;
            }
            text("monitor-bottleneck-stutter-note",count(spikes)+" in the last "+count(n)+" frames");
            if(!spikes) rml="<div class=\"monitor-empty\">No frame took twice the usual time.</div>";
            else {
                std::vector<unsigned> order;for(unsigned i=0;i<=parts;++i)if(blamed[i])order.push_back(i);
                std::sort(order.begin(),order.end(),[&](unsigned x,unsigned y){return blamed[x]>blamed[y];});
                for(const auto i:order) {
                    const std::string name=i==parts ? "Unmeasured (system, Present, messages)" : i<cpu_waiting ? cpu_part_names[i] : gpu_part_names[i-cpu_waiting];
                    const char* where=i==parts ? "" : i<cpu_waiting ? (a.draw_part(i) ? "Render thread" : "Application thread") : "Graphics card";
                    rml+="<div class=\"monitor-row\"><span class=\"monitor-cell-name\">"+escape(name)+"</span><span class=\"monitor-focus-where\">"+where+
                         "</span><span class=\"monitor-cell-number\">"+count(blamed[i])+(blamed[i]==1 ? " frame" : " frames")+"</span><span class=\"monitor-cell-number\">+"+
                         ms(excess[i]/float(blamed[i]))+"</span></div>";
                }
            }
        }
        monitor_rml("monitor-bottleneck-stutters",rml);
    }
    // What else shapes the reading.
    {
        std::vector<std::pair<bool,std::string>> notes;
        if(s.pending || s.fetch_queued || s.decode_queued)
            notes.push_back({true,"Still loading: "+count(s.pending)+" assets pending. Measure again once streaming settles."});
        if(s.vram_budget && double(s.vram)>.9*double(s.vram_budget))
            notes.push_back({true,"Video memory is at "+format("%.0f %%",100.*double(s.vram)/double(s.vram_budget))+" of its budget; textures may be held back."});
        if(s.machine_percent>90 && s.process_percent<.6f*s.machine_percent)
            notes.push_back({true,"The machine's processor is "+format("%.0f %%",s.machine_percent)+" busy, mostly outside the viewer."});
        if(s.frame_ms>0 && s.frame_low_ms>1.5f*s.frame_ms)
            notes.push_back({false,"Uneven pacing: the slowest 1 % of frames take "+format("%.1f",s.frame_low_ms/s.frame_ms)+" times the median."});
        if(s.region_age>=0 && s.region[0]>0 && s.region[0]<.9f)
            notes.push_back({false,"The region runs at time dilation "+format("%.2f",s.region[0])+": the simulator is behind. That slows the world, not the frame rate."});
        if(a.limit==Analysis::limit_capped)notes.push_back({false,"Turn VSync off (Settings > Performance > Frame) to measure what limits the frame rate."});
        if(a.render_thread && a.limit==Analysis::limit_draw)
            notes.push_back({false,"With the render thread the draw also waits for the interface's layout, which counts as encoding."});
        std::string rml;
        for(const auto& [warn,line]:notes)rml+="<div class=\"monitor-note"+std::string(warn ? " warn" : "")+"\">"+escape(line)+"</div>";
        if(rml.empty())rml="<div class=\"monitor-empty\">Nothing unusual.</div>";
        monitor_rml("monitor-bottleneck-notes",rml);
    }
}
}
