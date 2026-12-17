#include "crash_report.h"
#include "runtime_paths.h"
#include "user_prefs.h"
#include "version.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>
#include <io.h>
#include <atomic>
#include <algorithm>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <functional>
#include <vector>

namespace prism::crash {
namespace {
// Everything the handler needs is made at install: a crash can come with the heap broken or the stack nearly spent,
// so it allocates nothing and keeps its text in static storage.
wchar_t directory[MAX_PATH];
using WriteDump=BOOL(WINAPI*)(HANDLE,DWORD,HANDLE,MINIDUMP_TYPE,PMINIDUMP_EXCEPTION_INFORMATION,PMINIDUMP_USER_STREAM_INFORMATION,PMINIDUMP_CALLBACK_INFORMATION);
WriteDump write_dump=nullptr;
std::atomic<bool> reporting{false};
char report[16384];std::size_t used=0;
constexpr DWORD terminate_code=0xE0505201; // raised for std::terminate, abort, a pure call or an invalid C runtime argument
constexpr DWORD heap_corruption=0xC0000374;
const char* raised_by="";

void add(const char* format,...) {
    if(used>=sizeof(report))return;
    va_list arguments;va_start(arguments,format);
    const int written=std::vsnprintf(report+used,sizeof(report)-used,format,arguments);
    va_end(arguments);
    if(written>0)used=std::min(sizeof(report)-1,used+std::size_t(written));
}
DWORD64 module_of(DWORD64 address,char* name,std::size_t size) {
    HMODULE module=nullptr;name[0]=0;
    if(!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCSTR>(address),&module))return 0;
    char path[MAX_PATH]{};GetModuleFileNameA(module,path,MAX_PATH);const char* base=std::strrchr(path,'\\');
    strncpy_s(name,size,base ? base+1 : path,_TRUNCATE);return DWORD64(module);
}
// The return address a frame with no unwind data left on the stack, unless that stack cannot be read.
bool read_return(CONTEXT& context) {
    __try {context.Rip=*reinterpret_cast<DWORD64*>(context.Rsp);context.Rsp+=8;return true;}
    __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
bool unwind(CONTEXT& context) {
    __try {
        DWORD64 image=0;const auto function=RtlLookupFunctionEntry(context.Rip,&image,nullptr);
        if(!function)return read_return(context);
        void* handler_data=nullptr;DWORD64 establisher=0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER,image,context.Rip,function,&context,&handler_data,&establisher,nullptr);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
struct DumpJob {EXCEPTION_POINTERS* info;DWORD thread;const wchar_t* path;};
// On its own thread, so that a crash from a spent stack still gets one, and the crashing thread is in it as it was.
DWORD WINAPI dump_thread(void* argument) {
    const auto& job=*static_cast<DumpJob*>(argument);
    const HANDLE file=CreateFileW(job.path,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return 1;
    MINIDUMP_EXCEPTION_INFORMATION exception{job.thread,job.info,FALSE};
    const auto type=MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory|MiniDumpWithThreadInfo|MiniDumpWithUnloadedModules|MiniDumpWithDataSegs);
    const BOOL written=write_dump(GetCurrentProcess(),GetCurrentProcessId(),file,type,&exception,nullptr,nullptr);
    CloseHandle(file);
    return written ? 0 : 1;
}
const char* exception_name(DWORD code) {
    switch(code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_BREAKPOINT: return "breakpoint";
    case 0xC0000409: return "stack buffer overrun or fast fail";
    case heap_corruption: return "heap corruption";
    case 0xE06D7363: return "C++ exception not caught";
    case terminate_code: return raised_by;
    default: return "exception";
    }
}
void write_report(EXCEPTION_POINTERS* info,DWORD crashed) {
    SYSTEMTIME now{};GetSystemTime(&now);
    wchar_t stem[MAX_PATH];
    swprintf_s(stem,L"%s\\crash-%04u%02u%02u-%02u%02u%02u-%lu",directory,now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,GetCurrentProcessId());
    const auto& record=*info->ExceptionRecord;
    add("Prism %s (%s, built %s)\n",version_text(),build_commit(),build_date());
    add("Crashed %04u-%02u-%02u %02u:%02u:%02uZ, process %lu, thread %lu\n",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,
        GetCurrentProcessId(),crashed);
    add("Exception %08lx: %s",record.ExceptionCode,exception_name(record.ExceptionCode));
    if(record.ExceptionCode==EXCEPTION_ACCESS_VIOLATION && record.NumberParameters>=2)
        add(" %s %llx",record.ExceptionInformation[0]==1 ? "writing" : record.ExceptionInformation[0]==8 ? "executing" : "reading",
            (unsigned long long)record.ExceptionInformation[1]);
    add("\nStack (module+offset; tools/crash_report.py names them from that build's prism.map):\n");
    char name[MAX_PATH];CONTEXT context=*info->ContextRecord;
    for(unsigned frame=0;frame<48 && context.Rip;++frame) {
        const auto base=module_of(context.Rip,name,sizeof(name));
        add("  #%02u %s+0x%llx\n",frame,base ? name : "?",(unsigned long long)(context.Rip-base));
        if(!unwind(context))break;
    }
    wchar_t path[MAX_PATH];
    swprintf_s(path,L"%s.txt",stem);
    if(const HANDLE file=CreateFileW(path,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);file!=INVALID_HANDLE_VALUE) {
        DWORD written=0;WriteFile(file,report,DWORD(used),&written,nullptr);CloseHandle(file);
    }
    // Also to the output (prism.log, a pipe or a file): by its handle, past what stdout has added, since the stream's
    // lock may be held by a thread that will not let go.
    if(const auto out=reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stderr)));out!=INVALID_HANDLE_VALUE && out) {
        DWORD written=0;if(GetFileType(out)==FILE_TYPE_DISK)SetFilePointer(out,0,nullptr,FILE_END);WriteFile(out,report,DWORD(used),&written,nullptr);
    }
    if(write_dump) {
        swprintf_s(path,L"%s.dmp",stem);
        DumpJob job{info,crashed,path};
        if(const HANDLE thread=CreateThread(nullptr,0,dump_thread,&job,0,nullptr)) {WaitForSingleObject(thread,30000);CloseHandle(thread);}
    }
}
struct ReportJob {EXCEPTION_POINTERS* info;DWORD thread;};
DWORD WINAPI report_thread(void* argument) {const auto& job=*static_cast<ReportJob*>(argument);write_report(job.info,job.thread);return 0;}
LONG WINAPI handle(EXCEPTION_POINTERS* info) {
    if(reporting.exchange(true))return EXCEPTION_CONTINUE_SEARCH; // one report: a second crash while writing it goes to Windows
    // Only the main thread has stack set aside for after an overflow: on another, what is left may not hold the report.
    if(info->ExceptionRecord->ExceptionCode==EXCEPTION_STACK_OVERFLOW) {
        ReportJob job{info,GetCurrentThreadId()};
        if(const HANDLE thread=CreateThread(nullptr,0,report_thread,&job,0,nullptr)) {WaitForSingleObject(thread,60000);CloseHandle(thread);return EXCEPTION_CONTINUE_SEARCH;}
    }
    write_report(info,GetCurrentThreadId());
    return EXCEPTION_CONTINUE_SEARCH;
}
[[noreturn]] void raise_fatal(const char* why) {
    raised_by=why;
    RaiseException(terminate_code,EXCEPTION_NONCONTINUABLE,0,nullptr);
    std::abort();
}
}

std::filesystem::path crash_directory() {return log_directory()/L"crashes";}

void install() {
    std::error_code ignored;const auto folder=crash_directory();std::filesystem::create_directories(folder,ignored);
    // The ten newest reports are kept, each a .txt and a .dmp.
    try {
        std::vector<std::wstring> stems;
        for(const auto& entry:std::filesystem::directory_iterator(folder,ignored))
            if(const auto name=entry.path().stem().wstring();name.starts_with(L"crash-") && entry.path().extension()==L".txt")stems.push_back(name);
        std::sort(stems.begin(),stems.end(),std::greater<>());
        for(std::size_t i=10;i<stems.size();++i)
            for(const wchar_t* extension:{L".txt",L".dmp"})std::filesystem::remove(folder/(stems[i]+extension),ignored);
    } catch(const std::exception&) {}
    wcsncpy_s(directory,folder.c_str(),_TRUNCATE);
    if(const HMODULE dbghelp=LoadLibraryExW(L"dbghelp.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32))
        write_dump=reinterpret_cast<WriteDump>(reinterpret_cast<void*>(GetProcAddress(dbghelp,"MiniDumpWriteDump")));
    SetUnhandledExceptionFilter(handle);
    std::set_terminate([] {raise_fatal("std::terminate (an exception left a noexcept function or a thread)");});
    _set_purecall_handler([] {raise_fatal("pure virtual function call");});
    // While a report is written, a refused argument only fails that call.
    _set_invalid_parameter_handler([](const wchar_t*,const wchar_t*,const wchar_t*,unsigned,uintptr_t) {if(!reporting)raise_fatal("invalid argument to the C runtime");});
    // The C runtime keeps a terminate handler per thread, and every other thread's is abort, which ends the process with no
    // exception for the filter to see (and nothing at all where Windows Error Reporting is off). Its SIGABRT is process-wide.
    std::signal(SIGABRT,[](int) {raise_fatal("abort (std::terminate off the main thread: an exception left a thread or a noexcept function)");});
    // Heap corruption ends the process from inside the heap without reaching the filter; it is seen here first.
    AddVectoredExceptionHandler(1,[](EXCEPTION_POINTERS* info)->LONG {
        if(info->ExceptionRecord->ExceptionCode==heap_corruption)handle(info);
        return EXCEPTION_CONTINUE_SEARCH;
    });
    // Room on the stack for the handler to run in after a stack overflow, on the thread most likely to have one.
    ULONG reserve=64*1024;SetThreadStackGuarantee(&reserve);
}

std::optional<std::filesystem::path> take_unseen() {
    std::error_code error;std::filesystem::path newest;
    for(const auto& entry:std::filesystem::directory_iterator(crash_directory(),error)) {
        const auto name=entry.path().filename().wstring();
        if(name.starts_with(L"crash-") && entry.path().extension()==L".txt" && (newest.empty() || name>newest.filename().wstring()))newest=entry.path();
    }
    if(newest.empty())return std::nullopt;
    const auto name=newest.filename().string();
    if(name<=UserPrefs::Get<std::string>("crash.last_seen",""))return std::nullopt;
    UserPrefs::Save("crash.last_seen",name);
    return newest;
}
}
