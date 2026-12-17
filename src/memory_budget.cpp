#include "memory_budget.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

namespace prism::memory {
namespace {
constexpr std::array<unsigned,pool_count> weights{16,20,8,4,1,1,4,4,2,2,1,1};
static_assert([]{unsigned total=0;for(auto w:weights)total+=w;return total;}()==64);
std::uint64_t add(std::uint64_t a,std::uint64_t b) {return a>UINT64_MAX-b ? UINT64_MAX : a+b;}
std::uint64_t ticks() {return GetTickCount64();}
std::atomic_uint64_t ram_limit{0},vram_limit{0};
// A machine with only limit of RAM: the system and other programs hold a quarter of it, this process
// what it holds here, and Windows keeps a sixteenth available by paging (its standby list).
Host limited(Host host,std::uint64_t limit,std::uint64_t paged) {
    if(!limit || limit>=host.physical)return host;
    PROCESS_MEMORY_COUNTERS_EX process{};process.cb=sizeof(process);
    const auto own=K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process),sizeof(process)) ? std::uint64_t(process.PrivateUsage) : 0;
    const auto held=own+limit/4,available=std::max(limit>held ? limit-held : 0,limit/16);
    return {limit,std::min(host.available,available),std::min(host.commit_available,add(available,paged)),host.commit_growth};
}
}
namespace {
// The page files as configured (PagingFiles: "path [initial maximum]" in megabytes; no sizes, or
// zeros, leaves the size to Windows; "?:" leaves the volume to it as well, and ExistingPageFiles
// then names the file in use). A file whose volume cannot be read is taken as unable to grow.
std::vector<std::wstring> registry_strings(const wchar_t* name) {
    const wchar_t* key=L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management";
    std::wstring text;DWORD bytes=0;std::vector<std::wstring> result;
    if(RegGetValueW(HKEY_LOCAL_MACHINE,key,name,RRF_RT_REG_MULTI_SZ,nullptr,nullptr,&bytes)!=ERROR_SUCCESS || bytes<sizeof(wchar_t))return result;
    text.resize(bytes/sizeof(wchar_t));
    if(RegGetValueW(HKEY_LOCAL_MACHINE,key,name,RRF_RT_REG_MULTI_SZ,nullptr,text.data(),&bytes)!=ERROR_SUCCESS)return result;
    text.resize(bytes/sizeof(wchar_t));
    for(std::size_t begin=0;begin<text.size();) {
        auto end=text.find(L'\0',begin);if(end==std::wstring::npos)end=text.size();
        if(end>begin)result.push_back(text.substr(begin,end-begin));
        begin=end+1;
    }
    return result;
}
std::vector<PageFile> page_files() {
    std::vector<PageFile> result;
    const auto letter=[](const std::wstring& entry) -> wchar_t {
        const auto colon=entry.find(L':');
        return colon==std::wstring::npos || colon==0 ? L'?' : entry[colon-1];
    };
    const auto configured=registry_strings(L"PagingFiles"),existing=registry_strings(L"ExistingPageFiles");
    for(std::size_t index=0;index<configured.size();++index) {
        const auto& entry=configured[index];PageFile file;
        // After the path: the initial and maximum sizes.
        std::uint64_t sizes[2]{};unsigned found=0;
        for(auto at=entry.find(L' ');at<entry.size() && found<2;) {
            while(at<entry.size() && entry[at]==L' ')++at;
            if(at>=entry.size() || entry[at]<L'0' || entry[at]>L'9')break;
            std::uint64_t value=0;
            for(;at<entry.size() && entry[at]>=L'0' && entry[at]<=L'9';++at)value=std::min<std::uint64_t>(value*10+(entry[at]-L'0'),UINT64_MAX>>21);
            sizes[found++]=value;
        }
        if(found==2 && sizes[1])file.maximum=sizes[1]<<20;
        auto drive=letter(entry);
        if(drive==L'?' && !existing.empty())drive=letter(existing[index<existing.size() ? index : 0]);
        const wchar_t root[]{drive,L':',L'\\',0};ULARGE_INTEGER free{},total{};
        if(drive==L'?' || !GetDiskFreeSpaceExW(root,nullptr,&total,&free))continue;
        file.volume=total.QuadPart;file.volume_free=free.QuadPart;result.push_back(file);
    }
    return result;
}
}
std::uint64_t page_file_growth(std::uint64_t physical,std::uint64_t current,const PageFile* files,std::size_t count) {
    std::uint64_t maximum=0,disk=0;
    for(std::size_t i=0;i<count;++i) {
        const auto& file=files[i];
        const auto managed=std::min(std::max(physical>UINT64_MAX/3 ? UINT64_MAX : physical*3,std::uint64_t(4)<<30),file.volume/8);
        maximum=add(maximum,file.maximum ? file.maximum : managed);
        disk=add(disk,file.volume_free>disk_reserve ? file.volume_free-disk_reserve : 0);
    }
    return std::min(maximum>current ? maximum-current : 0,disk);
}
std::uint64_t target(Host host,std::uint64_t managed) {
    return std::min(host.physical/3,add(std::min(host.available,host.commit_headroom()),managed)/2);
}
std::array<std::uint64_t,pool_count> partition(std::uint64_t bytes) {
    std::array<std::uint64_t,pool_count> result{};
    for(unsigned i=0;i<pool_count;++i)result[i]=(bytes/64)*weights[i]+(bytes%64)*weights[i]/64;
    return result;
}
struct Account::State {Pool pool;std::atomic_size_t used{0};explicit State(Pool p):pool(p){}};
struct Manager {
    std::mutex mutex;
    std::vector<std::weak_ptr<Account::State>> accounts;
    std::array<std::atomic_uint64_t,pool_count> limits{};
    std::array<std::atomic_size_t,pool_count> owners{};
    std::atomic_uint64_t next{0};
    // Used only until a successful OS sample; never replaces a valid sample.
    Status current{{2ull<<30,512ull<<20,512ull<<20}};
    // The page files' settings and their volumes' free space change slowly: read every ten seconds.
    std::vector<PageFile> files;std::uint64_t next_files=0;
    void sample(std::uint64_t now) {
        MEMORYSTATUSEX sample{sizeof(sample)};
        if(!GlobalMemoryStatusEx(&sample))return;
        if(now>=next_files) {files=page_files();next_files=now+10000;}
        const auto paged=sample.ullTotalPageFile>sample.ullTotalPhys ? sample.ullTotalPageFile-sample.ullTotalPhys : 0;
        current.host=limited({sample.ullTotalPhys,sample.ullAvailPhys,sample.ullAvailPageFile,page_file_growth(sample.ullTotalPhys,paged,files.data(),files.size())},ram_limit,paged);
    }
    Manager() {
        sample(ticks());
        current.budget=target(current.host,0);current.pools=partition(current.budget);
        for(unsigned i=0;i<pool_count;++i)limits[i]=current.pools[i];
    }
    void update(bool force=false) {
        const auto now=ticks();if(!force && now<next.load())return;
        std::unique_lock lock(mutex,std::try_to_lock);if(!lock || (!force && now<next.load()))return;
        sample(now);
        current.managed=0;std::array<std::size_t,pool_count> counts{};
        std::erase_if(accounts,[&](const auto& weak) {
            const auto account=weak.lock();if(!account)return true;
            ++counts[unsigned(account->pool)];current.managed=add(current.managed,account->used.load());return false;
        });
        const auto proposed=target(current.host,current.managed);
        // Shrink immediately; ignore tiny growth fluctuations between OS samples.
        if(proposed<current.budget || proposed-current.budget>=std::max<std::uint64_t>(1,current.budget/32))current.budget=proposed;
        current.pools=partition(current.budget);
        for(unsigned i=0;i<pool_count;++i){limits[i]=current.pools[i];owners[i]=counts[i];}
        next=now+1000;
    }
};
namespace {Manager& manager(){static Manager value;return value;}}
Account::Account(Pool pool):state_(std::make_shared<State>(pool)) {
    auto& m=manager();
    {std::lock_guard lock(m.mutex);m.accounts.push_back(state_);++m.owners[unsigned(pool)];}
    m.update();
}
Account::~Account()=default;
std::size_t Account::limit() const {
    auto& m=manager();m.update();const auto i=unsigned(state_->pool);
    return std::size_t(std::min<std::uint64_t>(SIZE_MAX,m.limits[i].load()/std::max<std::size_t>(1,m.owners[i].load())));
}
void Account::usage(std::size_t bytes){state_->used=bytes;}
void refresh(){manager().update();}
void simulate_ram(std::uint64_t bytes){ram_limit=bytes;manager().update(true);}
void simulate_vram(std::uint64_t bytes){vram_limit=bytes;}
std::uint64_t simulated_ram(){return ram_limit;}
std::uint64_t simulated_vram(){return vram_limit;}
std::uint64_t video_dedicated(std::uint64_t reported){const auto limit=vram_limit.load();return limit ? std::min(reported,limit) : reported;}
std::uint64_t video_budget(std::uint64_t reported){const auto limit=vram_limit.load();return limit ? std::min(reported,limit/100*85) : reported;}
Status status(){auto& m=manager();m.update();std::lock_guard lock(m.mutex);return m.current;}
}
