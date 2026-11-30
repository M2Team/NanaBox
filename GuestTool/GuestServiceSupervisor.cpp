// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "GuestLinuxPlatform.h"
#include "GuestLinuxCapabilities.h"
#include "GuestLinuxServiceIdentity.h"
#include "GuestLinuxRandom.h"
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <signal.h>
#include <poll.h>
#include <unistd.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>
#include <thread>
#include <vector>
#include <stdexcept>
#include <algorithm>

namespace
{
    using Json=nlohmann::json;using Clock=std::chrono::steady_clock;
    constexpr char Directory[]="/run/nanabox-guest";
    constexpr char Configuration[]="/etc/nanabox-guest/services.json";
    constexpr char OwnerMarker[]="NanaBox.GuestServices.v1\n";
    volatile sig_atomic_t Stopping=0;
    void Signal(int){Stopping=1;}
    [[noreturn]]void Fail(char const* message){throw std::runtime_error(std::string(message)+": "+std::strerror(errno));}
    struct Fd
    {
        int Value=-1;Fd()=default;explicit Fd(int value):Value(value){}
        ~Fd(){if(Value>=0)::close(Value);}Fd(Fd const&)=delete;Fd& operator=(Fd const&)=delete;
        Fd(Fd&& other)noexcept:Value(other.Value){other.Value=-1;}
        Fd& operator=(Fd&& other)noexcept{if(this!=&other){if(Value>=0)::close(Value);Value=other.Value;other.Value=-1;}return *this;}
    };
    void Protected(int fd,bool directory,bool privateFile=false)
    {
        struct stat value{};if(::fstat(fd,&value))Fail("Cannot inspect service storage");
        if(value.st_uid||((value.st_mode&0022)!=0)||(directory?!S_ISDIR(value.st_mode):!S_ISREG(value.st_mode))||
            (!directory&&value.st_nlink!=1)||(privateFile&&(value.st_mode&0077)))
            throw std::runtime_error("Service files must be root-owned, unlinked and protected from other users");
    }
    Fd OpenDirectory(std::string const& path,bool create=false)
    {
        if(path.empty()||path[0]!='/'||path.find('\0')!=std::string::npos)throw std::runtime_error("An absolute protected service directory is required");
        Fd current(::open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC));if(current.Value<0)Fail("Cannot open root");Protected(current.Value,true);
        std::size_t start=1;
        while(start<path.size())
        {
            auto end=path.find('/',start);auto part=path.substr(start,end==std::string::npos?end:end-start);
            if(!part.empty())
            {
                if(part=="."||part=="..")throw std::runtime_error("Relative service directory components are forbidden");
                if(create&&::mkdirat(current.Value,part.c_str(),0755)&&errno!=EEXIST)Fail("Cannot create service directory");
                Fd next(::openat(current.Value,part.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));if(next.Value<0)Fail("Cannot open protected service directory");
                Protected(next.Value,true);current=std::move(next);
            }
            if(end==std::string::npos)break;start=end+1;
        }
        return current;
    }
    Fd OpenFile(std::string const& path,int flags)
    {
        auto slash=path.find_last_of('/');if(slash==std::string::npos)throw std::runtime_error("An absolute service file is required");
        auto parent=OpenDirectory(path.substr(0,slash));Fd file(::openat(parent.Value,path.substr(slash+1).c_str(),flags|O_CLOEXEC|O_NOFOLLOW));
        if(file.Value<0)Fail("Cannot open protected service file");Protected(file.Value,false);return file;
    }
    std::string Read(int fd)
    {
        std::string text;char buffer[4096];
        for(;;){auto count=::read(fd,buffer,sizeof(buffer));if(count<0){if(errno==EINTR)continue;Fail("Cannot read service metadata");}if(!count)break;
            if(text.size()+static_cast<std::size_t>(count)>1024*1024)throw std::runtime_error("Service metadata exceeds 1 MiB");text.append(buffer,static_cast<std::size_t>(count));}
        return text;
    }
    void Write(int fd,std::string const& text)
    {
        std::size_t offset=0;while(offset<text.size())
        {auto count=::write(fd,text.data()+offset,text.size()-offset);if(count<0&&errno==EINTR)continue;if(count<=0)Fail("Cannot write service metadata");offset+=static_cast<std::size_t>(count);}
    }
    std::string Epoch()
    {
        unsigned char bytes[32]{};NanaBox::GuestLinux::Random::Fill(bytes,sizeof(bytes));
        constexpr char digits[]="0123456789abcdef";std::string text;for(auto value:bytes){text+=digits[value>>4];text+=digits[value&15];}return text;
    }
    bool ValidEpoch(std::string const& value)
    {return value.size()==64&&value.find_first_not_of("0123456789abcdef")==std::string::npos;}
    void Publish(int directory,Json const& value,std::string const& epoch)
    {
        auto temporary="state-"+epoch+".tmp";Fd file(::openat(directory,temporary.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600));
        if(file.Value<0)Fail("Cannot stage service state");Write(file.Value,value.dump(2));if(::fsync(file.Value))Fail("Cannot flush service state");
        if(::renameat(directory,temporary.c_str(),directory,"state.json")||::fsync(directory))Fail("Cannot publish service state");
    }
    Json ReadState(int directory)
    {
        Fd file(::openat(directory,"state.json",O_RDONLY|O_CLOEXEC|O_NOFOLLOW));if(file.Value<0)Fail("Cannot read current service epoch");Protected(file.Value,false,true);
        auto value=Json::parse(Read(file.Value));if(value.at("Version")!=1||!ValidEpoch(value.at("Epoch").get<std::string>()))throw std::runtime_error("Invalid current service epoch");return value;
    }
    bool Running(int directory)
    {
        Fd lock(::openat(directory,"supervisor.lock",O_RDONLY|O_CLOEXEC|O_NOFOLLOW));if(lock.Value<0){if(errno==ENOENT)return false;Fail("Cannot inspect supervisor lock");}
        Protected(lock.Value,false,true);if(!::flock(lock.Value,LOCK_SH|LOCK_NB)){::flock(lock.Value,LOCK_UN);return false;}
        if(errno==EWOULDBLOCK||errno==EAGAIN)return true;Fail("Cannot inspect supervisor ownership");
    }
    bool Flag(int directory,std::string const& name)
    {
        Fd file(::openat(directory,name.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW));if(file.Value<0){if(errno==ENOENT)return false;Fail("Cannot inspect stop request");}
        Protected(file.Value,false,true);return true;
    }
    struct Component
    {
        std::string Name,Path;std::vector<std::string> Arguments;Fd Image;pid_t Pid=0;unsigned Failures=0;
        Clock::time_point Retry{};int ExitStatus=0;std::uint64_t StartTicks=0;
    };
    bool Option(Json const& section,char const* key,bool fallback=false)
    {if(!section.contains(key))return fallback;if(!section.at(key).is_boolean())throw std::runtime_error("Service options must be Boolean");return section.at(key).get<bool>();}
    void Fields(Json const& value,std::initializer_list<char const*> fields)
    {
        if(!value.is_object())throw std::runtime_error("Service settings must be objects");
        for(auto const& [key,item]:value.items())if(std::none_of(fields.begin(),fields.end(),[&](auto name){return key==name;}))throw std::runtime_error("Unknown service setting: "+key);
    }
    void RequireInstallationOwner()
    {
        auto marker=OpenFile("/etc/nanabox-guest/owner",O_RDONLY);if(Read(marker.Value)!=OwnerMarker)throw std::runtime_error("The guest service installation has no matching owner marker");
    }
    int SyncInstallation()
    {
        RequireInstallationOwner();
        for(auto path:{"/opt/nanabox-gns/nanabox-guest-tool","/opt/nanabox-gns/nanabox-guest-supervisor",
            "/opt/nanabox-gns/nanabox-guest-files","/opt/nanabox-gns/nanabox-plan9","/opt/nanabox-gns/nanabox-guest-service",
            "/opt/nanabox-gns/uninstall-guest-package","/etc/nanabox-guest/owner","/etc/nanabox-guest/services.json",
            "/etc/nanabox-guest/backend","/etc/nanabox-guest/install-state.json"})
        {auto file=OpenFile(path,O_RDONLY);if(::fsync(file.Value))Fail("Cannot flush installed guest service file");}
        auto backendFile=OpenFile("/etc/nanabox-guest/backend",O_RDONLY);auto backend=Read(backendFile.Value);
        char const* startup=nullptr;char const* startupDirectory=nullptr;
        if(backend=="systemd\n"){startup="/etc/systemd/system/nanabox-guest-bundle.service";startupDirectory="/etc/systemd/system";}
        else if(backend=="openrc\n"||backend=="sysv\n"){startup="/etc/init.d/nanabox-guest";startupDirectory="/etc/init.d";}
        else if(backend!="manual\n")throw std::runtime_error("Unknown installed service backend");
        if(startup){auto file=OpenFile(startup,O_RDONLY);if(::fsync(file.Value))Fail("Cannot flush guest startup entry");}
        for(auto path:{"/opt/nanabox-gns","/etc/nanabox-guest","/opt","/etc"})
        {auto directory=OpenDirectory(path);if(::fsync(directory.Value))Fail("Cannot flush guest installation directory");}
        if(startupDirectory){auto directory=OpenDirectory(startupDirectory);if(::fsync(directory.Value))Fail("Cannot flush guest startup directory");}
        return 0;
    }
    std::vector<Component> Components()
    {
        RequireInstallationOwner();
        auto installation=OpenFile("/etc/nanabox-guest/install-state.json",O_RDONLY);
        if(Json::parse(Read(installation.Value)).at("Phase")!="Installed")throw std::runtime_error("Complete or repair the interrupted offline package installation before starting guest services");
        auto file=OpenFile(Configuration,O_RDONLY);auto configuration=Json::parse(Read(file.Value));Fields(configuration,{"Version","Core","Network","Filesystem","Plan9"});
        if(!configuration.at("Version").is_number_integer()||configuration.at("Version")!=1)throw std::runtime_error("Unsupported service configuration");
        std::vector<Component> result;
        auto add=[&](char const* name,char const* path,std::vector<std::string> args)
        {Component item;item.Name=name;item.Path=path;item.Arguments=std::move(args);item.Image=OpenFile(path,O_RDONLY);result.emplace_back(std::move(item));};
        auto core=configuration.value("Core",Json::object());Fields(core,{"Enabled","FileExchange","AllowClockSet","CheckpointQuiesce","AllowShutdown","AllowGpuManagement"});
        if(Option(core,"Enabled",true))
        {
            std::vector<std::string> args{"--serve"};if(Option(core,"FileExchange")){auto exchange=OpenDirectory("/var/lib/nanabox-gns/exchange",true);args.insert(args.end(),{"--exchange-root","/var/lib/nanabox-gns/exchange"});}
            if(Option(core,"AllowClockSet"))args.emplace_back("--allow-clock-set");if(Option(core,"CheckpointQuiesce"))args.emplace_back("--allow-checkpoint-quiesce");
            if(Option(core,"AllowShutdown"))args.emplace_back("--allow-shutdown");
            if(Option(core,"AllowGpuManagement"))args.emplace_back("--allow-gpu-management");
            add("Core","/opt/nanabox-gns/nanabox-guest-tool",std::move(args));
        }
        auto network=configuration.value("Network",Json::object());Fields(network,{"Enabled"});
        if(Option(network,"Enabled"))add("Network","/opt/nanabox-gns/nanabox-guest-tool",{"--serve","--network"});
        auto files=configuration.value("Filesystem",Json::object());Fields(files,{"Enabled","AllowWrite"});
        if(Option(files,"Enabled")){std::vector<std::string> args{"-all-roots"};if(Option(files,"AllowWrite"))args.emplace_back("-allow-write");add("Filesystem","/opt/nanabox-gns/nanabox-guest-files",std::move(args));}
        auto plan9=configuration.value("Plan9",Json::object());Fields(plan9,{"Enabled"});
        if(Option(plan9,"Enabled"))add("Plan9","/opt/nanabox-gns/nanabox-plan9",{"serve"});
        if(result.empty())throw std::runtime_error("Select at least one guest service component");return result;
    }
    void Spawn(Component& item)
    {
        auto parent=::getpid();auto pid=::fork();if(pid<0)Fail("Cannot create guest service child");
        if(!pid)
        {
            ::signal(SIGTERM,SIG_DFL);::signal(SIGINT,SIG_DFL);::signal(SIGCHLD,SIG_DFL);
            if(::prctl(PR_SET_PDEATHSIG,SIGTERM)||::getppid()!=parent)_exit(125);
            struct rlimit limit{};if(::getrlimit(RLIMIT_NOFILE,&limit))_exit(125);
            auto maximum=limit.rlim_cur==RLIM_INFINITY?1048576:limit.rlim_cur;
            for(rlim_t fd=3;fd<maximum;++fd)if(static_cast<int>(fd)!=item.Image.Value)::close(static_cast<int>(fd));
            std::vector<char*> args;args.push_back(const_cast<char*>(item.Path.c_str()));for(auto& argument:item.Arguments)args.push_back(argument.data());args.push_back(nullptr);
            char path[]="PATH=/usr/sbin:/usr/bin:/sbin:/bin";char language[]="LANG=C";char* environment[]={path,language,nullptr};
            ::fexecve(item.Image.Value,args.data(),environment);_exit(126);
        }
        item.Pid=pid;
        item.StartTicks=0;
        try
        {
            NanaBox::GuestLinux::ServiceIdentity::Descriptor process(::open(("/proc/"+std::to_string(pid)).c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
            if(process.Value>=0)
                item.StartTicks=NanaBox::GuestLinux::ServiceIdentity::ParseStat(NanaBox::GuestLinux::ServiceIdentity::ReadAt(process.Value,"stat",65536),pid).StartTicks;
        }
        catch(...){/* A child that exits before publication remains unverified. */}
    }
    int Serve(int ready=-1)
    {
        auto components=Components();
        auto directory=OpenDirectory(Directory,true);if(::fchmod(directory.Value,0700))Fail("Cannot protect service runtime directory");
        Fd lock(::openat(directory.Value,"supervisor.lock",O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600));if(lock.Value<0)Fail("Cannot open supervisor lock");Protected(lock.Value,false,true);
        if(::flock(lock.Value,LOCK_EX|LOCK_NB))throw std::runtime_error("The owned guest supervisor is already running");
        auto epoch=Epoch(),stop="stop-"+epoch;::signal(SIGTERM,Signal);::signal(SIGINT,Signal);::signal(SIGPIPE,SIG_IGN);
        Json state={{"Version",1},{"Epoch",epoch},{"SupervisorPid",::getpid()},{"Phase","Starting"},{"TransportReady",false},{"Components",Json::array()}};
        state["SupervisorIdentity"]=NanaBox::GuestLinux::ServiceIdentity::Observe(::getpid(),"Supervisor");
        Publish(directory.Value,state,epoch);for(auto& item:components)Spawn(item);
        if(ready>=0){char value='1';if(::write(ready,&value,1)!=1)Stopping=1;::close(ready);}
        bool signalled=false;auto published=Clock::time_point{};
        for(;;)
        {
            if(!Stopping&&Flag(directory.Value,stop))Stopping=1;
            if(Stopping&&!signalled){for(auto& item:components)if(item.Pid)::kill(item.Pid,SIGTERM);signalled=true;}
            bool alive=false;auto now=Clock::now();state["Components"]=Json::array();
            for(auto& item:components)
            {
                if(item.Pid)
                {
                    int status=0;auto exited=::waitpid(item.Pid,&status,WNOHANG);
                    if(exited==item.Pid){item.ExitStatus=status;item.Pid=0;item.StartTicks=0;item.Failures=std::min(6u,item.Failures+1);item.Retry=now+std::chrono::seconds(1u<<item.Failures);}
                    else if(exited<0&&errno!=EINTR)Fail("Cannot retain guest child ownership");
                }
                if(!Stopping&&!item.Pid&&now>=item.Retry)Spawn(item);
                alive=alive||item.Pid!=0;
                state["Components"].push_back({{"Name",item.Name},{"ProcessId",item.Pid},{"ProcessAlive",item.Pid!=0},
                    {"StartTicks",item.StartTicks},
                    {"ExitStatus",item.ExitStatus},{"ExitCode",WIFEXITED(item.ExitStatus)?WEXITSTATUS(item.ExitStatus):-1},
                    {"TerminationSignal",WIFSIGNALED(item.ExitStatus)?WTERMSIG(item.ExitStatus):0},
                    {"RestartFailures",item.Failures},{"ProtocolReady",false}});
            }
            state["Phase"]=Stopping?(alive?"Stopping":"CleaningShares"):"RunningProcesses";
            if(now-published>=std::chrono::seconds(1)||!alive){Publish(directory.Value,state,epoch);published=now;}
            if(Stopping&&!alive)
            {
                bool cleaned=true;
                for(auto const& item:components)if(item.Name=="Plan9")
                {
                    Component cleanup;cleanup.Name="Plan9Cleanup";cleanup.Path=item.Path;cleanup.Arguments={"cleanup"};
                    cleanup.Image=Fd(::fcntl(item.Image.Value,F_DUPFD_CLOEXEC,3));if(cleanup.Image.Value<0)Fail("Cannot retain Plan 9 cleanup executable");
                    Spawn(cleanup);int status=0;pid_t waited;do{waited=::waitpid(cleanup.Pid,&status,0);}while(waited<0&&errno==EINTR);
                    if(waited!=cleanup.Pid)Fail("Cannot confirm Plan 9 cleanup child");state["Plan9CleanupExitStatus"]=status;
                    cleaned=cleaned&&WIFEXITED(status)&&WEXITSTATUS(status)==0;
                }
                state["CleanupSucceeded"]=cleaned;state["Phase"]=cleaned?"Stopped":"CleanupRequired";Publish(directory.Value,state,epoch);
                if(cleaned){::unlinkat(directory.Value,stop.c_str(),0);return 0;}
                std::this_thread::sleep_for(std::chrono::seconds(5));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    }
    int Start()
    {
        int pipe[2]{};if(::pipe2(pipe,O_CLOEXEC))Fail("Cannot create readiness pipe");Fd reader(pipe[0]),writer(pipe[1]);auto child=::fork();if(child<0)Fail("Cannot start supervisor");
        if(!child)
        {
            reader=Fd();if(::setsid()<0)_exit(125);Fd input(::open("/dev/null",O_RDONLY|O_CLOEXEC));if(input.Value<0||::dup2(input.Value,STDIN_FILENO)<0)_exit(125);
            auto logs=OpenDirectory("/var/lib/nanabox-gns",true);Fd log(::openat(logs.Value,"service.log",O_WRONLY|O_APPEND|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600));
            if(log.Value<0)_exit(125);Protected(log.Value,false,true);if(::dup2(log.Value,STDOUT_FILENO)<0||::dup2(log.Value,STDERR_FILENO)<0)_exit(125);
            try{auto ready=writer.Value;writer.Value=-1;_exit(Serve(ready));}catch(std::exception const& error){std::cerr<<error.what()<<'\n';_exit(1);}
        }
        writer=Fd();struct pollfd event{reader.Value,POLLIN,0};int result;do{result=::poll(&event,1,15000);}while(result<0&&errno==EINTR);
        char ready=0;if(result<=0||::read(reader.Value,&ready,1)!=1||ready!='1')throw std::runtime_error("Supervisor startup was not confirmed; inspect its protected state before retrying");
        std::cout<<Json{{"Version",1},{"SupervisorStarted",true},{"TransportReady",false}}.dump()<<'\n';return 0;
    }
    int Stop()
    {
        RequireInstallationOwner();
        auto directory=OpenDirectory(Directory);auto state=ReadState(directory.Value);auto epoch=state.at("Epoch").get<std::string>();
        if(!Running(directory.Value)){state["SupervisorRunning"]=false;std::cout<<state.dump(2)<<'\n';return state.at("Phase")=="Stopped"?0:1;}
        auto name="stop-"+epoch;Fd request(::openat(directory.Value,name.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
        if(request.Value<0&&errno!=EEXIST)Fail("Cannot request an owned service stop");if(request.Value<0&&!Flag(directory.Value,name))Fail("Cannot validate stop request");
        auto end=Clock::now()+std::chrono::seconds(60);
        while(Clock::now()<end)
        {
            auto current=ReadState(directory.Value);if(current.at("Epoch")!=epoch)throw std::runtime_error("The service epoch changed while stopping; the replacement was not signalled");
            if(current.at("Phase")=="Stopped"&&!Running(directory.Value)){std::cout<<current.dump(2)<<'\n';return 0;}
            if(!Running(directory.Value))throw std::runtime_error("The supervisor exited without a confirmed stop; no process ID was signalled");
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        throw std::runtime_error("Guest children are still stopping; their processes and checkpoint watchdogs were retained without forced termination");
    }
}
int main(int count,char** arguments)
{
    try
    {
        if(count!=2)throw std::runtime_error("Use --serve, --start, --stop, --status, --sync-install or --diagnose-platform");auto action=std::string(arguments[1]);
        if(action=="--diagnose-platform"){std::cout<<NanaBox::GuestLinux::Capabilities::Inspect().dump(2)<<'\n';return 0;}
        if(::geteuid())throw std::runtime_error("Guest service lifecycle control requires root");
        ::umask(0077);if(action=="--serve")return Serve();if(action=="--start")return Start();if(action=="--stop")return Stop();
        if(action=="--sync-install")return SyncInstallation();
        if(action=="--status"){RequireInstallationOwner();auto directory=OpenDirectory(Directory);auto state=ReadState(directory.Value);state["SupervisorRunning"]=Running(directory.Value);std::cout<<state.dump(2)<<'\n';return 0;}
        throw std::runtime_error("Unknown guest service lifecycle action");
    }
    catch(std::exception const& error){std::cerr<<error.what()<<'\n';return 1;}
}
