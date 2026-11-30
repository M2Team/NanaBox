// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <winsock2.h>
#include "GuestFilesystemRpcServer.h"
#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#pragma comment(lib,"ws2_32.lib")
#pragma comment(lib,"advapi32.lib")
#pragma comment(lib,"rpcrt4.lib")
#pragma comment(lib,"ole32.lib")

namespace
{
    using namespace NanaBox::GuestFilesystemRpc;
    using NanaBox::SocketTransfer::Socket;
    constexpr unsigned long RuntimeGeneration=0x4567;
    GUID RuntimeId{0x7D2B93A1,0x3309,0x48A5,{0xA9,0x32,0x10,0xFE,0x43,0x80,0x5A,0x21}};
    GUID LeaseId{0x7D2B93A2,0x3309,0x48A5,{0xA9,0x32,0x10,0xFE,0x43,0x80,0x5A,0x22}};
    int Checks=0,Failures=0;

    void Check(bool Value,char const* Name)
    {
        ++Checks;
        if(Value)return;
        ++Failures;std::cerr<<"FAIL: "<<Name<<'\n';
    }
    struct Handle
    {
        HANDLE Value=nullptr;
        ~Handle(){if(Value)CloseHandle(Value);}
        Handle()=default;Handle(Handle const&)=delete;Handle& operator=(Handle const&)=delete;
    };
    struct Process
    {
        PROCESS_INFORMATION Value{};
        ~Process(){if(Value.hProcess){if(WaitForSingleObject(Value.hProcess,0)==WAIT_TIMEOUT){TerminateProcess(Value.hProcess,0xE0000101);WaitForSingleObject(Value.hProcess,5000);}CloseHandle(Value.hProcess);}if(Value.hThread)CloseHandle(Value.hThread);}
        Process()=default;Process(Process const&)=delete;Process& operator=(Process const&)=delete;
        Process(Process&& Other)noexcept:Value(std::exchange(Other.Value,PROCESS_INFORMATION{})){}
    };
    struct TcpPair{Socket Peer;Socket Source;};

    std::vector<BYTE> ProcessSid()
    {
        Handle Token;
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&Token.Value))throw std::runtime_error("source token unavailable");
        DWORD Bytes=0;GetTokenInformation(Token.Value,TokenUser,nullptr,0,&Bytes);
        if(GetLastError()!=ERROR_INSUFFICIENT_BUFFER||Bytes<sizeof(TOKEN_USER)||Bytes>65536)throw std::runtime_error("source identity query failed");
        std::vector<BYTE> Data(Bytes);
        if(!GetTokenInformation(Token.Value,TokenUser,Data.data(),Bytes,&Bytes))throw std::runtime_error("source identity read failed");
        auto Sid=reinterpret_cast<TOKEN_USER*>(Data.data())->User.Sid;
        std::vector<BYTE> Result(GetLengthSid(Sid));
        if(!CopySid(static_cast<DWORD>(Result.size()),Result.data(),Sid))throw std::runtime_error("source identity copy failed");
        return Result;
    }
    bool HasNoRestrictedSids(HANDLE Token)
    {
        DWORD Bytes=0;GetTokenInformation(Token,TokenRestrictedSids,nullptr,0,&Bytes);
        if(GetLastError()!=ERROR_INSUFFICIENT_BUFFER||Bytes<sizeof(DWORD)||Bytes>65536)return false;
        std::vector<BYTE> Data(Bytes);
        return GetTokenInformation(Token,TokenRestrictedSids,Data.data(),Bytes,&Bytes)&&
            reinterpret_cast<TOKEN_GROUPS const*>(Data.data())->GroupCount==0;
    }
    HANDLE SelectSourceToken(HANDLE Current,Handle& Owned)
    {
        TOKEN_TYPE Type{};TOKEN_ELEVATION Elevation{};DWORD Bytes=0;
        if(!GetTokenInformation(Current,TokenType,&Type,sizeof(Type),&Bytes)||Type!=TokenPrimary||
            !GetTokenInformation(Current,TokenElevation,&Elevation,sizeof(Elevation),&Bytes))return nullptr;
        if(!Elevation.TokenIsElevated)return HasNoRestrictedSids(Current)?Current:nullptr;
        BYTE Admin[SECURITY_MAX_SID_SIZE]{};DWORD AdminBytes=sizeof(Admin);
        if(!CreateWellKnownSid(WinBuiltinAdministratorsSid,nullptr,Admin,&AdminBytes))return nullptr;
        SID_AND_ATTRIBUTES DisableAdministrators{Admin,0};HANDLE Candidate=nullptr;
        if(!CreateRestrictedToken(Current,LUA_TOKEN,1,&DisableAdministrators,0,nullptr,0,nullptr,&Candidate))return nullptr;
        TOKEN_ELEVATION CandidateElevation{};TOKEN_TYPE CandidateType{};
        bool Valid=GetTokenInformation(Candidate,TokenElevation,&CandidateElevation,sizeof(CandidateElevation),&Bytes)&&!CandidateElevation.TokenIsElevated&&
            GetTokenInformation(Candidate,TokenType,&CandidateType,sizeof(CandidateType),&Bytes)&&CandidateType==TokenPrimary&&
            HasNoRestrictedSids(Candidate);
        if(!Valid){CloseHandle(Candidate);return nullptr;}
        Owned.Value=Candidate;return Candidate;
    }
    std::wstring Endpoint()
    {
        UUID Value{};if(UuidCreate(&Value)!=RPC_S_OK)throw std::runtime_error("endpoint name generation failed");
        wchar_t Text[40]{};if(!StringFromGUID2(Value,Text,static_cast<int>(std::size(Text))))throw std::runtime_error("endpoint name formatting failed");
        std::wstring Result=L"NbgfsServer.";
        for(auto Ch:std::wstring_view(Text))if(Ch!=L'{'&&Ch!=L'}'&&Ch!=L'-'&&Ch!=L'\0')Result+=Ch;
        return Result;
    }
    std::wstring ExePath()
    {
        std::vector<wchar_t> Buffer(32768);auto Count=GetModuleFileNameW(nullptr,Buffer.data(),static_cast<DWORD>(Buffer.size()));
        if(!Count||Count>=Buffer.size())throw std::runtime_error("test executable query failed");
        return {Buffer.data(),Count};
    }
    std::wstring Quote(std::wstring const& Text){return L"\""+Text+L"\"";}
    Process Spawn(std::wstring const& Args,bool Suspended)
    {
        Process Result;auto Path=ExePath();auto Command=Quote(Path)+L" "+Args;
        STARTUPINFOW Startup{};Startup.cb=sizeof(Startup);
        if(!CreateProcessW(Path.c_str(),Command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|(Suspended?CREATE_SUSPENDED:0),nullptr,nullptr,&Startup,&Result.Value))
            throw std::runtime_error("owned RPC test client process creation failed");
        return Result;
    }
    TcpPair ConnectedPair()
    {
        Socket Listener(WSASocketW(AF_INET,SOCK_STREAM,IPPROTO_TCP,nullptr,0,WSA_FLAG_OVERLAPPED));
        if(Listener.Get()==INVALID_SOCKET)throw std::runtime_error("loopback listener creation failed");
        sockaddr_in Address{};Address.sin_family=AF_INET;Address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);Address.sin_port=0;
        if(bind(Listener.Get(),reinterpret_cast<sockaddr*>(&Address),sizeof(Address))==SOCKET_ERROR||listen(Listener.Get(),1)==SOCKET_ERROR)
            throw std::runtime_error("loopback listener setup failed");
        int Length=sizeof(Address);if(getsockname(Listener.Get(),reinterpret_cast<sockaddr*>(&Address),&Length)==SOCKET_ERROR)throw std::runtime_error("loopback address query failed");
        Socket Peer(WSASocketW(AF_INET,SOCK_STREAM,IPPROTO_TCP,nullptr,0,WSA_FLAG_OVERLAPPED));
        if(Peer.Get()==INVALID_SOCKET||connect(Peer.Get(),reinterpret_cast<sockaddr*>(&Address),sizeof(Address))==SOCKET_ERROR)
            throw std::runtime_error("loopback connect failed");
        Socket Source(accept(Listener.Get(),nullptr,nullptr));if(Source.Get()==INVALID_SOCKET)throw std::runtime_error("loopback accept failed");
        return {std::move(Peer),std::move(Source)};
    }
    bool SendAll(SOCKET SocketValue,char const* Data,int Length)
    {
        int Done=0;while(Done<Length){auto Count=send(SocketValue,Data+Done,Length-Done,0);if(Count<=0)return false;Done+=Count;}return true;
    }
    bool ReceiveAll(SOCKET SocketValue,char* Data,int Length)
    {
        int Done=0;while(Done<Length){auto Count=recv(SocketValue,Data+Done,Length-Done,0);if(Count<=0)return false;Done+=Count;}return true;
    }

    class FakeManager final:public Manager
    {
        std::vector<BYTE> User;
    public:
        enum class QueryFault{None,Throw,InvalidReady,InvalidAlias};
        enum class TicketFault{None,BadSize,ZeroLease};
        std::atomic<QueryFault> QueryMode{QueryFault::None};
        std::atomic<TicketFault> TicketMode{TicketFault::None};
        std::atomic<DWORD> ExpectedPid{0},LastQueryPid{0},LastAcquirePid{0},LastReleasePid{0};
        std::atomic<unsigned> QueryCalls{0},AcquireCalls{0},ReleaseCalls{0},AbandonCalls{0};
        std::atomic<SOCKET> Source{INVALID_SOCKET};
        explicit FakeManager(std::vector<BYTE> Sid):User(std::move(Sid)){}
        NBGFS_STATUS Query(Caller const& Identity)override
        {
            ++QueryCalls;LastQueryPid=Identity.ProcessId();
            if(!Identity.IsUser(User.data())||(ExpectedPid.load()&&Identity.ProcessId()!=ExpectedPid.load()))
                throw Error("Mock caller identity mismatch",RPC_S_ACCESS_DENIED);
            auto Fault=QueryMode.load();if(Fault==QueryFault::Throw)throw Error("Mock query exception",ERROR_BUSY);
            NBGFS_STATUS Status{};Status.Instance.RuntimeId=RuntimeId;Status.Instance.Generation=RuntimeGeneration;
            Status.Instance.OwnerProcessId=GetCurrentProcessId();Status.Instance.OwnerCreationTime=42;
            Status.ApprovalRevision=19;Status.Ready=1;Status.ReadOnly=1;wcscpy_s(Status.Alias,L"rpc-test");
            if(Fault==QueryFault::InvalidReady)Status.Ready=2;
            if(Fault==QueryFault::InvalidAlias)std::fill(std::begin(Status.Alias),std::end(Status.Alias),L'x');
            return Status;
        }
        NBGFS_SOCKET_TICKET Acquire(Caller const& Identity,NBGFS_EXPECTED_INSTANCE const& Expected)override
        {
            ++AcquireCalls;LastAcquirePid=Identity.ProcessId();
            if(!Identity.IsUser(User.data())||(ExpectedPid.load()&&Identity.ProcessId()!=ExpectedPid.load())||
                !IsEqualGUID(Expected.RuntimeId,RuntimeId)||Expected.Generation!=RuntimeGeneration)
                throw Error("Mock acquire identity mismatch",RPC_S_ACCESS_DENIED);
            NBGFS_SOCKET_TICKET Ticket{};auto Fault=TicketMode.load();
            Ticket.LeaseId=LeaseId;Ticket.Size=static_cast<unsigned long>(NanaBox::SocketTransfer::TicketSize);
            if(Fault==TicketFault::ZeroLease)Ticket.LeaseId=GUID{};
            else if(Fault==TicketFault::BadSize)--Ticket.Size;
            else
            {
                auto SourceSocket=Source.load();if(SourceSocket==INVALID_SOCKET)throw Error("No test loopback source",RPC_S_CALL_FAILED);
                auto Info=NanaBox::SocketTransfer::ExportConnected(SourceSocket,Identity.ProcessHandle());
                std::memcpy(Ticket.ProtocolInfo,Info.data(),Info.size());
            }
            return Ticket;
        }
        void Release(Caller const& Identity,GUID const& Lease)override
        {
            ++ReleaseCalls;LastReleasePid=Identity.ProcessId();
            if(!Identity.IsUser(User.data())||!IsEqualGUID(Lease,LeaseId))throw Error("Mock release identity mismatch",RPC_S_ACCESS_DENIED);
            auto SocketValue=Source.load();if(SocketValue!=INVALID_SOCKET)(void)shutdown(SocketValue,SD_BOTH);
        }
        void Abandon(GUID const& Lease)noexcept override
        {if(IsEqualGUID(Lease,LeaseId))++AbandonCalls;auto SocketValue=Source.load();if(SocketValue!=INVALID_SOCKET)(void)shutdown(SocketValue,SD_BOTH);}
    };

    unsigned long ClientError(Client const& Rpc,NBGFS_EXPECTED_INSTANCE const* Instance=nullptr)
    {
        try{if(Instance)(void)Rpc.Acquire(*Instance);else (void)Rpc.Query();}
        catch(Error const& Failure){return Failure.Code;}
        catch(...){return ULONG_MAX;}
        return 0;
    }
    NBGFS_EXPECTED_INSTANCE Expected()
    {NBGFS_EXPECTED_INSTANCE Value{};Value.RuntimeId=RuntimeId;Value.Generation=RuntimeGeneration;Value.OwnerProcessId=1;Value.OwnerCreationTime=1;return Value;}

    int ClientChild(std::wstring const& EndpointName)
    {
        WSADATA Data{};if(WSAStartup(MAKEWORD(2,2),&Data)!=0)return 41;
        try
        {
            auto Sid=ProcessSid();Client Rpc(EndpointName,Sid.data(),5000);
            auto Status=Rpc.Query();if(Status.Ready!=1||Status.ReadOnly!=1||Status.Instance.Generation!=RuntimeGeneration)return 42;
            auto Wire=Rpc.Acquire(Status.Instance);
            NanaBox::SocketTransfer::Ticket Native{};std::memcpy(Native.data(),Wire.ProtocolInfo,Native.size());
            auto Connected=NanaBox::SocketTransfer::ImportConnected(Native,AF_INET,IPPROTO_TCP);
            DWORD Timeout=5000;setsockopt(Connected.Get(),SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&Timeout),sizeof(Timeout));
            char Incoming[sizeof("rpc-server-parent")]{};
            if(!ReceiveAll(Connected.Get(),Incoming,sizeof(Incoming))||std::memcmp(Incoming,"rpc-server-parent",sizeof(Incoming)))return 43;
            char const Reply[]="rpc-server-child";if(!SendAll(Connected.Get(),Reply,sizeof(Reply)))return 44;
            Rpc.Release(Wire.LeaseId);char Byte{};auto Count=recv(Connected.Get(),&Byte,1,0);auto ErrorCode=Count==SOCKET_ERROR?WSAGetLastError():0;
            WSACleanup();
            return (Count==0||(Count==SOCKET_ERROR&&ErrorCode!=WSAETIMEDOUT))?0:45;
        }
        catch(...){WSACleanup();return 46;}
    }

    void TestServer(std::shared_ptr<FakeManager> const& Manager,DecoderToken const& Decoder,PSID ServerSid)
    {
        auto EndpointName=Endpoint();
        bool NullManagerRejected=false;
        try{Server Invalid(EndpointName,Decoder,nullptr);}catch(Error const& Failure){NullManagerRejected=Failure.Code==RPC_S_INVALID_ARG;}
        Check(NullManagerRejected,"null manager is rejected before server registration");
        bool InvalidEndpointRejected=false;
        try{Server Invalid(L"bad/endpoint",Decoder,Manager);}catch(Error const& Failure){InvalidEndpointRejected=Failure.Code==RPC_S_INVALID_ARG;}
        Check(InvalidEndpointRejected,"invalid endpoint name is rejected before reservation");

        {
            Server ActiveServer(EndpointName,Decoder,Manager);
            Client Rpc(EndpointName,ServerSid,3000);
            auto Status=Rpc.Query();
            Check(Status.Ready==1&&Status.ReadOnly==1&&Status.Instance.Generation==RuntimeGeneration&&std::wstring(Status.Alias)==L"rpc-test",
                "real server performs authenticated NDR Query through fake manager");
            Check(Manager->LastQueryPid==GetCurrentProcessId(),"server manager receives actual Query caller identity");

            bool DuplicateRejected=false;
            try{Server Duplicate(Endpoint(),Decoder,Manager);}catch(Error const& Failure){DuplicateRejected=Failure.Code==ERROR_ALREADY_EXISTS;}
            Check(DuplicateRejected,"second active server manager is rejected");
            Check(Rpc.Query().Ready==1,"duplicate-server rejection preserves the active listener manager");

            Manager->QueryMode=FakeManager::QueryFault::Throw;
            Check(ClientError(Rpc)==ERROR_BUSY,"manager exception is returned as a bounded RPC error status");
            Manager->QueryMode=FakeManager::QueryFault::InvalidReady;
            Check(ClientError(Rpc)==RPC_S_CALL_FAILED,"invalid manager status is rejected by server");
            Manager->QueryMode=FakeManager::QueryFault::InvalidAlias;
            Check(ClientError(Rpc)==RPC_S_CALL_FAILED,"unterminated manager alias is rejected by server");
            Manager->QueryMode=FakeManager::QueryFault::None;

            auto Instance=Expected();
            Manager->TicketMode=FakeManager::TicketFault::BadSize;
            Check(ClientError(Rpc,&Instance)==RPC_S_CALL_FAILED,"malformed manager socket ticket is rejected");
            Check(Manager->AbandonCalls==1,"ticket allocated before reply failure is abandoned");
            Manager->TicketMode=FakeManager::TicketFault::ZeroLease;
            Check(ClientError(Rpc,&Instance)==RPC_S_CALL_FAILED,"zero-lease manager ticket is rejected");
            Manager->TicketMode=FakeManager::TicketFault::None;

            auto Pair=ConnectedPair();Manager->Source=Pair.Source.Get();
            DWORD Timeout=8000;setsockopt(Pair.Peer.Get(),SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<char*>(&Timeout),sizeof(Timeout));
            auto Child=Spawn(L"--client "+Quote(EndpointName),true);
            Manager->ExpectedPid=Child.Value.dwProcessId;
            char const Payload[]="rpc-server-parent";
            Check(SendAll(Pair.Peer.Get(),Payload,sizeof(Payload)),"parent sends payload over owned loopback pair");
            if(ResumeThread(Child.Value.hThread)==MAXDWORD)throw std::runtime_error("cannot resume owned RPC test client");
            CloseHandle(Child.Value.hThread);Child.Value.hThread=nullptr;
            auto Wait=WaitForSingleObject(Child.Value.hProcess,15000);DWORD ChildCode=1;
            if(Wait==WAIT_OBJECT_0)GetExitCodeProcess(Child.Value.hProcess,&ChildCode);
            Check(Wait==WAIT_OBJECT_0&&ChildCode==0,"real server Acquire transfers a connected TCP socket to the child");
            Check(Manager->LastQueryPid==Child.Value.dwProcessId&&Manager->LastAcquirePid==Child.Value.dwProcessId&&Manager->LastReleasePid==Child.Value.dwProcessId,
                "Query Acquire and Release use the actual child caller process");
            Check(Manager->ReleaseCalls==1,"child Release reaches the fake manager");
            char Reply[sizeof("rpc-server-child")]{};
            Check(ReceiveAll(Pair.Peer.Get(),Reply,sizeof(Reply))&&!std::memcmp(Reply,"rpc-server-child",sizeof(Reply)),
                "parent receives bytes from child-imported socket");
            char Byte{};auto Eof=recv(Pair.Peer.Get(),&Byte,1,0);auto EofError=Eof==SOCKET_ERROR?WSAGetLastError():0;
            Check(Eof==0||(Eof==SOCKET_ERROR&&EofError!=WSAETIMEDOUT),"Release revokes source socket and peer sees EOF");
        }
        Manager->ExpectedPid=0;Manager->Source=INVALID_SOCKET;
        Check(ClientError(Client(EndpointName,ServerSid,1000))!=0,"unregistered server interface is unavailable after shutdown");
        auto RestartEndpoint=Endpoint();
        {Server Restarted(RestartEndpoint,Decoder,Manager);Client Rpc(RestartEndpoint,ServerSid,3000);
            Check(Rpc.Query().Ready==1,"server manager can restart on a new owned endpoint after shutdown");}
    }
}

int wmain(int argc,wchar_t** argv)
{
    if(argc==3&&std::wstring_view(argv[1])==L"--client")return ClientChild(argv[2]);
    WSADATA Winsock{};if(WSAStartup(MAKEWORD(2,2),&Winsock)!=0)return 1;
    try
    {
        Handle Source,Selected;
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY|TOKEN_DUPLICATE,&Source.Value))throw std::runtime_error("source token open failed");
        auto FactorySource=SelectSourceToken(Source.Value,Selected);
        if(!FactorySource){std::cout<<"SKIP: no verified non-elevated primary source token with an empty restricted-SID set.\n";WSACleanup();return 77;}
        DecoderToken Decoder(FactorySource);auto Sid=ProcessSid();auto Manager=std::make_shared<FakeManager>(Sid);
        TestServer(Manager,Decoder,Sid.data());
    }
    catch(Error const& Failure){std::cerr<<"Factory token/server precondition failed with code "<<Failure.Code<<".\n";WSACleanup();return 77;}
    catch(std::exception const& Failure){std::cerr<<"Server test setup failed: "<<Failure.what()<<'\n';WSACleanup();return 1;}
    WSACleanup();
    if(Failures){std::cout<<Failures<<'/'<<Checks<<" server checks failed.\n";return 1;}
    std::cout<<Checks<<" GuestFilesystemRpcServer integration checks passed (fake manager; no production broker authorization).\n";return 0;
}
