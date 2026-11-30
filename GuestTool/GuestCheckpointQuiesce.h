// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <mutex>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#include "GuestCheckpointVssLease.h"
#endif
#ifndef _WIN32
#include "GuestLinuxRandom.h"
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <signal.h>
#include <cerrno>
#endif

namespace NanaBox::GuestCheckpoint
{
    // This is a guest-only, explicitly enabled filesystem-consistency service.
    // It does not advertise Windows VSS or application-writer consistency.
    class Quiescer
    {
        bool Enabled;
        std::mutex Gate;
#ifdef _WIN32
        WindowsQuiescer Windows;
#endif
#ifndef _WIN32
        struct Mount {int Descriptor=-1;dev_t Device{};};
        struct Session
        {
            pid_t Child=-1;int Control=-1,Reply=-1;std::string Token,Epoch,Nonce;long long Deadline=0;bool ThawAcknowledged=false;
            ~Session(){if(Control>=0)::close(Control);if(Reply>=0)::close(Reply);}
        };
        std::unique_ptr<Session> Active;
        std::vector<pid_t> Retired;
        bool RecoveryUnconfirmed=false;
        static std::string Decode(std::string const& value)
        {
            std::string result;
            for(size_t i=0;i<value.size();++i)
            {
                if(value[i]!='\\'){result+=value[i];continue;}
                if(i+3>=value.size()||value[i+1]<'0'||value[i+1]>'7'||value[i+2]<'0'||value[i+2]>'7'||value[i+3]<'0'||value[i+3]>'7')
                    throw std::runtime_error("Invalid guest mount inventory");
                char c=static_cast<char>((value[i+1]-'0')*64+(value[i+2]-'0')*8+value[i+3]-'0');
                if(!c)throw std::runtime_error("Invalid guest mount path");
                result+=c;i+=3;
            }
            return result;
        }
        static std::vector<Mount> OpenMounts()
        {
            std::ifstream input("/proc/self/mountinfo");if(!input)throw std::runtime_error("Cannot inspect guest mounts");
            std::vector<Mount> result;std::set<dev_t> devices;std::string line;bool root=false;
            try
            {
                while(std::getline(input,line))
                {
                    std::istringstream fields(line);std::string id,parent,majorMinor,mountRoot,path,options,field,type;
                    if(!(fields>>id>>parent>>majorMinor>>mountRoot>>path>>options))throw std::runtime_error("Invalid guest mount inventory");
                    while(fields>>field&&field!="-"){}if(field!="-"||!(fields>>type))throw std::runtime_error("Invalid guest mount inventory");
                    path=Decode(path);auto writable=options=="rw"||options.rfind("rw,",0)==0;
                    if(!writable)continue;
                    // Persistent local filesystems with documented Linux freeze
                    // support only. Unknown writable storage prevents success.
                    if(type=="proc"||type=="sysfs"||type=="devtmpfs"||type=="tmpfs"||type=="devpts"||type=="cgroup"||type=="cgroup2"||
                        type=="mqueue"||type=="hugetlbfs"||type=="debugfs"||type=="tracefs"||type=="securityfs"||type=="pstore"||type=="configfs"||type=="fusectl"||type=="binfmt_misc")continue;
                    if(type!="ext4"&&type!="ext3"&&type!="ext2"&&type!="xfs"&&type!="btrfs"&&type!="f2fs")
                        throw std::runtime_error("A writable guest filesystem has no supported freeze provider");
                    int descriptor=::open(path.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
                    if(descriptor<0)throw std::runtime_error("Cannot open guest filesystem for freeze");
                    struct stat information{};
                    if(::fstat(descriptor,&information)){::close(descriptor);throw std::runtime_error("Cannot identify guest filesystem");}
                    if(path=="/")root=true;
                    if(!devices.insert(information.st_dev).second){::close(descriptor);continue;}
                    result.push_back({descriptor,information.st_dev});
                    if(result.size()>128)throw std::runtime_error("Guest filesystem freeze inventory exceeds its limit");
                }
                if(!root||result.empty())throw std::runtime_error("The guest service cannot observe the writable root filesystem");
                return result;
            }
            catch(...){for(auto const& mount:result)::close(mount.Descriptor);throw;}
        }
        static long long Milliseconds()noexcept
        {timespec now{};::clock_gettime(CLOCK_MONOTONIC,&now);return now.tv_sec*1000ll+now.tv_nsec/1000000;}
        // The child owns every successful freeze and survives the integration
        // agent's death. Only it issues the matching thaws, in reverse order.
        // No command execution, heap allocation, C++ locks or file logging is
        // performed after fork. A blocking ioctl may outlive the request budget;
        // closing Control cancels further freezing and triggers eventual thaw.
        [[noreturn]] static void RunChild(Mount const* mounts,size_t count,int control,int reply,unsigned lifetime,
            int const* keep,size_t keepCount)noexcept
        {
            ::signal(SIGTERM,SIG_IGN);::signal(SIGINT,SIG_IGN);::signal(SIGPIPE,SIG_IGN);
            // Never inherit the integration listener, client socket, logging
            // descriptors or unrelated concurrent child-process pipes.
#ifdef SYS_close_range
            unsigned first=0;
            for(size_t i=0;i<keepCount;++i)
            {
                auto preserved=static_cast<unsigned>(keep[i]);
                if(first<preserved&&::syscall(SYS_close_range,first,preserved-1,0))::_exit(1);
                first=preserved+1;
            }
            if(::syscall(SYS_close_range,first,~0u,0))::_exit(1);
#else
            (void)keep;(void)keepCount;::_exit(1);
#endif
            std::array<bool,128> frozen{};auto deadline=Milliseconds()+lifetime;char response='E';bool complete=true;
            for(size_t i=0;i<count;++i)
            {
                pollfd request{control,POLLIN|POLLHUP,0};
                if(Milliseconds()>=deadline||::poll(&request,1,0)>0){complete=false;break;}
                if(::ioctl(mounts[i].Descriptor,FIFREEZE,0)){complete=false;break;}
                frozen[i]=true;
            }
            if(complete)
            {
                response='F';if(::write(reply,&response,1)!=1)complete=false;
                while(complete)
                {
                    auto remaining=deadline-Milliseconds();if(remaining<=0)break;
                    pollfd request{control,POLLIN|POLLHUP,0};
                    auto value=::poll(&request,1,static_cast<int>(std::min(remaining,1000ll)));
                    if(value>0)break;
                    if(value<0&&errno!=EINTR)break;
                }
            }
            // If a thaw fails, retain descriptors and retry. Never exit with a
            // known owned frozen mount merely because the parent disconnected.
            for(;;)
            {
                bool pending=false;
                for(size_t i=count;i>0;--i)if(frozen[i-1])
                {
                    if(!::ioctl(mounts[i-1].Descriptor,FITHAW,0)||errno==EINVAL)frozen[i-1]=false;
                    else pending=true;
                }
                if(!pending)break;
                ::poll(nullptr,0,100);
            }
            response=complete?'T':'E';ssize_t delivered;
            do { delivered=::write(reply,&response,1); } while(delivered<0&&errno==EINTR);
            for(size_t i=0;i<count;++i)::close(mounts[i].Descriptor);
            ::close(control);::close(reply);::_exit(complete&&delivered==1?0:1);
        }
        void ReapLocked()
        {
            for(auto i=Retired.begin();i!=Retired.end();)
            {
                int status=0;auto child=::waitpid(*i,&status,WNOHANG);
                if(child==*i)
                {
                    if(!WIFEXITED(status)||(WEXITSTATUS(status)!=0&&WEXITSTATUS(status)!=1))RecoveryUnconfirmed=true;
                    i=Retired.erase(i);
                }
                else if(child<0&&errno==ECHILD){RecoveryUnconfirmed=true;i=Retired.erase(i);}
                else ++i;
            }
        }
        static char ReadReply(int descriptor,unsigned milliseconds)
        {
            auto end=Milliseconds()+milliseconds;
            for(;;)
            {
                auto remaining=end-Milliseconds();if(remaining<=0)return 0;
                pollfd source{descriptor,POLLIN|POLLHUP,0};auto result=::poll(&source,1,static_cast<int>(remaining));
                if(result<0&&errno==EINTR)continue;
                if(result<=0)return 0;
                char value=0;return ::read(descriptor,&value,1)==1?value:0;
            }
        }
#endif
    public:
        explicit Quiescer(bool enabled=false):Enabled(enabled)
#ifdef _WIN32
            ,Windows(enabled)
#endif
        {}
        ~Quiescer()
        {
#ifndef _WIN32
            // Closing the cancellation pipe leaves the independently owned
            // helper responsible for thaw, even if its current ioctl is blocked.
            std::lock_guard lock(Gate);if(Active){Retired.push_back(Active->Child);Active.reset();}ReapLocked();
#endif
        }
        nlohmann::json Query()
        {
#ifdef _WIN32
            return Windows.Query();
#else
            std::lock_guard lock(Gate);ReapLocked();
            return {{"Supported",Enabled&&::geteuid()==0&&!RecoveryUnconfirmed},{"Enabled",Enabled},{"Kind","LinuxFilesystemFreeze"},
                {"ApplicationConsistent",false},{"LeaseMilliseconds",15000},{"Active",static_cast<bool>(Active)},
                {"RecoveryPending",!Retired.empty()},{"RecoveryConfirmed",!RecoveryUnconfirmed&&Retired.empty()&&!Active}};
#endif
        }
        nlohmann::json Freeze(std::string const& epoch,std::string const& nonce)
        {
#ifdef _WIN32
            return Windows.Freeze(epoch,nonce);
#else
            std::lock_guard lock(Gate);ReapLocked();
            if(!Enabled||::geteuid()!=0)throw std::runtime_error("Guest checkpoint quiescing is disabled");
            if(epoch.size()!=36||epoch=="00000000-0000-0000-0000-000000000000"||
                epoch[8]!='-'||epoch[13]!='-'||epoch[18]!='-'||epoch[23]!='-'||nonce.size()!=64||
                !std::all_of(nonce.begin(),nonce.end(),[](char c){return(c>='0'&&c<='9')||(c>='a'&&c<='f');}))
                throw std::runtime_error("Invalid checkpoint runtime epoch or operation nonce");
            for(size_t i=0;i<epoch.size();++i)if(i!=8&&i!=13&&i!=18&&i!=23&&
                !((epoch[i]>='0'&&epoch[i]<='9')||(epoch[i]>='a'&&epoch[i]<='f')))
                throw std::runtime_error("Invalid checkpoint runtime epoch");
            if(RecoveryUnconfirmed||Active||!Retired.empty())throw std::runtime_error("A guest freeze or thaw helper is active or recovery is unconfirmed");
            auto session=std::make_unique<Session>();std::array<unsigned char,32> random{};
            NanaBox::GuestLinux::Random::Fill(random.data(),random.size());
            constexpr char hex[]="0123456789abcdef";for(auto value:random){session->Token+=hex[value>>4];session->Token+=hex[value&15];}
            session->Epoch=epoch;session->Nonce=nonce;
            auto mounts=OpenMounts();int control[2]{-1,-1},reply[2]{-1,-1};
            auto closeMounts=[&](){for(auto const& mount:mounts)::close(mount.Descriptor);};
            if(::pipe2(control,O_CLOEXEC)||::pipe2(reply,O_CLOEXEC))
            {for(int fd:{control[0],control[1],reply[0],reply[1]})if(fd>=0)::close(fd);closeMounts();throw std::runtime_error("Cannot create guest freeze supervision pipes");}
            std::vector<int> keep;for(auto const& mount:mounts)keep.push_back(mount.Descriptor);
            keep.push_back(control[0]);keep.push_back(reply[1]);std::sort(keep.begin(),keep.end());auto started=Milliseconds();
            auto child=::fork();
            if(!child){RunChild(mounts.data(),mounts.size(),control[0],reply[1],15000,keep.data(),keep.size());}
            ::close(control[0]);::close(reply[1]);closeMounts();
            if(child<0){::close(control[1]);::close(reply[0]);throw std::runtime_error("Cannot start the independent guest thaw helper");}
            session->Child=child;session->Control=control[1];session->Reply=reply[0];
            if(ReadReply(session->Reply,10000)!='F')
            {Retired.push_back(child);session.reset();throw std::runtime_error("Guest filesystems were not confirmed frozen; cancellation and eventual thaw remain supervised");}
            auto remaining=15000-(Milliseconds()-started);
            if(remaining<1000){Retired.push_back(child);session.reset();throw std::runtime_error("The guest freeze lease has insufficient time remaining");}
            session->Deadline=started+15000;auto token=session->Token;Active=std::move(session);
            return {{"Frozen",true},{"Token",token},{"LeaseMilliseconds",remaining},{"Kind","LinuxFilesystemFreeze"},
                {"RuntimeEpoch",epoch},{"OperationNonce",nonce},{"ApplicationConsistent",false}};
#endif
        }
        nlohmann::json Status(std::string const& token,std::string const& epoch,std::string const& nonce)
        {
#ifdef _WIN32
            return Windows.Status(token,epoch,nonce);
#else
            std::lock_guard lock(Gate);ReapLocked();
            if(!Active||token!=Active->Token||epoch!=Active->Epoch||nonce!=Active->Nonce)
                throw std::runtime_error("The guest freeze lease identity changed");
            pollfd reply{Active->Reply,POLLIN|POLLHUP,0};auto ready=::poll(&reply,1,0);
            if(ready<0)throw std::runtime_error("Cannot inspect the guest thaw helper");
            if(ready>0&&!Active->ThawAcknowledged)
            {char value=0;if(::read(Active->Reply,&value,1)==1&&value=='T')Active->ThawAcknowledged=true;else RecoveryUnconfirmed=true;}
            auto remaining=std::max(0ll,Active->Deadline-Milliseconds());
            return {{"Frozen",remaining>0&&!ready&&!Active->ThawAcknowledged&&!RecoveryUnconfirmed},{"Token",token},
                {"RuntimeEpoch",epoch},{"OperationNonce",nonce},{"LeaseMilliseconds",remaining},{"Kind","LinuxFilesystemFreeze"},{"ApplicationConsistent",false}};
#endif
        }
        nlohmann::json Thaw(std::string const& token,std::string const& epoch,std::string const& nonce)
        {
#ifdef _WIN32
            return Windows.Thaw(token,epoch,nonce);
#else
            std::lock_guard lock(Gate);ReapLocked();
            if(!Active||token.size()!=64||token!=Active->Token||epoch!=Active->Epoch||nonce!=Active->Nonce)
                throw std::runtime_error("The guest freeze lease, runtime epoch or operation nonce is unknown");
            // EOF is cancellation, with no SIGPIPE/write race against a helper
            // whose lease already expired. Await its explicit thaw acknowledgement.
            if(Active->Control>=0){::close(Active->Control);Active->Control=-1;}
            if(!Active->ThawAcknowledged&&ReadReply(Active->Reply,10000)!='T')throw std::runtime_error("Guest thaw has not been confirmed; the helper remains responsible for recovery");
            Retired.push_back(Active->Child);Active.reset();ReapLocked();return {{"Thawed",true}};
#endif
        }
    };
}
