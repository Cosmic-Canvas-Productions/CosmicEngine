#include <winsock2.h>
#include "Job.hpp"

int wmain(int argc,wchar_t** argv) {
    return job::invoke(argc,argv,[](auto input,auto output,job::Result& result)->DWORD {
        if (input.size()!=sizeof(job::Probe) || output.size()!=sizeof(job::Boundary)) return 1;
        job::Probe probe{};
        std::memcpy(&probe,input.data(),sizeof probe);
        auto denied=[&](DWORD access)->DWORD {
            HANDLE file=CreateFileW(probe.canary,access,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                    nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            if (file==INVALID_HANDLE_VALUE) return GetLastError();
            CloseHandle(file);
            return 0;
        };
        job::Boundary boundary{};
        boundary.readError=denied(GENERIC_READ);
        boundary.writeError=denied(GENERIC_WRITE);
        WSADATA data{};
        int error=WSAStartup(MAKEWORD(2,2),&data);
        if (error) error+=100000;
        else {
            SOCKET channel=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
            if (channel==INVALID_SOCKET) error=WSAGetLastError()+200000;
            else {
                sockaddr_in target{};
                target.sin_family=AF_INET;
                target.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
                target.sin_port=htons(probe.port);
                u_long asynchronous=1;
                if (!probe.fullWait && ioctlsocket(channel,FIONBIO,&asynchronous)!=0) error=300000+WSAGetLastError();
                else if (connect(channel,reinterpret_cast<sockaddr*>(&target),sizeof target)==SOCKET_ERROR) {
                    error=WSAGetLastError();
                    if (error==WSAEWOULDBLOCK) {
                        fd_set writes{},exceptions{};
                        FD_SET(channel,&writes);
                        FD_SET(channel,&exceptions);
                        timeval bound{0,250000};
                        auto active=select(0,nullptr,&writes,&exceptions,&bound);
                        if (!active) error=WAIT_TIMEOUT;
                        else if (active<0) error=400000+WSAGetLastError();
                        else {
                            int len=sizeof error;
                            if (getsockopt(channel,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&error),&len)!=0)
                                error=500000+WSAGetLastError();
                        }
                    }
                }
                closesocket(channel);
            }
            WSACleanup();
        }
        boundary.networkError=static_cast<DWORD>(error);
        std::memcpy(output.data(),&boundary,sizeof boundary);
        result.bytes=sizeof boundary;
        return 0;
    });
}
