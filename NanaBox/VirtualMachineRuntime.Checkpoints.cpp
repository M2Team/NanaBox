#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "NativeCheckpointCoordinator.h"
#include "NativeCheckpointGraph.h"
#include "Utils.h"
#include "CheckpointGuestLease.h"
#include "CheckpointStorageLocation.h"
#include "HcsConfigurationOptions.h"
#include "NativeCheckpointListing.h"
#include "CheckpointArtifactNative.h"
#include "NativeCheckpointProcessorRequirements.h"
#include <Mile.Helpers.h>
#include <bcrypt.h>
#include <array>
#pragma comment(lib,"bcrypt.lib")
#include <chrono>
#include <exception>

nlohmann::json NanaBox::VirtualMachineRuntime::ListNativeCheckpoints() const
{
    auto catalog=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List();
    auto configuration=DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath));
    catalog["Policy"]=SerializeCheckpointPolicy(configuration.HasCheckpointSettings?configuration.CheckpointSettings:CheckpointPolicy{});return catalog;
}

nlohmann::json NanaBox::VirtualMachineRuntime::CaptureNativeCheckpoint(std::string const& name,
    CheckpointPolicy const& policy,ExitCallback exited,std::function<void(char const*)> progress,std::optional<std::uint64_t> revision)
{
    if(this->m_PowerTransitionPending)throw winrt::hresult_error(E_PENDING,L"The VM is changing power state.");
    bool running=this->m_VirtualMachineRunning,paused=this->m_VirtualMachinePaused;
    if(running&&!SameRunningHcsCreationOptions(this->m_Configuration,DeserializeConfiguration(
        ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath))))
        throw winrt::hresult_illegal_method_call(L"Apply pending HCS creation options by a full shutdown and startup before capturing running execution state.");
    if(running&&::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath)!=this->m_PersistedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"Reload pending configuration changes before capturing the running VM.");
    // HCS ToFile provides temporary continuation RAM. Guest production
    // consistency is separately confirmed over the existing AF_HV service.
    CheckpointCaptureCapabilities capabilities;
    capabilities.SavedState=this->m_Configuration.Gpu.AssignmentMode==GpuAssignmentMode::Disabled&&
        this->m_Configuration.AdditionalHcsSettings.empty();
    for(auto const& disk:this->m_Configuration.ScsiDevices)
        if(disk.Type==ScsiDeviceType::PhysicalDevice)capabilities.SavedState=false;
    if(running&&!exited)throw winrt::hresult_invalid_argument(L"Recreated runtime exit handling is required.");
    if(name.empty()||name.size()>4096||name.find('\0')!=std::string::npos)
        throw winrt::hresult_invalid_argument(L"Enter a valid checkpoint name.");
    NativeCheckpointCoordinator coordinator(this->m_ConfigurationFilePath);
    if(revision&&coordinator.List().at("Revision").get<std::uint64_t>()!=*revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint catalog changed; refresh before continuing.");
    if(!coordinator.List().at("PendingOperation").is_null())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Recover the pending checkpoint journal before capturing another checkpoint.");
    CheckpointCatalogStore metadata(this->m_ConfigurationFilePath);
    CheckpointStorageLocation storage(this->m_ConfigurationFilePath,policy.Location,metadata.Directory());
    std::string guestKind;
    if(running&&!paused&&capabilities.SavedState&&policy.Mode==CheckpointMode::Production)
    {
        try
        {
            auto available=QueryGuestCheckpointQuiesce(winrt::guid(this->m_VirtualMachineGuid));
            auto kind=available.at("Kind").get<std::string>();
            if(available.at("Supported").is_boolean()&&available.at("Supported").get<bool>()&&
                available.at("Enabled").is_boolean()&&available.at("Enabled").get<bool>()&&
                available.at("RecoveryConfirmed").is_boolean()&&available.at("RecoveryConfirmed").get<bool>()&&
                (kind=="LinuxFilesystemFreeze"||kind=="WindowsVssFreeze"))
            {capabilities.ProductionQuiescing=true;guestKind=std::move(kind);}
        }
        catch(...){if(!policy.FallbackToStandard)throw;}
    }
    auto plan=PlanCheckpointCapture(policy,running,capabilities);
    if(running)
    {
        if(this->m_Configuration.MemorySize>UINT64_MAX/(1024ull*1024))throw winrt::hresult_invalid_argument();
        // Saving continuation RAM follows immediately after production freeze.
        // Fail for insufficient space before asking the guest to quiesce.
        RequireCheckpointAvailableSpace(::GetAbsolutePath(L"NanaBox.CheckpointSpaceProbe.vmrs"),this->m_Configuration.MemorySize*1024ull*1024);
    }
    std::unique_ptr<CheckpointGuestLease> lease;
    bool thawRequired=false;
    auto thaw=[&]()
    {
        if(!thawRequired||!lease||lease->Token().empty())return;
        if(!this->m_VirtualMachineRunning||this->m_PowerTransitionPending)
            throw winrt::hresult_illegal_method_call(L"Restore the original saved guest before confirming its checkpoint thaw.");
        if(this->m_VirtualMachinePaused)this->SetPaused(false);
        // Transport uses the newly owned runtime, while lease identity remains
        // bound to the original epoch and nonce. It is never silently rebound.
        ThawGuestCheckpoint(winrt::guid(this->m_VirtualMachineGuid),lease->OriginalEpoch(),lease->Nonce(),lease->Token());
        lease->AcceptThaw({{"Thawed",true}});thawRequired=false;
    };
    auto finallyThaw=Mile::ScopeExitTaskHandler([&]()
    {
        // Failure is already reported to the caller. Make a final recovery
        // attempt when CPUs are available; the guest watchdog remains active
        // when an incomplete save prevents a round trip.
        if(thawRequired&&this->m_VirtualMachineRunning&&!this->m_PowerTransitionPending)try{thaw();}catch(...){}
    });
    if(plan.QuiesceGuest)
    {
        std::array<UCHAR,32> random{};
        winrt::check_hresult(HRESULT_FROM_NT(::BCryptGenRandom(nullptr,random.data(),static_cast<ULONG>(random.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)));
        constexpr char hex[]="0123456789abcdef";std::string nonce;
        for(auto byte:random){nonce+=hex[byte>>4];nonce+=hex[byte&15];}
        auto epoch=this->m_VirtualMachineGuid;
        if(epoch.size()==38&&epoch.front()=='{'&&epoch.back()=='}')epoch=epoch.substr(1,36);
        for(auto& c:epoch)if(c>='A'&&c<='F')c=static_cast<char>(c+'a'-'A');
        lease=std::make_unique<CheckpointGuestLease>(epoch,nonce,guestKind);
        auto response=FreezeGuestCheckpoint(winrt::guid(this->m_VirtualMachineGuid),epoch,nonce,guestKind);
        thawRequired=true;lease->AcceptFreeze(response,std::chrono::steady_clock::now());
        auto checkStarted=std::chrono::steady_clock::now();
        lease->AcceptActiveStatus(CheckGuestCheckpointLease(winrt::guid(this->m_VirtualMachineGuid),epoch,nonce,lease->Token()),checkStarted);
        this->SetPaused(true);lease->RequireCutBudget();
    }
    if(running)
    {
        if(progress)progress("Saving execution state for checkpoint");
        auto generation=this->m_VirtualMachineGeneration;
        auto stopped=std::make_shared<winrt::handle>(::CreateEventW(nullptr,TRUE,FALSE,nullptr));
        winrt::check_pointer(stopped->get());
        auto instance=this->m_VirtualMachine;
        auto event=instance->SystemExited.add([stopped](auto const&){::SetEvent(stopped->get());});
        struct RemoveEvent
        {
            winrt::com_ptr<ComputeSystem> Instance;decltype(event) Token;
            ~RemoveEvent(){if(Instance)try{Instance->SystemExited.remove(Token);}catch(...){}}
        } remove{instance,event};
        this->SaveAndStop();
        auto wait=::WaitForSingleObject(stopped->get(),30000);
        if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"Checkpoint save has not confirmed VM exit. Do not start another owner.");
        if(wait!=WAIT_OBJECT_0)winrt::throw_last_error();
        if(!this->AcceptExit(generation))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY),L"Runtime generation changed during capture.");
        // Invalidate a queued frontend exit notification from the old HCS
        // system before allowing the next runtime to own endpoints and handles.
        ++this->m_VirtualMachineGeneration;
        instance=nullptr;remove.Instance=nullptr;
    }
    auto actual=policy;actual.Mode=plan.ActualMode;
    // SaveAndStop publishes its continuation file into the owner's cached
    // configuration. Do not replace this expected input with an external read.
    auto captureConfiguration=running?this->m_PersistedConfigurationContent:
        ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    auto captureOwner=DeserializeConfiguration(captureConfiguration).Name;
    auto adopt=[&](NativeCheckpointResult const& value)
    {
        auto content=std::string("\xEF\xBB\xBF")+SerializeConfiguration(value.Configuration);
        if(value.Configuration.Name!=captureOwner||
            (!this->m_LockedVmName.empty()&&(value.Configuration.HcsIdentity.KernelName(value.Configuration.Name)!=this->m_LockedVmName||
                !SameHcsNamespaceIdentity(value.Configuration.HcsIdentity,this->m_LockedHcsIdentity)))||
            ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath)!=content)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                L"The checkpoint configuration changed before saved-runtime continuation.");
        this->m_Configuration=value.Configuration;
        this->m_PersistedConfigurationContent=std::move(content);
    };
    NativeCheckpointResult result;
    try
    {
        if(progress)progress("Creating checkpoint disk children");
        result=coordinator.CaptureStopped(name,actual,plan.QuiesceGuest?NativeCheckpointConsistency::GuestQuiesced:
            running?NativeCheckpointConsistency::SavedExecutionState:NativeCheckpointConsistency::Offline,revision,captureConfiguration);
        adopt(result);
    }
    catch(...)
    {
        auto failure=std::current_exception();
        auto captureError=Mile::WinRT::ToHResultError();
        if(running)
        {
            try
            {
                // Reconcile any interrupted storage transaction first. Never
                // bypass a pending journal or fall back to cold boot merely
                // to make failed capture look like successful continuation.
                auto recovered=coordinator.RecoverStopped({},captureConfiguration);
                if(recovered.Configuration.SaveStateFile.empty())
                    throw winrt::hresult_illegal_method_call(L"No saved execution state is available for continuation.");
                adopt(recovered);
                // A failing presentation callback must not block recovery.
                this->Start(exited,{},RuntimeStartReason::CheckpointContinuation);
                thaw();
                if(paused)this->SetPaused(true);
            }
            catch(...)
            {
                auto recoveryError=Mile::WinRT::ToHResultError();
                throw winrt::hresult_error(captureError.code(),winrt::hstring(
                    std::wstring(captureError.message().c_str())+
                    L"\nThe previous runtime state could not be fully restored. Inspect the pending checkpoint journal and VM state before retrying.\n"+
                    recoveryError.message().c_str()));
            }
        }
        std::rethrow_exception(failure);
    }
    if(running)
    {
        if(progress)progress("Restoring execution after checkpoint");
        this->Start(std::move(exited),progress,RuntimeStartReason::CheckpointContinuation);
        thaw();
        if(paused)this->SetPaused(true);
    }
    return {{"Success",true},{"Id",result.Id},{"RequestedMode",CheckpointModeName(plan.RequestedMode)},
        {"ActualMode",CheckpointModeName(plan.ActualMode)},{"FellBackToStandard",plan.FellBackToStandard},
        {"CapturedMemory",plan.CaptureMemory},{"GuestQuiesced",plan.QuiesceGuest},
        {"ArtifactMaintenancePending",result.Catalog.value("ArtifactMaintenancePending",false)},{"Catalog",std::move(result.Catalog)}};
}

nlohmann::json NanaBox::VirtualMachineRuntime::RestoreNativeCheckpoint(std::string const& id,std::optional<std::uint64_t> revision)
{
    if(this->m_VirtualMachineRunning||this->m_PowerTransitionPending||this->m_VirtualMachine)
        throw winrt::hresult_illegal_method_call(L"Shut down and release the runtime before restoring a checkpoint.");
    auto result=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).RestoreStopped(id,revision);
    this->m_Configuration=std::move(result.Configuration);
    this->m_PersistedConfigurationContent=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    return {{"Success",true},{"Id",result.Id},{"ArtifactMaintenancePending",result.Catalog.value("ArtifactMaintenancePending",false)},{"Catalog",std::move(result.Catalog)},{"Started",false}};
}

nlohmann::json NanaBox::VirtualMachineRuntime::RemoveNativeCheckpointLeaf(std::string const& id,std::optional<std::uint64_t> revision)
{
    if(this->m_VirtualMachineRunning||this->m_PowerTransitionPending||this->m_VirtualMachine)
        throw winrt::hresult_illegal_method_call(L"Shut down and release the runtime before merging checkpoint disks.");
    auto result=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).RemoveCurrentLeafStopped(id,revision);
    this->m_Configuration=std::move(result.Configuration);
    this->m_PersistedConfigurationContent=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    return {{"Success",true},{"Id",result.Id},{"ArtifactMaintenancePending",result.Catalog.value("ArtifactMaintenancePending",false)},{"Catalog",std::move(result.Catalog)},{"DetachedFilesRetained",true}};
}

nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteNativeCheckpointRequest(nlohmann::json const& value,
    ExitCallback exited,std::function<void(char const*)> progress)
{
    auto request=ParseNativeCheckpointRequest(value);
    auto summary=[](nlohmann::json result)
    {
        if(result.contains("Catalog")){result["CatalogRevision"]=result.at("Catalog").at("Revision");result.erase("Catalog");}
        result["Version"]=1;return result;
    };
    if(request.Action==NativeCheckpointAction::List)
    {
        auto result=BuildNativeCheckpointManagementPage(this->ListNativeCheckpoints(),request.Offset,request.ListingRevision);
        result["Instance"]=nullptr;
        if(this->m_VirtualMachineRunning)
        {
            FILETIME created{},exit{},kernel{},user{};winrt::check_bool(::GetProcessTimes(::GetCurrentProcess(),&created,&exit,&kernel,&user));
            result["Instance"]={{"RuntimeId",this->m_VirtualMachineGuid},{"Generation",this->m_VirtualMachineGeneration},
                {"ProcessId",::GetCurrentProcessId()},{"ProcessCreationTime",(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime}};
        }
        return result;
    }
    if(request.Action==NativeCheckpointAction::Create)
    {
        auto configuration=DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath));
        if(configuration.HasCheckpointSettings&&!configuration.CheckpointSettings.Enabled)
            throw winrt::hresult_access_denied(L"Checkpoint creation is disabled in the saved VM policy.");
        auto policy=request.Policy;
        policy.Location=configuration.HasCheckpointSettings?configuration.CheckpointSettings.Location:std::string();
        policy.Automatic=false;
        return summary(this->CaptureNativeCheckpoint(request.Name,policy,std::move(exited),std::move(progress),request.ExpectedRevision));
    }
    if(request.Action==NativeCheckpointAction::InspectProcessorRequirements)
        return InspectNativeCheckpointProcessorRequirements(this->m_ConfigurationFilePath,request.Id,request.ExpectedRevision,request.SavedMemory);
    if(request.Action==NativeCheckpointAction::Restore)
        return summary(this->RestoreNativeCheckpoint(request.Id,request.ExpectedRevision));
    if(this->m_VirtualMachineRunning||this->m_PowerTransitionPending||this->m_VirtualMachine)
        throw winrt::hresult_illegal_method_call(L"Shut down and release the runtime before maintaining checkpoints.");
    if(request.Action==NativeCheckpointAction::Recover)
    {
        auto result=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).RecoverStopped(request.ExpectedRevision);
        this->m_Configuration=std::move(result.Configuration);
        this->m_PersistedConfigurationContent=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
        return summary({{"Success",true},{"Catalog",std::move(result.Catalog)},{"Started",false}});
    }
    if(request.Action==NativeCheckpointAction::DeleteGraph)
    {
        auto result=RemoveNativeCheckpointGraphStopped(this->m_ConfigurationFilePath,request.Id,
            request.IncludeDescendants,request.ExpectedRevision);
        auto raw=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
        if(raw!=std::string("\xEF\xBB\xBF")+SerializeConfiguration(result.Configuration))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The published checkpoint graph configuration changed before adoption.");
        this->m_Configuration=std::move(result.Configuration);this->m_PersistedConfigurationContent=std::move(raw);
        return summary({{"Success",true},{"Id",result.Id},{"ArtifactMaintenancePending",result.Catalog.value("ArtifactMaintenancePending",false)},{"Catalog",std::move(result.Catalog)},
            {"IncludeDescendants",request.IncludeDescendants},{"DetachedFilesRetained",true},{"Started",false}});
    }
    return summary(this->RemoveNativeCheckpointLeaf(request.Id,request.ExpectedRevision));
}
