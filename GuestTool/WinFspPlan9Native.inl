// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Included beside the existing 9P operations. The official WinFsp NET API
// serves UNC paths without giving the decoder a drive-mapping capability.
class NativePlan9Filesystem
{
    struct FileState
    {
        std::string Name;
        fuse_file_info Handle{};
        void* DirectoryBuffer=nullptr;
        bool Directory=false;
    };
    Context& State;
    FSP_FILE_SYSTEM* Filesystem=nullptr;
    FSP_FILE_SYSTEM_INTERFACE Interface{};
    std::vector<BYTE> Security;
    std::set<FileState*> Files;
    std::recursive_mutex Gate;
    Handle Exit;
    bool Started=false;
    struct Failure {NTSTATUS Status;};

    struct Request
    {
        std::unique_lock<std::recursive_mutex> Lock;
        Context* Previous;
        explicit Request(NativePlan9Filesystem& owner):Lock(owner.Gate),Previous(NativeContext){NativeContext=&owner.State;}
        ~Request(){NativeContext=Previous;}
    };
    static NativePlan9Filesystem& Owner(FSP_FILE_SYSTEM* fs)
    {return *static_cast<NativePlan9Filesystem*>(fs->UserContext);}
    static NTSTATUS Errno(int value)
    {
        if(value>=0)return 0;
        DWORD error=ERROR_GEN_FAILURE;
        switch(-value)
        {
        case ENOENT:error=ERROR_FILE_NOT_FOUND;break;
        case ENOTDIR:error=ERROR_DIRECTORY;break;
        case EISDIR:error=ERROR_ACCESS_DENIED;break;
        case EACCES:case EPERM:error=ERROR_ACCESS_DENIED;break;
        case EEXIST:error=ERROR_ALREADY_EXISTS;break;
        case ENOTEMPTY:error=ERROR_DIR_NOT_EMPTY;break;
        case ENOMEM:error=ERROR_NOT_ENOUGH_MEMORY;break;
        case EROFS:error=ERROR_WRITE_PROTECT;break;
        case ENOSPC:error=ERROR_DISK_FULL;break;
        case EINVAL:error=ERROR_INVALID_PARAMETER;break;
        case EBADF:error=ERROR_INVALID_HANDLE;break;
        case EBUSY:error=ERROR_BUSY;break;
        case ENAMETOOLONG:error=ERROR_FILENAME_EXCED_RANGE;break;
        case EOVERFLOW:case EFBIG:error=ERROR_FILE_TOO_LARGE;break;
        case ENOSYS:case ENOTSUP:error=ERROR_NOT_SUPPORTED;break;
        case EXDEV:error=ERROR_NOT_SAME_DEVICE;break;
        case EINTR:error=ERROR_OPERATION_ABORTED;break;
        case ETIMEDOUT:error=ERROR_TIMEOUT;break;
        }
        return FspNtStatusFromWin32(error);
    }
    static void Require(int result)
    {if(result<0)throw Failure{Errno(result)};}
    template<typename F> static NTSTATUS Call(FSP_FILE_SYSTEM* fs,F operation)noexcept
    {
        try {auto& owner=Owner(fs);Request request(owner);return operation(owner);}
        catch(Failure const& error){return error.Status;}
        catch(RemoteError const& error){return Errno(-static_cast<int>(ErrorNumber(error.Number)));}
        catch(std::bad_alloc const&){return FspNtStatusFromWin32(ERROR_NOT_ENOUGH_MEMORY);}
        catch(...){return FspNtStatusFromWin32(ERROR_GEN_FAILURE);}
    }
    static std::string Name(PWSTR value)
    {
        if(!value)throw RemoteError(22);
        auto result=Utf8(value);
        std::replace(result.begin(),result.end(),'\\','/');
        if(result.empty())result="/";
        if(result.front()!='/')throw RemoteError(22);
        (void)Path(result);return result;
    }
    static FileState& File(void* value)
    {if(!value)throw RemoteError(9);return *static_cast<FileState*>(value);}
    static UINT64 Time(fuse_timespec const& value)
    {
        if(value.tv_sec<0||value.tv_nsec<0||value.tv_nsec>=1000000000)return 0;
        auto seconds=static_cast<UINT64>(value.tv_sec);
        if(seconds>253402300799ULL)return 0;
        return (seconds+11644473600ULL)*10000000ULL+static_cast<UINT64>(value.tv_nsec)/100;
    }
    static fuse_timespec PosixTime(UINT64 value)
    {
        if(value<116444736000000000ULL)throw RemoteError(22);
        auto ticks=value-116444736000000000ULL;fuse_timespec result{};
        result.tv_sec=static_cast<decltype(result.tv_sec)>(ticks/10000000ULL);
        result.tv_nsec=static_cast<decltype(result.tv_nsec)>((ticks%10000000ULL)*100);
        return result;
    }
    static void Describe(fuse_stat const& source,FSP_FSCTL_FILE_INFO* target)
    {
        if(source.st_size<0||source.st_blocks<0)throw RemoteError(75);
        *target={};
        target->FileAttributes=(source.st_mode&0170000u)==0040000u?FILE_ATTRIBUTE_DIRECTORY:FILE_ATTRIBUTE_NORMAL;
        if(!(source.st_mode&0222u))target->FileAttributes|=FILE_ATTRIBUTE_READONLY;
        target->FileSize=static_cast<UINT64>(source.st_size);
        auto blocks=static_cast<UINT64>(source.st_blocks);
        if(blocks>(std::numeric_limits<UINT64>::max)()/512||target->FileSize>(std::numeric_limits<UINT64>::max)()-511)
            throw RemoteError(75);
        target->AllocationSize=(std::max)(blocks*512,(target->FileSize+511)&~UINT64(511));
        target->CreationTime=Time(source.st_birthtim);target->LastAccessTime=Time(source.st_atim);
        target->LastWriteTime=Time(source.st_mtim);target->ChangeTime=Time(source.st_ctim);
        target->IndexNumber=source.st_ino;target->HardLinks=source.st_nlink?source.st_nlink:1;
    }
    static void Describe(FileState& file,FSP_FSCTL_FILE_INFO* info)
    {fuse_stat value{};Require(Fgetattr(file.Name.c_str(),&value,&file.Handle));Describe(value,info);}
    NTSTATUS CopySecurity(PSECURITY_DESCRIPTOR buffer,SIZE_T* size)const
    {
        if(!size)return 0;
        auto available=*size;*size=Security.size();
        if(!buffer||available<Security.size())return static_cast<NTSTATUS>(0x80000005u); // STATUS_BUFFER_OVERFLOW
        std::memcpy(buffer,Security.data(),Security.size());return 0;
    }
    static NTSTATUS Volume(FSP_FILE_SYSTEM* fs,FSP_FSCTL_VOLUME_INFO* result)
    {
        return Call(fs,[&](auto&)->NTSTATUS
        {
            fuse_statvfs stats{};Require(Statfs("/",&stats));
            auto unit=static_cast<UINT64>(stats.f_frsize?stats.f_frsize:stats.f_bsize);
            auto multiply=[&](UINT64 count){if(unit&&count>(std::numeric_limits<UINT64>::max)()/unit)throw RemoteError(75);return count*unit;};
            *result={};result->TotalSize=multiply(stats.f_blocks);result->FreeSize=multiply(stats.f_bavail);
            constexpr wchar_t label[]=L"NanaBox9P";result->VolumeLabelLength=sizeof(label)-sizeof(wchar_t);
            std::memcpy(result->VolumeLabel,label,result->VolumeLabelLength);return 0;
        });
    }
    static NTSTATUS SecurityByName(FSP_FILE_SYSTEM* fs,PWSTR name,PUINT32 attributes,PSECURITY_DESCRIPTOR sd,SIZE_T* size)
    {
        return Call(fs,[&](auto& owner)->NTSTATUS
        {
            auto path=Name(name);fuse_stat stats{};Require(Getattr(path.c_str(),&stats));
            FSP_FSCTL_FILE_INFO info{};Describe(stats,&info);if(attributes)*attributes=info.FileAttributes;
            return owner.CopySecurity(sd,size);
        });
    }
    static NTSTATUS OpenFile(FSP_FILE_SYSTEM* fs,PWSTR name,UINT32 options,UINT32 access,PVOID* context,FSP_FSCTL_FILE_INFO* info)
    {
        return Call(fs,[&](auto& owner)->NTSTATUS
        {
            auto file=std::make_unique<FileState>();file->Name=Name(name);
            fuse_stat stats{};Require(Getattr(file->Name.c_str(),&stats));file->Directory=(stats.st_mode&0170000u)==0040000u;
            if((options&FILE_DIRECTORY_FILE)&&!file->Directory)return FspNtStatusFromWin32(ERROR_DIRECTORY);
            if((options&FILE_NON_DIRECTORY_FILE)&&file->Directory)return FspNtStatusFromWin32(ERROR_ACCESS_DENIED);
            file->Handle.flags=(access&(FILE_WRITE_DATA|FILE_APPEND_DATA))?_O_RDWR:_O_RDONLY;
            Require(file->Directory?Opendir(file->Name.c_str(),&file->Handle):Open(file->Name.c_str(),&file->Handle));
            try {Describe(*file,info);owner.Files.insert(file.get());}
            catch(...){Release(nullptr,&file->Handle);throw;}
            *context=file.release();return 0;
        });
    }
    static NTSTATUS CreateFile(FSP_FILE_SYSTEM* fs,PWSTR name,UINT32 options,UINT32 access,UINT32 attributes,
        PSECURITY_DESCRIPTOR,UINT64,PVOID* context,FSP_FSCTL_FILE_INFO* info)
    {
        return Call(fs,[&](auto& owner)->NTSTATUS
        {
            owner.State.Mutable();auto file=std::make_unique<FileState>();file->Name=Name(name);
            file->Directory=!!(options&FILE_DIRECTORY_FILE);file->Handle.flags=(access&(FILE_WRITE_DATA|FILE_APPEND_DATA))?_O_RDWR:_O_RDONLY;
            auto mode=file->Directory?0755u:0644u;if(attributes&FILE_ATTRIBUTE_READONLY)mode&=~0222u;
            if(file->Directory){Require(Mkdir(file->Name.c_str(),mode));Require(Opendir(file->Name.c_str(),&file->Handle));}
            else Require(Create(file->Name.c_str(),mode,&file->Handle));
            try {Describe(*file,info);owner.Files.insert(file.get());}
            catch(...){Release(nullptr,&file->Handle);throw;}
            *context=file.release();return 0;
        });
    }
    static NTSTATUS GetInfo(FSP_FILE_SYSTEM* fs,PVOID context,FSP_FSCTL_FILE_INFO* info)
    {return Call(fs,[&](auto&)->NTSTATUS {Describe(File(context),info);return 0;});}
    static NTSTATUS ReadFile(FSP_FILE_SYSTEM* fs,PVOID context,PVOID buffer,UINT64 offset,ULONG length,PULONG count)
    {
        *count=0;return Call(fs,[&](auto&)->NTSTATUS
        {
            if(offset>INT64_MAX)throw RemoteError(75);auto& file=File(context);
            auto result=Read(nullptr,static_cast<char*>(buffer),length,static_cast<fuse_off_t>(offset),&file.Handle);
            Require(result);*count=static_cast<ULONG>(result);
            return !result&&length?FspNtStatusFromWin32(ERROR_HANDLE_EOF):0;
        });
    }
    static NTSTATUS WriteFile(FSP_FILE_SYSTEM* fs,PVOID context,PVOID buffer,UINT64 offset,ULONG length,
        BOOLEAN append,BOOLEAN constrained,PULONG count,FSP_FSCTL_FILE_INFO* info)
    {
        *count=0;return Call(fs,[&](auto&)->NTSTATUS
        {
            auto& file=File(context);Describe(file,info);
            if(append)offset=info->FileSize;
            if(constrained){if(offset>=info->FileSize)return 0;length=static_cast<ULONG>((std::min)(UINT64(length),info->FileSize-offset));}
            if(offset>INT64_MAX)throw RemoteError(75);
            auto result=Write(nullptr,static_cast<char const*>(buffer),length,static_cast<fuse_off_t>(offset),&file.Handle);
            Require(result);*count=static_cast<ULONG>(result);Describe(file,info);return 0;
        });
    }
    static NTSTATUS FlushFile(FSP_FILE_SYSTEM* fs,PVOID context,FSP_FSCTL_FILE_INFO* info)
    {
        return Call(fs,[&](auto& owner)->NTSTATUS
        {
            if(context){auto& file=File(context);Require(Fsync(nullptr,0,&file.Handle));Describe(file,info);}
            else {for(auto file:owner.Files)Require(Fsync(nullptr,0,&file->Handle));*info={};}
            return 0;
        });
    }
    static NTSTATUS Size(FSP_FILE_SYSTEM* fs,PVOID context,UINT64 length,BOOLEAN allocation,FSP_FSCTL_FILE_INFO* info)
    {
        return Call(fs,[&](auto& owner)->NTSTATUS
        {
            owner.State.Mutable();auto& file=File(context);Describe(file,info);
            if(length>INT64_MAX)throw RemoteError(75);
            // POSIX has no reservation-only operation. Shrinking allocation
            // must shrink EOF; growing an allocation must not extend EOF.
            if(!allocation||length<info->FileSize)Require(Ftruncate(nullptr,static_cast<fuse_off_t>(length),&file.Handle));
            Describe(file,info);return 0;
        });
    }
    static NTSTATUS OverwriteFile(FSP_FILE_SYSTEM* fs,PVOID context,UINT32 attributes,BOOLEAN replace,UINT64,FSP_FSCTL_FILE_INFO* info)
    {
        return Call(fs,[&](auto&)->NTSTATUS
        {
            auto& file=File(context);Require(Foverwrite(&file.Handle,attributes,!!replace));Describe(file,info);return 0;
        });
    }
    static NTSTATUS Basic(FSP_FILE_SYSTEM* fs,PVOID context,UINT32 attributes,UINT64,UINT64 accessTime,UINT64 writeTime,UINT64,FSP_FSCTL_FILE_INFO* info)
    {
        return Call(fs,[&](auto& owner)->NTSTATUS
        {
            owner.State.Mutable();auto& file=File(context);
            if(attributes!=INVALID_FILE_ATTRIBUTES)
            {
                fuse_stat stats{};Require(Fgetattr(nullptr,&stats,&file.Handle));auto mode=stats.st_mode&0777u;
                if(attributes&FILE_ATTRIBUTE_READONLY)mode&=~0222u;else mode|=0200u;
                Require(Chmod(file.Name.c_str(),mode));
            }
            if(accessTime||writeTime)
            {
                fuse_timespec times[2]{};for(auto& time:times)time.tv_nsec=1073741822;
                if(accessTime)times[0]=PosixTime(accessTime);if(writeTime)times[1]=PosixTime(writeTime);
                Require(Utimens(file.Name.c_str(),times));
            }
            Describe(file,info);return 0;
        });
    }
    static int NonEmpty(void* target,char const* name,fuse_stat const*,fuse_off_t)
    {
        if(std::strcmp(name,".")&&std::strcmp(name,"..")){*static_cast<bool*>(target)=true;return 1;}return 0;
    }
    static NTSTATUS CanRemove(FSP_FILE_SYSTEM* fs,PVOID context,PWSTR)
    {
        return Call(fs,[&](auto& owner)->NTSTATUS
        {
            owner.State.Mutable();auto& file=File(context);if(file.Name=="/")throw RemoteError(16);
            if(file.Directory)
            {
                bool found=false;auto result=Readdir(nullptr,&found,NonEmpty,0,&file.Handle);
                if(found)return FspNtStatusFromWin32(ERROR_DIR_NOT_EMPTY);Require(result);
            }
            return 0;
        });
    }
    static void CleanupFile(FSP_FILE_SYSTEM* fs,PVOID context,PWSTR,ULONG flags)
    {
        (void)Call(fs,[&](auto& owner)->NTSTATUS
        {
            auto& file=File(context);
            if(flags&FspCleanupDelete)Require(file.Directory?Rmdir(file.Name.c_str()):Unlink(file.Name.c_str()));
            else if(!owner.State.ReadOnly)Require(Flush(nullptr,&file.Handle));return 0;
        });
    }
    static void CloseFile(FSP_FILE_SYSTEM* fs,PVOID context)
    {
        (void)Call(fs,[&](auto& owner)->NTSTATUS
        {
            auto file=static_cast<FileState*>(context);if(!file)return 0;
            Release(nullptr,&file->Handle);FspFileSystemDeleteDirectoryBuffer(&file->DirectoryBuffer);owner.Files.erase(file);delete file;return 0;
        });
    }
    static NTSTATUS RenameFile(FSP_FILE_SYSTEM* fs,PVOID,PWSTR from,PWSTR to,BOOLEAN replace)
    {
        return Call(fs,[&](auto& owner)->NTSTATUS
        {
            owner.State.Mutable();auto source=Name(from),target=Name(to);if(source==target)return 0;
            if(source=="/"||target=="/")throw RemoteError(16);
            if(!replace)
            {
                fuse_stat existing{};auto status=Getattr(target.c_str(),&existing);
                if(!status)return FspNtStatusFromWin32(ERROR_ALREADY_EXISTS);if(status!=-ENOENT)Require(status);
            }
            // Prepare all names before changing the guest. Host requests are
            // serialized; standard 9P rename has POSIX replacement semantics.
            std::vector<std::pair<FileState*,std::string>> updates;
            for(auto file:owner.Files)if(file->Name==source||
                (file->Name.size()>source.size()&&file->Name.compare(0,source.size(),source)==0&&file->Name[source.size()]=='/'))
                updates.emplace_back(file,target+file->Name.substr(source.size()));
            Require(Rename(source.c_str(),target.c_str()));
            for(auto& [file,name]:updates)file->Name.swap(name);return 0;
        });
    }
    static NTSTATUS GetFileSecurity(FSP_FILE_SYSTEM* fs,PVOID,PSECURITY_DESCRIPTOR sd,SIZE_T* size)
    {return Call(fs,[&](auto& owner)->NTSTATUS {return owner.CopySecurity(sd,size);});}
    static NTSTATUS SetFileSecurity(FSP_FILE_SYSTEM*,PVOID,SECURITY_INFORMATION,PSECURITY_DESCRIPTOR)
    {return FspNtStatusFromWin32(ERROR_NOT_SUPPORTED);}
    struct DirectoryFill {NativePlan9Filesystem* Owner;FileState* File;NTSTATUS Error=0;};
    static int FillDirectory(void* value,char const* name,fuse_stat const*,fuse_off_t)
    {
        if(!std::strcmp(name,".")||!std::strcmp(name,".."))return 0;
        auto& fill=*static_cast<DirectoryFill*>(value);if(!ValidName(name))return 0;
        auto path=fill.File->Name=="/"?std::string("/")+name:fill.File->Name+"/"+name;
        auto fid=fill.Owner->State.P9.Walk(Path(path));fuse_stat stats{};Metadata(fill.Owner->State.P9.Getattr(fid),&stats);
        auto wide=Wide(name);if(wide.size()>255)throw RemoteError(36);
        alignas(FSP_FSCTL_DIR_INFO) BYTE storage[sizeof(FSP_FSCTL_DIR_INFO)+255*sizeof(wchar_t)]{};
        auto entry=reinterpret_cast<FSP_FSCTL_DIR_INFO*>(storage);
        entry->Size=static_cast<UINT16>(FIELD_OFFSET(FSP_FSCTL_DIR_INFO,FileNameBuf)+wide.size()*sizeof(wchar_t));
        Describe(stats,&entry->FileInfo);std::memcpy(entry->FileNameBuf,wide.data(),wide.size()*sizeof(wchar_t));
        return FspFileSystemFillDirectoryBuffer(&fill.File->DirectoryBuffer,entry,&fill.Error)?0:1;
    }
    static NTSTATUS DirectoryEntries(FSP_FILE_SYSTEM* fs,PVOID context,PWSTR,PWSTR marker,PVOID buffer,ULONG length,PULONG count)
    {
        *count=0;return Call(fs,[&](auto& owner)->NTSTATUS
        {
            auto& file=File(context);if(!file.Directory)throw RemoteError(20);NTSTATUS status=0;
            if(FspFileSystemAcquireDirectoryBuffer(&file.DirectoryBuffer,!marker,&status))
            {
                DirectoryFill fill{&owner,&file};auto result=Readdir(nullptr,&fill,FillDirectory,0,&file.Handle);
                FspFileSystemReleaseDirectoryBuffer(&file.DirectoryBuffer);
                if(fill.Error<0||result<0)
                {FspFileSystemDeleteDirectoryBuffer(&file.DirectoryBuffer);return fill.Error<0?fill.Error:Errno(result);}
            }
            if(status<0)return status;
            FspFileSystemReadDirectoryBuffer(&file.DirectoryBuffer,marker,buffer,length,count);return 0;
        });
    }
public:
    NativePlan9Filesystem(Context& state,std::string const& alias,std::string const& security):State(state),Exit(CreateEventW(nullptr,TRUE,FALSE,nullptr))
    {
        if(!Exit.Value)throw ProtocolError("Cannot allocate filesystem completion event");
        PSECURITY_DESCRIPTOR descriptor=nullptr;
        if(!ConvertStringSecurityDescriptorToSecurityDescriptorA(security.c_str(),SDDL_REVISION_1,&descriptor,nullptr))
            throw ProtocolError("Cannot prepare filesystem security descriptor");
        struct Local {PSECURITY_DESCRIPTOR Value;~Local(){LocalFree(Value);}} local{descriptor};
        auto bytes=GetSecurityDescriptorLength(descriptor);Security.assign(static_cast<BYTE*>(descriptor),static_cast<BYTE*>(descriptor)+bytes);
        Interface.GetVolumeInfo=Volume;Interface.GetSecurityByName=SecurityByName;Interface.Create=CreateFile;Interface.Open=OpenFile;
        Interface.Overwrite=OverwriteFile;Interface.Cleanup=CleanupFile;Interface.Close=CloseFile;Interface.Read=ReadFile;Interface.Write=WriteFile;
        Interface.Flush=FlushFile;Interface.GetFileInfo=GetInfo;Interface.SetBasicInfo=Basic;Interface.SetFileSize=Size;
        Interface.CanDelete=CanRemove;Interface.Rename=RenameFile;Interface.GetSecurity=GetFileSecurity;Interface.SetSecurity=SetFileSecurity;
        Interface.ReadDirectory=DirectoryEntries;
        FSP_FSCTL_VOLUME_PARAMS params{};params.Version=sizeof(params);params.SectorSize=512;params.SectorsPerAllocationUnit=1;
        params.MaxComponentLength=255;params.CaseSensitiveSearch=1;params.CasePreservedNames=1;params.UnicodeOnDisk=1;
        params.PersistentAcls=1;params.ReadOnlyVolume=State.ReadOnly;params.UmFileContextIsUserContext2=1;params.FileInfoTimeout=0;
        params.PostCleanupWhenModifiedOnly=1;params.FlushAndPurgeOnCleanup=1;
        auto prefix=L"\\vm$\\"+Wide(alias);
        if(prefix.size()>=sizeof(params.Prefix)/sizeof(wchar_t))throw ProtocolError("Filesystem UNC prefix exceeds the WinFsp limit");
        std::copy(prefix.begin(),prefix.end(),params.Prefix);constexpr wchar_t type[]=L"NanaBox9P";
        std::copy(std::begin(type),std::end(type),params.FileSystemName);
        auto status=FspFileSystemCreate(const_cast<PWSTR>(L"WinFsp.Net"),&params,&Interface,&Filesystem);
        if(status<0)throw NanaBox::GuestFilesystemRpc::Error("Cannot create approved UNC filesystem",FspWin32FromNtStatus(status));
        Filesystem->UserContext=this;FspFileSystemSetOperationGuardStrategy(Filesystem,FSP_FILE_SYSTEM_OPERATION_GUARD_STRATEGY_COARSE);
    }
    ~NativePlan9Filesystem()
    {
        if(Started)FspFileSystemStopDispatcher(Filesystem);
        State.StopWatch();
        {Request request(*this);for(auto file:Files){Release(nullptr,&file->Handle);FspFileSystemDeleteDirectoryBuffer(&file->DirectoryBuffer);delete file;}Files.clear();}
        if(Filesystem)FspFileSystemDelete(Filesystem);
    }
    NativePlan9Filesystem(NativePlan9Filesystem const&)=delete;
    NativePlan9Filesystem& operator=(NativePlan9Filesystem const&)=delete;
    void Run()
    {
        State.Wire.Stage("native-filesystem-loop");
        auto status=FspFileSystemStartDispatcher(Filesystem,0);
        if(status<0)throw NanaBox::GuestFilesystemRpc::Error("Cannot start UNC filesystem dispatcher",FspWin32FromNtStatus(status));
        Started=true;
        try {StartFilesystemWatch(State,[this]{SetEvent(Exit.Value);});}
        catch(...){State.StartFailed=true;throw;}
        HANDLE events[]={Exit.Value,Filesystem->DispatcherThread};
        auto wait=WaitForMultipleObjects(2,events,FALSE,INFINITE);
        if(wait!=WAIT_OBJECT_0&&wait!=WAIT_OBJECT_0+1)throw ProtocolError("Cannot wait for UNC filesystem completion");
        NTSTATUS result=0;FspFileSystemGetDispatcherResult(Filesystem,&result);
        if(wait==WAIT_OBJECT_0+1&&result>=0)State.StartFailed=true;
        FspFileSystemStopDispatcher(Filesystem);Started=false;State.StopWatch();
        if(result<0)throw NanaBox::GuestFilesystemRpc::Error("UNC filesystem dispatcher failed",FspWin32FromNtStatus(result));
    }
};
