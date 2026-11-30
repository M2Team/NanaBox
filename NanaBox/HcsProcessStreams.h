// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsOperationWorkflow.h"
#include <wincrypt.h>
#include <condition_variable>
#include <thread>
#include <algorithm>
#pragma comment(lib,"crypt32.lib")

namespace NanaBox::HcsWorkflows
{
    inline std::string EncodeProcessBytes(std::string const& bytes)
    {
        if(bytes.empty())return {};DWORD count=0;
        winrt::check_bool(::CryptBinaryToStringA(reinterpret_cast<BYTE const*>(bytes.data()),static_cast<DWORD>(bytes.size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,nullptr,&count));
        std::string result(count,'\0');winrt::check_bool(::CryptBinaryToStringA(reinterpret_cast<BYTE const*>(bytes.data()),static_cast<DWORD>(bytes.size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,result.data(),&count));
        result.resize(count);if(!result.empty()&&result.back()=='\0')result.pop_back();return result;
    }
    inline std::string DecodeProcessBytes(std::string const& text)
    {
        if(text.empty()||text.size()>22000)throw winrt::hresult_invalid_argument();DWORD count=0;
        winrt::check_bool(::CryptStringToBinaryA(text.data(),static_cast<DWORD>(text.size()),CRYPT_STRING_BASE64|CRYPT_STRING_STRICT,nullptr,&count,nullptr,nullptr));
        if(count>16384)throw winrt::hresult_invalid_argument();std::string result(count,'\0');
        winrt::check_bool(::CryptStringToBinaryA(text.data(),static_cast<DWORD>(text.size()),CRYPT_STRING_BASE64|CRYPT_STRING_STRICT,reinterpret_cast<BYTE*>(result.data()),&count,nullptr,nullptr));
        result.resize(count);if(EncodeProcessBytes(result)!=text)throw winrt::hresult_invalid_argument(L"Use canonical Base64 for guest input.");return result;
    }
    // HCS owns the guest endpoint. These objects own only the host pipe handles
    // returned by GetOperationResultAndProcessInfo. No output is persisted.
    class ProcessStreams
    {
        struct Pipe
        {
            HANDLE Handle=nullptr;std::mutex Gate;std::condition_variable Wake;
            std::string Buffer;std::uint64_t Total=0,Accepted=0,Sent=0;
            DWORD Error=ERROR_SUCCESS;bool Stop=false,Eof=false,Writer=false,Closing=false;
            ~Pipe(){if(Handle&&Handle!=INVALID_HANDLE_VALUE)::CloseHandle(Handle);}
        };
        struct Worker
        {
            static std::atomic<bool>& FailedStop(){static std::atomic<bool> value{false};return value;}
            std::shared_ptr<Pipe> State;std::thread Thread;
            Worker()=default;Worker(Worker const&)=delete;Worker& operator=(Worker const&)=delete;
            ~Worker(){Stop();}
            void Stop()noexcept
            {
                if(!State)return;
                {std::lock_guard lock(State->Gate);State->Stop=true;State->Wake.notify_all();}
                if(Thread.joinable())
                {
                    // Repeated cancellation covers the check-to-ReadFile race.
                    // A stuck driver retains its shared pipe state, never an
                    // owner pointer or a reused handle. Do not terminate it.
                    for(unsigned attempt=0;attempt<100;++attempt)
                    {
                        ::CancelSynchronousIo(Thread.native_handle());
                        if(::WaitForSingleObject(Thread.native_handle(),50)==WAIT_OBJECT_0){Thread.join();break;}
                    }
                    if(Thread.joinable()){FailedStop().store(true);Thread.detach();}
                }
                State.reset();
            }
            void Start(HANDLE handle,bool writer)
            {
                if(!handle||handle==INVALID_HANDLE_VALUE)return;
                if(FailedStop().load()){::CloseHandle(handle);throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"A previous process stream did not stop. Restart the runtime owner before creating more sessions.");}
                std::shared_ptr<Pipe> state;
                try{state=std::make_shared<Pipe>();}catch(...){::CloseHandle(handle);throw;}
                state->Handle=handle;state->Writer=writer;State=state;
                Thread=std::thread([state]
                {
                    for(;;)
                    {
                        std::string outgoing;
                        {
                            std::unique_lock lock(state->Gate);
                            if(state->Writer)state->Wake.wait(lock,[&]{return state->Stop||!state->Buffer.empty()||state->Closing;});
                            if(state->Stop)break;
                            if(state->Writer)
                            {
                                if(state->Buffer.empty()&&state->Closing)break;
                                outgoing=state->Buffer.substr(0,4096);
                            }
                        }
                        char bytes[4096];DWORD done=0;
                        BOOL ok=state->Writer?::WriteFile(state->Handle,outgoing.data(),static_cast<DWORD>(outgoing.size()),&done,nullptr):
                            ::ReadFile(state->Handle,bytes,sizeof(bytes),&done,nullptr);
                        DWORD error=ok?ERROR_SUCCESS : ::GetLastError();
                        std::lock_guard lock(state->Gate);
                        if(!ok||!done)
                        {
                            if(error!=ERROR_BROKEN_PIPE&&error!=ERROR_HANDLE_EOF&&error!=ERROR_OPERATION_ABORTED)state->Error=error;
                            state->Eof=true;break;
                        }
                        if(state->Writer){state->Buffer.erase(0,done);state->Sent+=done;}
                        else
                        {
                            state->Total+=done;state->Buffer.append(bytes,done);
                            if(state->Buffer.size()>65536)state->Buffer.erase(0,state->Buffer.size()-65536);
                        }
                    }
                    std::lock_guard lock(state->Gate);state->Eof=true;
                    if(state->Writer&&state->Handle){::CloseHandle(state->Handle);state->Handle=nullptr;}
                });
            }
        };
        Worker Input,Output,Error;
        static nlohmann::json Read(Worker& worker,std::uint64_t offset)
        {
            if(!worker.State)return {{"Available",false},{"NextOffset",0},{"DataBase64",""},{"Eof",true}};
            auto& pipe=*worker.State;std::lock_guard lock(pipe.Gate);if(offset>pipe.Total)throw winrt::hresult_invalid_argument(L"Output offset is ahead of this session.");
            auto first=pipe.Total-pipe.Buffer.size();bool gap=offset<first;auto start=(std::max)(offset,first);
            auto bytes=pipe.Buffer.substr(static_cast<std::size_t>(start-first),8192);
            return {{"Available",true},{"FirstOffset",first},{"TotalBytes",pipe.Total},{"NextOffset",start+bytes.size()},
                {"Gap",gap},{"DataBase64",EncodeProcessBytes(bytes)},{"Eof",pipe.Eof},{"Error",pipe.Error}};
        }
    public:
        ProcessStreams()=default;ProcessStreams(ProcessStreams const&)=delete;ProcessStreams& operator=(ProcessStreams const&)=delete;
        void Adopt(HCS_PROCESS_INFORMATION& information)
        {
            // Clear each transferred handle before starting the next worker.
            // The caller closes any handles that remain on partial failure.
            auto input=information.StdInput;information.StdInput=nullptr;Input.Start(input,true);
            auto output=information.StdOutput;information.StdOutput=nullptr;Output.Start(output,false);
            auto error=information.StdError;information.StdError=nullptr;Error.Start(error,false);
        }
        nlohmann::json Read(std::uint64_t stdoutOffset,std::uint64_t stderrOffset)
        {
            nlohmann::json result={{"Stdout",Read(Output,stdoutOffset)},{"Stderr",Read(Error,stderrOffset)}};
            if(Input.State){auto& pipe=*Input.State;std::lock_guard lock(pipe.Gate);result["Input"]={{"AcceptedOffset",pipe.Accepted},{"SentOffset",pipe.Sent},{"QueuedBytes",pipe.Buffer.size()},{"Eof",pipe.Eof},{"Closing",pipe.Closing},{"Error",pipe.Error}};}
            return result;
        }
        nlohmann::json Write(std::string const& base64,std::uint64_t expected)
        {
            auto bytes=DecodeProcessBytes(base64);if(bytes.empty()||!Input.State)throw winrt::hresult_invalid_argument();
            auto& pipe=*Input.State;std::lock_guard lock(pipe.Gate);
            if(pipe.Stop||pipe.Eof||pipe.Closing)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE));
            if(expected!=pipe.Accepted)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh the input offset before sending more data.");
            if(bytes.size()>65536-pipe.Buffer.size())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            pipe.Buffer+=bytes;pipe.Accepted+=bytes.size();pipe.Wake.notify_one();return {{"AcceptedOffset",pipe.Accepted},{"SentOffset",pipe.Sent}};
        }
        void CloseInput()
        {
            if(!Input.State)return;auto& pipe=*Input.State;std::lock_guard lock(pipe.Gate);pipe.Closing=true;pipe.Wake.notify_one();
        }
        void Stop()noexcept{Input.Stop();Output.Stop();Error.Stop();}
    };
}
