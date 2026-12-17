#include "system_info.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bit>
#include <cstddef>
#include <cstdio>
#include <thread>

namespace prism {
namespace {
std::string narrow(const std::wstring& text) {
    if(text.empty())return {};
    const int size=WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),nullptr,0,nullptr,nullptr);
    std::string out(std::size_t(size),'\0');WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),out.data(),size,nullptr,nullptr);
    return out;
}
std::wstring registry_text(HKEY root,const wchar_t* key,const wchar_t* value) {
    wchar_t buffer[256]{};DWORD size=sizeof(buffer);
    if(RegGetValueW(root,key,value,RRF_RT_REG_SZ,nullptr,buffer,&size)!=ERROR_SUCCESS)return {};
    std::wstring text(buffer);
    while(!text.empty() && text.back()==L' ')text.pop_back(); // processor names come padded
    while(!text.empty() && text.front()==L' ')text.erase(text.begin());
    return text;
}
DWORD registry_number(HKEY root,const wchar_t* key,const wchar_t* value) {
    DWORD number=0,size=sizeof(number);
    return RegGetValueW(root,key,value,RRF_RT_REG_DWORD,nullptr,&number,&size)==ERROR_SUCCESS ? number : 0;
}
// Windows reports itself to the viewer by version 10 whatever it is (no compatibility manifest entry says otherwise),
// so the build is read from ntdll, which tells the truth.
std::string windows_text() {
    RTL_OSVERSIONINFOW info{sizeof(info)};
    using Get=LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
    if(const auto ntdll=GetModuleHandleW(L"ntdll.dll"))
        if(const auto get=reinterpret_cast<Get>(reinterpret_cast<void*>(GetProcAddress(ntdll,"RtlGetVersion"))))get(&info);
    constexpr auto current=L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    auto edition=narrow(registry_text(HKEY_LOCAL_MACHINE,current,L"EditionID"));
    const auto release=narrow(registry_text(HKEY_LOCAL_MACHINE,current,L"DisplayVersion"));
    const auto revision=registry_number(HKEY_LOCAL_MACHINE,current,L"UBR");
    std::string text=info.dwBuildNumber>=22000 ? "Windows 11" : "Windows 10";
    if(edition=="Professional")edition="Pro";
    if(!edition.empty())text+=" "+edition;
    if(!release.empty())text+=" "+release;
    text+=" (build "+std::to_string(info.dwBuildNumber)+(revision ? "."+std::to_string(revision) : std::string())+")";
    return text;
}
std::string processor_text() {
    auto name=narrow(registry_text(HKEY_LOCAL_MACHINE,L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",L"ProcessorNameString"));
    if(name.empty())name="Unknown processor";
    DWORD bytes=0;GetLogicalProcessorInformationEx(RelationProcessorCore,nullptr,&bytes);
    std::vector<std::byte> buffer(bytes);unsigned cores=0,threads=0;
    if(bytes && GetLogicalProcessorInformationEx(RelationProcessorCore,reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()),&bytes))
        for(DWORD offset=0;offset<bytes;) {
            const auto* entry=reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()+offset);
            ++cores;offset+=entry->Size;
            for(WORD g=0;g<entry->Processor.GroupCount;++g)threads+=unsigned(std::popcount(entry->Processor.GroupMask[g].Mask));
        }
    if(!threads)threads=std::thread::hardware_concurrency();
    if(cores)name+=", "+std::to_string(cores)+" cores";
    if(threads)name+=", "+std::to_string(threads)+" threads";
    return name;
}
std::string gib(unsigned long long bytes) {char text[32];std::snprintf(text,sizeof(text),"%.1f GB",double(bytes)/double(1ull<<30));return text;}
}

std::vector<AboutRow> machine_details(void* window) {
    static const std::string windows=windows_text(),processor=processor_text();
    std::vector<AboutRow> rows{{"System","Windows",windows},{"System","Processor",processor}};
    MEMORYSTATUSEX memory{sizeof(memory)};
    if(GlobalMemoryStatusEx(&memory))rows.push_back({"System","Memory",gib(memory.ullTotalPhys)+" ("+gib(memory.ullAvailPhys)+" free)"});
    MONITORINFOEXW monitor{};monitor.cbSize=sizeof(monitor);
    if(GetMonitorInfoW(MonitorFromWindow(static_cast<HWND>(window),MONITOR_DEFAULTTONEAREST),&monitor)) {
        DEVMODEW mode{};mode.dmSize=sizeof(mode);
        if(EnumDisplaySettingsW(monitor.szDevice,ENUM_CURRENT_SETTINGS,&mode))
            rows.push_back({"System","Display",std::to_string(mode.dmPelsWidth)+" x "+std::to_string(mode.dmPelsHeight)+" at "+std::to_string(mode.dmDisplayFrequency)+" Hz"});
    }
    return rows;
}
}
