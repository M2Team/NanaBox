// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include "GuestLinuxPlatform.h"
#include "GuestLinuxGpuLibraries.h"
#include "GuestLinuxServiceIdentity.h"
#include <fcntl.h>
#include <cerrno>
#include <stdexcept>
#include <vector>

namespace NanaBox::GuestLinux::Capabilities
{
    // Fixed installation metadata only. Never enumerate arbitrary user paths,
    // execute a manager/vendor utility, or adopt a PID from a published file.
    inline std::string ReadProtected(char const* source)
    {
        struct Descriptor
        {
            int Value=-1;explicit Descriptor(int value):Value(value){}~Descriptor(){if(Value>=0)::close(Value);}
            Descriptor(Descriptor const&)=delete;Descriptor& operator=(Descriptor const&)=delete;
        };
        std::string path(source);Descriptor root(::open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
        if(root.Value<0)throw std::runtime_error("Installation metadata root is unavailable");
        auto trusted=[](int fd,bool regular)
        {
            struct stat value{};if(::fstat(fd,&value)||value.st_uid||(value.st_mode&0022)||
                (regular?(!S_ISREG(value.st_mode)||value.st_nlink!=1):!S_ISDIR(value.st_mode)))throw std::runtime_error("Installation metadata is not protected");
            return value;
        };
        (void)trusted(root.Value,false);std::vector<int> parents;
        struct Close{std::vector<int>& Values;~Close(){for(int value:Values)::close(value);}}close{parents};int current=root.Value;std::size_t start=1;
        for(;;)
        {
            auto end=path.find('/',start);auto part=path.substr(start,end==path.npos?end:end-start);
            if(part.empty()||part=="."||part==".."||parents.size()>32)throw std::runtime_error("Invalid fixed metadata location");
            if(end==path.npos)
            {
                Descriptor file(::openat(current,part.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK));if(file.Value<0)throw std::runtime_error("Installation metadata is unavailable");
                auto before=trusted(file.Value,true);if(before.st_size<0||before.st_size>32768)throw std::runtime_error("Installation metadata exceeds its bound");
                std::string text;char bytes[2048];
                for(;;)
                {
                    auto count=::read(file.Value,bytes,sizeof(bytes));if(count<0&&errno==EINTR)continue;if(count<0)throw std::runtime_error("Installation metadata could not be read");if(!count)break;
                    if(text.size()+static_cast<std::size_t>(count)>32768)throw std::runtime_error("Installation metadata exceeds its bound");
                    text.append(bytes,static_cast<std::size_t>(count));
                }
                auto after=trusted(file.Value,true);
                if(before.st_dev!=after.st_dev||before.st_ino!=after.st_ino||before.st_size!=after.st_size||before.st_mtim.tv_sec!=after.st_mtim.tv_sec||
                    before.st_mtim.tv_nsec!=after.st_mtim.tv_nsec||before.st_ctim.tv_sec!=after.st_ctim.tv_sec||before.st_ctim.tv_nsec!=after.st_ctim.tv_nsec)
                    throw std::runtime_error("Installation metadata changed during observation");
                return text;
            }
            auto next=::openat(current,part.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);if(next<0)throw std::runtime_error("Installation metadata ancestor is unavailable");
            parents.push_back(next);(void)trusted(next,false);current=next;start=end+1;
        }
    }
    inline nlohmann::json Services()
    {
        using Json=nlohmann::json;Json result={{"ReadOnly",true},{"InstallationOwned",false},{"MetadataObserved",false},
            {"ServiceManagerInvoked",false},{"ProcessLivenessVerified",false},{"ProtocolReadinessVerified",false}};
        try
        {
            if(ReadProtected("/etc/nanabox-guest/owner")!="NanaBox.GuestServices.v1\n")throw std::runtime_error("The guest installation has no matching ownership marker");
            result["InstallationOwned"]=true;auto backend=ReadProtected("/etc/nanabox-guest/backend");while(!backend.empty()&&(backend.back()=='\r'||backend.back()=='\n'))backend.pop_back();
            if(backend!="systemd"&&backend!="openrc"&&backend!="sysv"&&backend!="manual")throw std::runtime_error("The installed startup backend is unrecognized");
            result["ServiceBackend"]=backend;auto configuration=Json::parse(ReadProtected("/etc/nanabox-guest/services.json"));
            if(!configuration.is_object()||configuration.at("Version")!=1)throw std::runtime_error("The installed service schema is unsupported");
            result["ConfiguredComponents"]=Json::object();
            for(auto name:{"Core","Network","Filesystem","Plan9"})
            {
                auto item=configuration.value(name,Json::object());auto enabled=item.value("Enabled",std::string(name)=="Core");
                result["ConfiguredComponents"][name]={{"Enabled",enabled},{"ProtocolReady",false}};
            }
            result["ConfiguredCorePolicy"]=Json::object();auto core=configuration.value("Core",Json::object());
            for(auto name:{"FileExchange","AllowClockSet","CheckpointQuiesce","AllowShutdown","AllowGpuManagement"})result["ConfiguredCorePolicy"][name]=core.value(name,false);
            result["ConfiguredFilesystemWrite"]=configuration.value("Filesystem",Json::object()).value("AllowWrite",false);
            auto install=Json::parse(ReadProtected("/etc/nanabox-guest/install-state.json"));result["InstallationPhase"]=install.value("Phase",std::string("Unknown"));result["MetadataObserved"]=true;
        }
        catch(std::exception const& error){result["ObservationError"]=error.what();}
        try
        {
            auto state=Json::parse(ReadProtected("/run/nanabox-guest/state.json"));
            result["PublishedSupervisorPhase"]=state.value("Phase",std::string("Unknown"));result["PublishedComponents"]=Json::array();
            auto components=state.value("Components",Json::array());if(!components.is_array()||components.size()>4)throw std::runtime_error("The service observation exceeds its bound");
            for(auto const& component:components)
            {
                auto name=component.at("Name").get<std::string>();if(name!="Core"&&name!="Network"&&name!="Filesystem"&&name!="Plan9")throw std::runtime_error("Unknown published component");
                result["PublishedComponents"].push_back({{"Name",name},{"ProcessAliveAsPublished",component.value("ProcessAlive",false)},
                    {"ExitCode",component.value("ExitCode",-1)},{"RestartFailures",component.value("RestartFailures",0u)},{"ProtocolReady",false}});
                auto start=component.value("StartTicks",std::uint64_t(0));
                result["PublishedComponents"].back()["LiveIdentity"]=start?
                    ServiceIdentity::Observe(component.value("ProcessId",pid_t(0)),name,start):
                    Json{{"IdentityVerified",false},{"ProcessLivenessVerified",false},{"Reason","No recorded service creation time"}};
            }
        }
        catch(std::exception const& error){result["SupervisorObservationError"]=error.what();}
        return result;
    }
    inline nlohmann::json OfflineGpuPackage()
    {
        using Json=nlohmann::json;
        Json result={{"ReadOnly",true},{"InstallationOwned",false},{"MetadataObserved",false},
            {"LibraryHashesVerified",false},{"GuestAbiCompatibilityVerified",false},
            {"KernelDriverInstalledByThisFeature",false},{"GpuWorkloadTested",false}};
        try
        {
            if(ReadProtected("/var/lib/nanabox-gpu/owner")!="NanaBox.GpuDeployment.v1\n")
                throw std::runtime_error("The offline GPU directory has no matching ownership marker");
            result["InstallationOwned"]=true;
            auto active=Json::parse(ReadProtected("/var/lib/nanabox-gpu/active.json"));
            auto id=active.at("PackageId").get<std::string>();
            if(active.at("Version")!=1||(!id.empty()&&(id.size()!=32||id.find_first_not_of("0123456789abcdef")!=id.npos)))
                throw std::runtime_error("The offline GPU activation identity is invalid");
            result["ActivePackageId"]=id;
            result["RegistrationPublished"]=!id.empty();
            result["MetadataObserved"]=true;
            struct stat journal{};
            if(::lstat("/var/lib/nanabox-gpu/journal.json",&journal)==0)
                result["TransactionPending"]=true;
            else if(errno==ENOENT)
                result["TransactionPending"]=false;
            else
                result["TransactionPending"]=nullptr;
        }
        catch(std::exception const& error)
        {
            result["ObservationError"]=error.what();
        }
        return result;
    }
    inline nlohmann::json Inspect()
    {
        auto result=GuestLinux::Inspect();result["ServiceCapabilities"]=Services();result["GpuUserMode"]=GpuLibraries::Inspect();
        result["OfflineGpuPackage"]=OfflineGpuPackage();
        result["HcsGuestComputeProtocol"]={{"ProvidedByNanaBoxGuestTool",false},{"GuestSupportVerified",false},
            {"ProcessExecutionViaGuestTool",false},{"ContainerControlViaGuestTool",false}};
        result["NativeShutdownPreferred"]=true;result["PowerOperationExecuted"]=false;return result;
    }
}
#endif
