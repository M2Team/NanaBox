// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <cerrno>
#include <stdexcept>
#include <vector>

namespace NanaBox::GuestLinux
{
    // Explicit opt-in fallback for guests whose native shutdown integration is
    // absent. Normal host shutdown keeps using the native integration service.
    // This class never calls reboot(2), uses -f, or terminates guest processes.
    class ShutdownController
    {
        struct File
        {
            int Value=-1;File()=default;explicit File(int value):Value(value){}~File(){if(Value>=0)::close(Value);}
            File(File const&)=delete;File& operator=(File const&)=delete;
        };
        bool Enabled=false;std::string Boot,Nonce,Phase="Idle",Backend;pid_t Child=-1;int Error=0,ExitStatus=0;
        std::vector<std::string> Seen;
        static bool Guid(std::string const& value)
        {
            if(value.size()!=36)return false;
            bool nonzero=false;
            for(std::size_t index=0;index<value.size();++index)
            {
                char ch=value[index];if(index==8||index==13||index==18||index==23){if(ch!='-')return false;continue;}
                if(!((ch>='0'&&ch<='9')||(ch>='a'&&ch<='f')))return false;
                if(ch!='0')nonzero=true;
            }
            return nonzero;
        }
        static std::string BootId()
        {
            std::ifstream input("/proc/sys/kernel/random/boot_id");std::string value;std::getline(input,value);
            if(!Guid(value))throw std::runtime_error("A valid current guest boot identity is required for shutdown");
            return value;
        }
        static std::string ProtectedPath(char const* source)
        {
            namespace fs=std::filesystem;std::error_code error;auto path=fs::canonical(source,error);if(error)return {};
            if(!path.is_absolute())return {};
            auto parent=path.parent_path();
            for(;;)
            {
                struct stat value{};if(::lstat(parent.c_str(),&value)||!S_ISDIR(value.st_mode)||value.st_uid||(value.st_mode&0022))return {};
                if(parent==parent.root_path())break;
                parent=parent.parent_path();
            }
            struct stat value{};if(::lstat(path.c_str(),&value)||!S_ISREG(value.st_mode)||value.st_uid||(value.st_mode&0022)||!(value.st_mode&0111))return {};
            return path.string();
        }
        static std::pair<std::string,std::string> Choose()
        {
            if(std::filesystem::exists("/run/systemd/system"))
                for(auto path:{"/usr/bin/systemctl","/bin/systemctl"}){auto selected=ProtectedPath(path);if(!selected.empty())return {selected,"systemd"};}
            for(auto path:{"/sbin/poweroff","/usr/sbin/poweroff"}){auto selected=ProtectedPath(path);if(!selected.empty())return {selected,"poweroff"};}
            return {};
        }
    public:
        explicit ShutdownController(bool enabled=false):Enabled(enabled){}
        void Reap()
        {
            if(Child<=0)return;
            int status=0;auto result=::waitpid(Child,&status,WNOHANG);
            if(result==Child){Child=-1;ExitStatus=status;Phase=WIFEXITED(status)&&WEXITSTATUS(status)==0?"HelperCompleted":"HelperFailed";}
            else if(result<0&&errno!=EINTR){Error=errno;Phase="HelperCompletionUnconfirmed";Child=-1;}
        }
        nlohmann::json Query()
        {
            Reap();std::string boot;try{boot=BootId();}catch(...){}auto helper=Choose();
            return {{"Enabled",Enabled},{"Available",Enabled&&::geteuid()==0&&!boot.empty()&&!helper.first.empty()},
                {"BootId",boot},{"Backend",helper.second},{"Phase",Phase},{"OperationNonce",Nonce},{"HelperError",Error},
                {"HelperWaitStatus",ExitStatus},{"ShutdownConfirmed",false},{"ForceFallback",false}};
        }
        nlohmann::json Prepare(std::string const& expectedBoot,std::string const& nonce)
        {
            if(!Enabled||::geteuid()!=0)throw std::runtime_error("Guest-tool shutdown is disabled");
            if(!Guid(expectedBoot)||!Guid(nonce)||expectedBoot!=BootId())throw std::runtime_error("The selected guest boot changed; refresh before shutdown");
            Reap();if(nonce==Nonce)return Query();
            if(Phase=="Prepared"||Child>0||Phase=="HelperCompletionUnconfirmed")throw std::runtime_error("A guest shutdown request remains pending");
            if(Seen.size()>=32)throw std::runtime_error("Restart the integration service before requesting more shutdown operations");
            for(auto const& seen:Seen)if(seen==nonce)throw std::runtime_error("This shutdown nonce has already been retired");
            auto helper=Choose();if(helper.first.empty())throw std::runtime_error("No protected normal-shutdown helper is available");
            Seen.push_back(nonce);Boot=expectedBoot;Nonce=nonce;Phase="Prepared";Backend=helper.second;Error=0;ExitStatus=0;return Query();
        }
        // Invoke only after the request's response has been successfully sent.
        // Failure to send leaves Prepared pending for an explicit retry; never
        // schedule an unacknowledged shutdown from an unrelated timer.
        void AfterReply(std::string const& nonce)
        {
            if(Phase!="Prepared"||Nonce!=nonce)return;
            if(BootId()!=Boot){Phase="BootChanged";return;}
            auto helper=Choose();if(helper.first.empty()){Phase="HelperUnavailable";return;}
            File executable(::open(helper.first.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW));struct stat metadata{};
            if(executable.Value<0||::fstat(executable.Value,&metadata)||!S_ISREG(metadata.st_mode)||metadata.st_uid||(metadata.st_mode&0022)||!(metadata.st_mode&0111))
            {Error=errno?errno:EACCES;Phase="HelperRejected";return;}
            // All allocations and argument construction happen before fork.
            std::vector<char*> arguments;
            char systemctl[]="systemctl",noBlock[]="--no-block",poweroff[]="poweroff";
            if(helper.second=="systemd")arguments={systemctl,noBlock,poweroff,nullptr};else arguments={poweroff,nullptr};
            char path[]="PATH=/usr/sbin:/usr/bin:/sbin:/bin",locale[]="LANG=C";char* environment[]={path,locale,nullptr};
            rlimit descriptors{};if(::getrlimit(RLIMIT_NOFILE,&descriptors)){Error=errno;Phase="HelperRejected";return;}
            auto ceiling=descriptors.rlim_cur;if(ceiling==RLIM_INFINITY||ceiling>1048576){Error=EOVERFLOW;Phase="HelperRejected";return;}
            Child=::fork();if(Child<0){Error=errno;Phase="HelperStartFailed";return;}
            if(!Child)
            {
                int pinned=::fcntl(executable.Value,F_DUPFD,10);if(pinned<0)::_exit(126);
                if(::dup2(pinned,3)<0)::_exit(126);
                ::fcntl(3,F_SETFD,0);
                int null=::open("/dev/null",O_RDWR|O_NOFOLLOW);if(null<0)::_exit(126);
                for(int stream=0;stream<3;++stream)if(::dup2(null,stream)<0)::_exit(126);
                bool closed=false;
#ifdef SYS_close_range
                closed=::syscall(SYS_close_range,4u,~0u,0u)==0;
#endif
                if(!closed)for(rlim_t descriptor=4;descriptor<ceiling;++descriptor)::close(static_cast<int>(descriptor));
                ::fexecve(3,arguments.data(),environment);::_exit(127);
            }
            Phase="HelperInvoked";
        }
    };
}
#endif
