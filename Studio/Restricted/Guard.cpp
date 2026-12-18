#include <winsock2.h>
#include "Job.hpp"
#include <sddl.h>
#include <userenv.h>
#include <objbase.h>
#include <string>
#include <vector>
#include <memory>

namespace {
struct error {DWORD code;};
void check(bool value) {
    if (!value) {
        const auto result=GetLastError();
        throw error{result ? result : ERROR_INVALID_DATA};
    }
}
void ensure(bool value,DWORD code=ERROR_INVALID_DATA) {if (!value) throw error{code};}

class handle {
    HANDLE value{};
public:
    handle()=default;
    explicit handle(HANDLE h):value(h) {check(h && h!=INVALID_HANDLE_VALUE);}
    handle(const handle&)=delete;
    handle& operator=(const handle&)=delete;
    ~handle(){if (value && value!=INVALID_HANDLE_VALUE) CloseHandle(value);}
    HANDLE* put() {return &value;}
    HANDLE get() const {return value;}
};
struct view {
    void* data;
    explicit view(const handle& section):data(MapViewOfFile(section.get(),FILE_MAP_WRITE,0,0,0)) {check(data!=nullptr);}
    ~view(){UnmapViewOfFile(data);}
};
struct memory {
    handle section,child;
    view local;
    explicit memory(DWORD bytes,DWORD rights):
        section(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,bytes,nullptr)),local(section)
    {
        check(DuplicateHandle(GetCurrentProcess(),section.get(),GetCurrentProcess(),child.put(),rights,TRUE,0)!=FALSE);
    }
};
struct attributes {
    std::vector<std::uint8_t> buffer;
    PPROC_THREAD_ATTRIBUTE_LIST value{};
    explicit attributes(DWORD count) {
        SIZE_T size=0;
        InitializeProcThreadAttributeList(nullptr,count,0,&size);
        ensure(size>0);
        buffer.resize(size);
        value=reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
        check(InitializeProcThreadAttributeList(value,count,0,&size)!=FALSE);
    }
    template<class T> void add(DWORD_PTR key,T& data) {
        check(UpdateProcThreadAttribute(value,0,key,&data,sizeof data,nullptr,nullptr)!=FALSE);
    }
    ~attributes(){DeleteProcThreadAttributeList(value);}
};
struct profile {
    PSID sid{};
    std::wstring name;
    job::Stats& stats;
    explicit profile(job::Stats& out) : stats(out) {
        GUID key{};
        ensure(SUCCEEDED(CoCreateGuid(&key)));
        wchar_t text[40]{};
        ensure(StringFromGUID2(key,text,40)>0);
        name=L"Cosmic.Job."+std::wstring(text+1,36);
        HRESULT result=CreateAppContainerProfile(name.c_str(),L"Cosmic short-lived worker",
            L"Isolated local conversion",nullptr,0,&sid);
        if (FAILED(result)) throw error{static_cast<DWORD>(result)};
    }
    ~profile() {
        if (sid) FreeSid(sid);
        auto result=DeleteAppContainerProfile(name.c_str());
        if (FAILED(result)) stats.cleanup=static_cast<DWORD>(result);
    }
};

std::wstring sidText(PSID sid) {
    LPWSTR text=nullptr;
    check(ConvertSidToStringSidW(sid,&text)!=FALSE);
    std::wstring value(text);
    LocalFree(text);
    return value;
}
std::wstring currentSid() {
    handle token;
    check(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,token.put())!=FALSE);
    BYTE storage[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{};
    DWORD count=0;
    check(GetTokenInformation(token.get(),TokenUser,storage,sizeof storage,&count)!=FALSE);
    return sidText(reinterpret_cast<const TOKEN_USER*>(storage)->User.Sid);
}
class security {
    PSECURITY_DESCRIPTOR descriptor{};
public:
    SECURITY_ATTRIBUTES value{sizeof(SECURITY_ATTRIBUTES),nullptr,FALSE};
    explicit security(const std::wstring& acl) {
        check(ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(),SDDL_REVISION_1,&descriptor,nullptr)!=FALSE);
        value.lpSecurityDescriptor=descriptor;
    }
    ~security() {LocalFree(descriptor);}
};
struct workspace {
    std::wstring directory,worker,probe,canary;
    job::Stats& stats;
    workspace(const std::wstring& parent,const profile& container,job::Stats& out):
        directory(parent+L"\\"+container.name),worker(directory+L"\\Tool.exe"),
        probe(directory+L"\\Check.exe"),canary(directory+L"\\Private.dat"),stats(out) {
        // Grant this SID read and execute only on its own disposable binaries.
        security acl(L"D:P(A;OICI;FA;;;"+currentSid()+L")(A;OICI;GRGX;;;"+sidText(container.sid)+L")");
        check(CreateDirectoryW(directory.c_str(),&acl.value)!=FALSE);
    }
    void prepare(const wchar_t* trustedProbe,const std::uint8_t* image,DWORD size) const {
        security privateAcl(L"D:P(A;;FA;;;"+currentSid()+L")");
        handle secret(CreateFileW(canary.c_str(),GENERIC_WRITE,FILE_SHARE_READ,&privateAcl.value,
                                  CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        // Copy bytes, inheriting only the staging directory's ACL.
        handle source(CreateFileW(trustedProbe,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
        handle copy(CreateFileW(probe.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        std::vector<BYTE> buffer(65536);
        for (;;) {
            DWORD count{},written{};
            check(ReadFile(source.get(),buffer.data(),static_cast<DWORD>(buffer.size()),&count,nullptr)!=FALSE);
            if (!count) break;
            check(WriteFile(copy.get(),buffer.data(),count,&written,nullptr)!=FALSE);
            ensure(count==written);
        }
        handle file(CreateFileW(worker.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        DWORD done{};
        check(WriteFile(file.get(),image,size,&done,nullptr)!=FALSE);
        ensure(done==size);
    }
    ~workspace(){
        for (auto file:{worker.c_str(),probe.c_str(),canary.c_str()})
            if (!DeleteFileW(file) && GetLastError()!=ERROR_FILE_NOT_FOUND) stats.cleanup=GetLastError();
        if (!RemoveDirectoryW(directory.c_str())) stats.cleanup=GetLastError();
    }
};
struct loopback {
    SOCKET socketHandle=INVALID_SOCKET;
    loopback() {
        WSADATA data{};
        ensure(WSAStartup(MAKEWORD(2,2),&data)==0);
    }
    unsigned short port() {
        socketHandle=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        ensure(socketHandle!=INVALID_SOCKET);
        sockaddr_in address{};
        address.sin_family=AF_INET;
        address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        int size=sizeof address;
        ensure(bind(socketHandle,reinterpret_cast<sockaddr*>(&address),size)!=SOCKET_ERROR);
        ensure(listen(socketHandle,1)!=SOCKET_ERROR);
        ensure(getsockname(socketHandle,reinterpret_cast<sockaddr*>(&address),&size)!=SOCKET_ERROR);
        SOCKET client=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
        ensure(client!=INVALID_SOCKET);
        auto result=connect(client,reinterpret_cast<sockaddr*>(&address),size);
        closesocket(client);
        ensure(result==0);
        auto reply=accept(socketHandle,nullptr,nullptr);
        ensure(reply!=INVALID_SOCKET);
        closesocket(reply);
        return ntohs(address.sin_port);
    }
    bool noConnection() const {
        fd_set read{};
        FD_SET(socketHandle,&read);
        timeval now{};
        return select(0,&read,nullptr,nullptr,&now)==0;
    }
    ~loopback(){if (socketHandle!=INVALID_SOCKET) closesocket(socketHandle);WSACleanup();}
};

void validate(HANDLE process,PSID expected,bool lpac,job::Stats& stats) {
    handle token;
    check(OpenProcessToken(process,TOKEN_QUERY|TOKEN_DUPLICATE,token.put())!=FALSE);
    DWORD actual{};
    const auto query=[&](TOKEN_INFORMATION_CLASS info,void* p,DWORD size) {
        check(GetTokenInformation(token.get(),info,p,size,&actual)!=FALSE);
    };
    query(TokenIsAppContainer,&stats.appContainer,sizeof(DWORD));
    alignas(void*) BYTE storage[512]{};
    query(TokenAppContainerSid,storage,sizeof storage);
    auto sid=reinterpret_cast<PTOKEN_APPCONTAINER_INFORMATION>(storage)->TokenAppContainer;
    ensure(sid && EqualSid(sid,expected)!=FALSE,ERROR_ACCESS_DENIED);
    query(TokenCapabilities,storage,sizeof storage);
    stats.capabilities=reinterpret_cast<PTOKEN_GROUPS>(storage)->GroupCount;
    // Test the effective opt-out. TokenIsLessPrivilegedAppContainer is a
    // kernel query and GetTokenInformation rejects it on some Windows builds.
    handle impersonation;
    check(DuplicateToken(token.get(),SecurityImpersonation,impersonation.put())!=FALSE);
    auto grants=[&](const std::wstring& group) {
        const auto user=currentSid();
        security acl(L"O:"+user+L"G:SYD:P(A;;FR;;;"+user+L")(A;;FR;;;"+group+L")");
        GENERIC_MAPPING map{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};
        alignas(PRIVILEGE_SET) BYTE privileges[1024]{};
        DWORD length=sizeof privileges,rights{};
        BOOL allowed{};
        check(AccessCheck(acl.value.lpSecurityDescriptor,impersonation.get(),FILE_READ_DATA,&map,
            reinterpret_cast<PRIVILEGE_SET*>(privileges),&length,&rights,&allowed)!=FALSE);
        return allowed!=FALSE;
    };
    stats.lessPrivileged=!grants(L"S-1-15-2-1");
    ensure(grants(sidText(expected)) && stats.appContainer && (stats.lessPrivileged!=0)==lpac && !stats.capabilities,ERROR_ACCESS_DENIED);
}

void execute(const workspace& stage,const profile& container,const std::wstring& exe,
    const void* input,DWORD bytes,void* output,DWORD capacity,DWORD deadline,HANDLE cancel,
    job::Result& result,job::Stats& stats,DWORD phase) {
    stats.phase=phase;
    memory read(bytes,FILE_MAP_READ),write(capacity+static_cast<DWORD>(sizeof(job::Result)),FILE_MAP_READ|FILE_MAP_WRITE);
    std::memcpy(read.local.data,input,bytes);
    handle group(CreateJobObjectW(nullptr,nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS|
        JOB_OBJECT_LIMIT_PROCESS_MEMORY|JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    limits.BasicLimitInformation.ActiveProcessLimit=1;
    limits.ProcessMemoryLimit=256u*1024u*1024u;
    check(SetInformationJobObject(group.get(),JobObjectExtendedLimitInformation,&limits,sizeof limits)!=FALSE);

    STARTUPINFOEXW launch{};
    launch.StartupInfo.cb=sizeof launch;
    const bool lpac=phase!=40;
    ensure(lpac || exe==stage.probe,ERROR_ACCESS_DENIED);
    attributes list(lpac ? 5 : 4);
    launch.lpAttributeList=list.value;
    SECURITY_CAPABILITIES caps{container.sid,nullptr,0,0};
    HANDLE handles[]={read.child.get(),write.child.get()};
    DWORD app=PROCESS_CREATION_ALL_APPLICATION_PACKAGES_OPT_OUT;
    DWORD child=PROCESS_CREATION_CHILD_PROCESS_RESTRICTED;
    DWORD64 mitigate=PROCESS_CREATION_MITIGATION_POLICY_WIN32K_SYSTEM_CALL_DISABLE_ALWAYS_ON;
    list.add(PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,caps);
    if (lpac) list.add(PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY,app);
    list.add(PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY,child);
    list.add(PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles);
    list.add(PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY,mitigate);
    auto argument=[](HANDLE h){return std::to_wstring(reinterpret_cast<std::uintptr_t>(h));};
    auto command=L"\""+exe+L"\" "+argument(handles[0])+L" "+argument(handles[1])+L" "+
        std::to_wstring(bytes)+L" "+std::to_wstring(capacity);
    wchar_t system[MAX_PATH]{};
    const auto length=GetWindowsDirectoryW(system,MAX_PATH);
    ensure(length>0 && length<MAX_PATH);
    PWSTR root{};
    const auto location=GetAppContainerFolderPath(sidText(container.sid).c_str(),&root);
    if (FAILED(location)) throw error{static_cast<DWORD>(location)};
    std::wstring profileFolder(root);
    CoTaskMemFree(root);
    std::wstring environment;
    for (const auto& entry:{L"LOCALAPPDATA="+profileFolder+L"\\AC",L"SystemRoot="+std::wstring(system),
                           L"TEMP="+profileFolder+L"\\AC\\Temp",L"TMP="+profileFolder+L"\\AC\\Temp"}) {
        environment.append(entry);
        environment.push_back(0);
    }
    PROCESS_INFORMATION process{};
    stats.phase=phase+1;
    // The child starts suspended. It cannot execute even its loader until
    // both the job assignment and identity checks have succeeded.
    check(CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,TRUE,
        CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT|CREATE_SUSPENDED|EXTENDED_STARTUPINFO_PRESENT,
        environment.data(),stage.directory.c_str(),&launch.StartupInfo,&process)!=FALSE);
    handle main(process.hProcess),thread(process.hThread);
    try {
        stats.phase=phase+2;
        check(AssignProcessToJobObject(group.get(),main.get())!=FALSE);
        stats.phase=phase+3;
        validate(main.get(),container.sid,lpac,stats);
        stats.phase=phase+4;
        check(ResumeThread(thread.get())!=static_cast<DWORD>(-1));
        HANDLE wait[]={main.get(),cancel};
        auto status=WaitForMultipleObjects(cancel ? 2 : 1,wait,FALSE,deadline);
        if (status==WAIT_TIMEOUT) throw error{ERROR_TIMEOUT};
        if (status==WAIT_OBJECT_0+1) throw error{ERROR_CANCELLED};
        check(status==WAIT_OBJECT_0);
        stats.phase=phase+5;
        check(GetExitCodeProcess(main.get(),&stats.exitCode)!=FALSE);
        ensure(stats.exitCode==0,ERROR_PROCESS_ABORTED);
    } catch (...) {
        TerminateProcess(main.get(),ERROR_CANCELLED);
        WaitForSingleObject(main.get(),5000);
        throw;
    }
    result=*static_cast<const job::Result*>(write.local.data);
    ensure(result.magic==job::version && result.status==0 && result.bytes<=capacity,ERROR_BAD_FORMAT);
    std::memcpy(output,static_cast<std::uint8_t*>(write.local.data)+sizeof(result),result.bytes);
}

void run(const wchar_t* parent,const wchar_t* trustedProbe,const std::uint8_t* exe,DWORD exeBytes,
    const std::uint8_t* input,DWORD bytes,std::uint8_t* output,DWORD capacity,
    DWORD deadline,HANDLE cancel,bool fullWait,job::Result& result,job::Stats& stats) {
    ensure(parent && trustedProbe && exe && exeBytes && exeBytes<=job::limit && input && bytes && bytes<=job::limit &&
        output && capacity && capacity<=job::limit && deadline>=1 && deadline<=30000);
    stats.phase=1;
    profile container(stats);
    stats.phase=2;
    workspace stage(parent,container,stats);
    stage.prepare(trustedProbe,exe,exeBytes);
    stats.phase=3;
    loopback server;
    job::Probe probe{};
    probe.port=server.port();
    probe.fullWait=fullWait;
    ensure(wcscpy_s(probe.canary,stage.canary.c_str())==0);
    job::Result verification{};
    auto timeout=fullWait ? 30000u : 5000u;
    execute(stage,container,stage.probe,&probe,sizeof probe,&stats.probe,sizeof stats.probe,timeout,cancel,verification,stats,10);
    stats.phase=16;
    stats.strictNetwork=stats.probe.networkError;
    // With no registryRead capability, LPAC can prevent WSAStartup itself.
    // Prove the same SID's firewall boundary with the trusted probe in a
    // normal, still zero-capability AppContainer. Tool.exe always uses LPAC.
    if (stats.strictNetwork==100000+WSASYSCALLFAILURE) {
        ensure(verification.bytes==sizeof(job::Boundary) && stats.probe.readError==ERROR_ACCESS_DENIED &&
            stats.probe.writeError==ERROR_ACCESS_DENIED,ERROR_ACCESS_DENIED);
        execute(stage,container,stage.probe,&probe,sizeof probe,&stats.probe,sizeof stats.probe,timeout,cancel,verification,stats,40);
        stats.phase=46;
    }
    const auto net=stats.probe.networkError;
    ensure(verification.bytes==sizeof(job::Boundary) && stats.probe.readError==ERROR_ACCESS_DENIED &&
        stats.probe.writeError==ERROR_ACCESS_DENIED && server.noConnection() &&
        (net==WSAEACCES || net==WSAETIMEDOUT || (!fullWait && net==WAIT_TIMEOUT)),ERROR_ACCESS_DENIED);
    execute(stage,container,stage.worker,input,bytes,output,capacity,deadline,cancel,result,stats,20);
    stats.phase=30;
}
}

extern "C" __declspec(dllexport) int cosmic_restricted_v1(const wchar_t* parent,const wchar_t* trustedProbe,
    const std::uint8_t* exe,DWORD exeBytes,const std::uint8_t* input,DWORD bytes,std::uint8_t* output,DWORD capacity,
    DWORD deadline,HANDLE cancel,DWORD fullWait,job::Result* result,job::Stats* stats) noexcept {
    if (!stats || !result) return 0;
    *stats={};
    *result={};
    try {
        run(parent,trustedProbe,exe,exeBytes,input,bytes,output,capacity,deadline,cancel,fullWait!=0,*result,*stats);
        return stats->cleanup ? 0 : 1;
    } catch (error issue) {stats->error=issue.code;}
      catch (...) {stats->error=ERROR_NOT_ENOUGH_MEMORY;}
    return 0;
}
