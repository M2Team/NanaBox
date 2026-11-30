// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include "GuestCheckpointVssRequester.h"
#include <bcrypt.h>
#include <array>
#include <algorithm>
#pragma comment(lib,"bcrypt.lib")

namespace NanaBox::GuestCheckpoint
{
    // GuestTool protocol adapter. The VSS requester/provider carry out the
    // actual writer/filesystem coordination; this class owns only its exact
    // runtime epoch, operation nonce and opaque lease identity.
    class WindowsQuiescer
    {
        bool Enabled=false;
        std::mutex Gate;
        std::unique_ptr<Vss::Requester> Requester;
        std::string Epoch,Nonce,Token;
        static bool Hex(std::string const& value,size_t size)
        {return value.size()==size&&std::all_of(value.begin(),value.end(),[](char c){return(c>='0'&&c<='9')||(c>='a'&&c<='f');});}
        static void Validate(std::string const& epoch,std::string const& nonce)
        {
            if(epoch.size()!=36||epoch=="00000000-0000-0000-0000-000000000000"||!Hex(nonce,64))
                throw std::runtime_error("Invalid guest VSS runtime epoch or operation nonce");
            std::string digits;
            for(size_t i=0;i<epoch.size();++i)
            {if(i==8||i==13||i==18||i==23){if(epoch[i]!='-')throw std::runtime_error("Invalid guest VSS runtime epoch");}else digits+=epoch[i];}
            if(!Hex(digits,32))throw std::runtime_error("Invalid guest VSS runtime epoch");
        }
        static std::string RandomToken()
        {
            std::array<UCHAR,32> bytes{};
            if(::BCryptGenRandom(nullptr,bytes.data(),static_cast<ULONG>(bytes.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)
                throw std::runtime_error("Cannot create a guest VSS lease identity");
            constexpr char hex[]="0123456789abcdef";std::string value;value.reserve(64);
            for(auto byte:bytes){value+=hex[byte>>4];value+=hex[byte&15];}return value;
        }
        void Match(std::string const& token,std::string const& epoch,std::string const& nonce)const
        {
            Validate(epoch,nonce);
            if(!Requester||!Hex(token,64)||token!=Token||epoch!=Epoch||nonce!=Nonce)
                throw std::runtime_error("The guest VSS lease does not belong to this runtime operation");
        }
    public:
        explicit WindowsQuiescer(bool enabled=false):Enabled(enabled){}
        nlohmann::json Query()
        {
            std::lock_guard lock(Gate);
            return {{"Supported",Enabled&&Vss::Requester::Installed()},{"Enabled",Enabled},{"Kind","WindowsVssFreeze"},
                {"ApplicationConsistent",true},{"LeaseMilliseconds",Vss::FreezeBudget},{"Active",static_cast<bool>(Requester)},
                {"RecoveryPending",static_cast<bool>(Requester)},{"RecoveryConfirmed",!Requester}};
        }
        nlohmann::json Freeze(std::string const& epoch,std::string const& nonce)
        {
            Validate(epoch,nonce);std::lock_guard lock(Gate);
            if(!Enabled||!Vss::Requester::Installed())throw std::runtime_error("The installed guest VSS provider is not enabled");
            if(Requester)throw std::runtime_error("The previous guest VSS operation still owns its lease or recovery");
            auto token=RandomToken();auto requester=std::make_unique<Vss::Requester>();
            Epoch=epoch;Nonce=nonce;Token=std::move(token);Requester=std::move(requester);
            // Retain the requester on every failure. Its independent provider
            // deadline releases VSS writes, while cleanup cannot be falsely
            // presented as confirmed or silently bypassed by another capture.
            return Requester->Freeze(Epoch,Nonce,Token);
        }
        nlohmann::json Status(std::string const& token,std::string const& epoch,std::string const& nonce)
        {std::lock_guard lock(Gate);Match(token,epoch,nonce);return Requester->Status();}
        nlohmann::json Thaw(std::string const& token,std::string const& epoch,std::string const& nonce)
        {
            std::lock_guard lock(Gate);Match(token,epoch,nonce);auto result=Requester->Thaw(token,epoch,nonce);
            Requester.reset();Epoch.clear();Nonce.clear();Token.clear();return result;
        }
    };
}
#endif
