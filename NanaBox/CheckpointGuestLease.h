// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace NanaBox
{
    // Host-only validation and deadline accounting. This object never grants
    // guest capabilities, opens a socket, changes epochs or writes a token to
    // checkpoint metadata. The authenticated current owner supplies transport.
    class CheckpointGuestLease
    {
        using Clock=std::chrono::steady_clock;
        std::string EpochValue,NonceValue,TokenValue,KindValue;
        Clock::time_point Expires{};
        bool Confirmed=false,StatusConfirmed=false;
        static bool Hex(std::string const& value,std::size_t size)
        {return value.size()==size&&std::all_of(value.begin(),value.end(),[](char c){return(c>='0'&&c<='9')||(c>='a'&&c<='f');});}
        void CheckBinding(nlohmann::json const& reply)const
        {
            if(!reply.is_object()||reply.at("RuntimeEpoch")!=EpochValue||reply.at("OperationNonce")!=NonceValue||
                reply.at("Token")!=TokenValue)throw std::runtime_error("The guest checkpoint lease identity changed");
        }
        static std::chrono::milliseconds Remaining(nlohmann::json const& reply)
        {
            auto const& value=reply.at("LeaseMilliseconds");
            if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.get<std::int64_t>()<1000)||
                value.get<std::uint64_t>()<1000||value.get<std::uint64_t>()>15000)
                throw std::runtime_error("The guest checkpoint lease budget is invalid");
            return std::chrono::milliseconds(value.get<std::uint64_t>());
        }
    public:
        CheckpointGuestLease(std::string epoch,std::string nonce,std::string kind="LinuxFilesystemFreeze")
            :EpochValue(std::move(epoch)),NonceValue(std::move(nonce)),KindValue(std::move(kind))
        {
            std::string digits;
            if(EpochValue.size()!=36)throw std::invalid_argument("A canonical runtime epoch is required");
            for(size_t i=0;i<EpochValue.size();++i)
            {if(i==8||i==13||i==18||i==23){if(EpochValue[i]!='-')throw std::invalid_argument("Invalid runtime epoch");}else digits+=EpochValue[i];}
            if(!Hex(digits,32)||digits==std::string(32,'0')||!Hex(NonceValue,64)||
                (KindValue!="LinuxFilesystemFreeze"&&KindValue!="WindowsVssFreeze"))
                throw std::invalid_argument("A nonzero canonical runtime epoch and operation nonce are required");
        }
        nlohmann::json FreezeSettings()const{return {{"RuntimeEpoch",EpochValue},{"OperationNonce",NonceValue}};}
        nlohmann::json ThawSettings()const
        {
            if(TokenValue.empty())throw std::logic_error("There is no confirmed freeze token");
            auto settings=FreezeSettings();settings["Token"]=TokenValue;return settings;
        }
        void AcceptFreeze(nlohmann::json const& reply,Clock::time_point replyObserved)
        {
            if(!TokenValue.empty())throw std::logic_error("A freeze lease object cannot be reused");
            Confirmed=false;StatusConfirmed=false;
            if(!reply.is_object()||!reply.at("Frozen").is_boolean()||!reply.at("Frozen").get<bool>()||
                reply.at("RuntimeEpoch")!=EpochValue||reply.at("OperationNonce")!=NonceValue||reply.at("Kind")!=KindValue)
                throw std::runtime_error("The guest did not confirm this checkpoint freeze");
            auto token=reply.at("Token").get<std::string>();if(!Hex(token,64))throw std::runtime_error("Invalid guest checkpoint token");
            // Retain the validated identity for finally-thaw even when the
            // response consumed too much of the guest's lease budget.
            TokenValue=std::move(token);
            // VSS writer preparation may precede its short freeze window by
            // many seconds. The subsequent required Status round trip supplies
            // the conservative call-start deadline used for the actual cut.
            auto deadline=replyObserved+Remaining(reply);
            if(deadline<=Clock::now()+std::chrono::milliseconds(500))throw std::runtime_error("Guest freeze expired before host confirmation");
            Expires=deadline;Confirmed=true;
        }
        void AcceptActiveStatus(nlohmann::json const& reply,Clock::time_point callStarted)
        {
            if(!Confirmed)throw std::logic_error("There is no confirmed freeze lease");
            CheckBinding(reply);
            if(!reply.at("Frozen").is_boolean()||!reply.at("Frozen").get<bool>())
            {Confirmed=false;throw std::runtime_error("The guest freeze lease is no longer active");}
            // A status request can shorten the conservative deadline. It can
            // never renew a lease or extend a deadline using guest metadata.
            Expires=(std::min)(Expires,callStarted+Remaining(reply));StatusConfirmed=true;RequireCutBudget();
        }
        void RequireCutBudget()const
        {
            if(!Confirmed||!StatusConfirmed||Clock::now()+std::chrono::milliseconds(500)>=Expires)
                throw std::runtime_error("The guest freeze lease has insufficient cut budget");
        }
        void AcceptThaw(nlohmann::json const& reply)
        {
            if(!reply.is_object()||!reply.at("Thawed").is_boolean()||!reply.at("Thawed").get<bool>())
                throw std::runtime_error("Guest thaw has not been confirmed");
            Confirmed=false;
        }
        std::string const& OriginalEpoch()const noexcept{return EpochValue;}
        std::string const& Nonce()const noexcept{return NonceValue;}
        std::string const& Token()const noexcept{return TokenValue;}
    };
}
