// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <vector>

namespace NanaBox::HcsWorkflows
{
    inline void Text(std::string const& value,std::size_t limit,bool empty=true)
    {if((!empty&&value.empty())||value.size()>limit||value.find('\0')!=value.npos)throw std::invalid_argument("Invalid guest process text field");}
    inline std::uint64_t Number(nlohmann::json const& value,std::uint64_t maximum)
    {
        if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.get<std::int64_t>()<0)||value.get<std::uint64_t>()>maximum)
            throw std::invalid_argument("Guest process number exceeds its bound");return value.get<std::uint64_t>();
    }
    inline std::string QuoteWindowsArgument(std::string const& value)
    {
        Text(value,32768);std::string result="\"";std::size_t slashes=0;
        for(auto ch:value)
        {
            if(ch=='\\'){++slashes;continue;}
            if(ch=='\"'){result.append(slashes*2+1,'\\');result+='\"';slashes=0;continue;}
            result.append(slashes,'\\');slashes=0;result+=ch;
        }
        result.append(slashes*2,'\\');result+='\"';return result;
    }
    struct ProcessLaunch
    {
        std::string Application,WorkingDirectory,User;
        std::vector<std::string> Arguments;
        nlohmann::json Environment=nlohmann::json::object();
        bool Console=true;std::uint16_t Height=30,Width=120;
        static ProcessLaunch Parse(nlohmann::json const& value)
        {
            if(!value.is_object()||value.dump().size()>49152)throw std::invalid_argument("Guest process launch parameters exceed their bound");
            std::set<std::string> allowed{"Application","Arguments","WorkingDirectory","User","Environment","Console","Height","Width"};
            for(auto const& [key,item]:value.items())if(!allowed.count(key))throw std::invalid_argument("Unknown guest process launch field");
            ProcessLaunch result;result.Application=value.at("Application").get<std::string>();Text(result.Application,4096,false);
            result.WorkingDirectory=value.value("WorkingDirectory",std::string());result.User=value.value("User",std::string());Text(result.WorkingDirectory,4096);Text(result.User,1024);
            auto arguments=value.value("Arguments",nlohmann::json::array());if(!arguments.is_array()||arguments.size()>256)throw std::invalid_argument("Too many guest process arguments");
            std::size_t total=result.Application.size();
            for(auto const& item:arguments)
            {auto argument=item.get<std::string>();Text(argument,16384);total+=argument.size()+1;if(total>32768)throw std::invalid_argument("Guest command exceeds its bound");result.Arguments.emplace_back(std::move(argument));}
            result.Environment=value.value("Environment",nlohmann::json::object());if(!result.Environment.is_object()||result.Environment.size()>256)throw std::invalid_argument("Invalid guest process environment");
            for(auto const& [key,item]:result.Environment.items())
            {Text(key,256,false);if(key.find('=')!=key.npos)throw std::invalid_argument("An environment name cannot contain equals");Text(item.get<std::string>(),16384);}
            if(value.contains("Console")){if(!value.at("Console").is_boolean())throw std::invalid_argument("Console selection must be Boolean");result.Console=value.at("Console").get<bool>();}
            if(value.contains("Height"))result.Height=static_cast<std::uint16_t>(Number(value.at("Height"),1000));
            if(value.contains("Width"))result.Width=static_cast<std::uint16_t>(Number(value.at("Width"),1000));
            if(!result.Height||!result.Width)throw std::invalid_argument("Guest console dimensions must be nonzero");return result;
        }
        nlohmann::json Describe()const
        {return {{"Application",Application},{"Arguments",Arguments},{"WorkingDirectory",WorkingDirectory},{"User",User},{"Environment",Environment},{"Console",Console},{"Height",Height},{"Width",Width}};}
        nlohmann::json Native(bool linux)const
        {
            auto validated=Parse(Describe());(void)validated;
            nlohmann::json result={{"ApplicationName",Application},{"WorkingDirectory",WorkingDirectory},{"User",User},{"Environment",Environment},
                {"EmulateConsole",Console},{"CreateStdInPipe",true},{"CreateStdOutPipe",true},{"CreateStdErrPipe",!Console}};
            if(linux)
            {auto arguments=Arguments;arguments.insert(arguments.begin(),Application);result["CommandArgs"]=std::move(arguments);}
            else
            {
                std::set<std::wstring> environmentNames;
                for(auto const& [key,value]:Environment.items())
                {
                    auto name=std::wstring(winrt::to_hstring(key).c_str());
                    if(!name.empty())::CharUpperBuffW(name.data(),static_cast<DWORD>(name.size()));
                    if(!environmentNames.emplace(std::move(name)).second)throw std::invalid_argument("Windows environment names must be unique without regard to case");
                }
                auto command=QuoteWindowsArgument(Application);for(auto const& argument:Arguments)command+=' '+QuoteWindowsArgument(argument);
                if(command.size()>32768)throw std::invalid_argument("Quoted guest command exceeds its bound");result["CommandLine"]=std::move(command);
            }
            if(Console)result["ConsoleSize"]=nlohmann::json::array({Height,Width});return result;
        }
    };
    enum class ProcessAction { List,Launch,Read,Write,Signal,Terminate,CloseInput,Resize,Release,InspectExisting };
    struct ProcessRequest
    {
        ProcessAction Action=ProcessAction::List;std::string RuntimeId,Session,RequestId,Data,Signal,CreateTimestamp;
        ProcessLaunch Launch;std::uint64_t StdoutOffset=0,StderrOffset=0,InputOffset=0;std::uint32_t ProcessId=0,Offset=0;
        std::uint16_t Height=30,Width=120;
    };
    inline ProcessRequest ParseProcessRequest(nlohmann::json const& value)
    {
        if(!value.is_object()||value.dump().size()>65536||!value.at("Version").is_number_integer()||value.at("Version")!=1)throw std::invalid_argument("Invalid owned process request");
        ProcessRequest result;result.RuntimeId=CanonicalNativeCheckpointId(value.at("ExpectedRuntimeId").get<std::string>());
        auto action=value.at("Action").get<std::string>();std::set<std::string> allowed{"Version","Action","ExpectedRuntimeId"};
        if(action=="List")
        {allowed.emplace("Offset");if(value.contains("Offset"))result.Offset=static_cast<std::uint32_t>(Number(value.at("Offset"),4096));}
        else if(action=="Launch")
        {
            result.Action=ProcessAction::Launch;allowed.emplace("RequestId");allowed.emplace("Launch");
            result.RequestId=CanonicalNativeCheckpointId(value.at("RequestId").get<std::string>());result.Launch=ProcessLaunch::Parse(value.at("Launch"));
        }
        else if(action=="InspectExisting")
        {
            result.Action=ProcessAction::InspectExisting;allowed.emplace("ProcessId");allowed.emplace("CreateTimestamp");
            result.ProcessId=static_cast<std::uint32_t>(Number(value.at("ProcessId"),UINT32_MAX));if(!result.ProcessId)throw std::invalid_argument("Select a process from the current guest inventory");
            result.CreateTimestamp=value.at("CreateTimestamp").get<std::string>();Text(result.CreateTimestamp,128,false);
        }
        else
        {
            allowed.emplace("SessionId");result.Session=CanonicalNativeCheckpointId(value.at("SessionId").get<std::string>());
            if(action=="Read")
            {
                result.Action=ProcessAction::Read;allowed.emplace("StdoutOffset");allowed.emplace("StderrOffset");
                result.StdoutOffset=Number(value.at("StdoutOffset"),UINT64_MAX);result.StderrOffset=Number(value.at("StderrOffset"),UINT64_MAX);
            }
            else if(action=="Write")
            {result.Action=ProcessAction::Write;allowed.emplace("DataBase64");allowed.emplace("ExpectedInputOffset");result.Data=value.at("DataBase64").get<std::string>();Text(result.Data,22000,false);result.InputOffset=Number(value.at("ExpectedInputOffset"),UINT64_MAX);}
            else if(action=="Signal")
            {
                result.Action=ProcessAction::Signal;allowed.emplace("Signal");result.Signal=value.at("Signal").get<std::string>();
                static std::set<std::string> const known{"CtrlC","CtrlBreak","CtrlClose","CtrlLogOff","CtrlShutdown","SIGHUP","SIGINT","SIGTERM","SIGUSR1","SIGUSR2"};
                if(!known.count(result.Signal))throw std::invalid_argument("Select a supported guest process signal");
            }
            else if(action=="Terminate")result.Action=ProcessAction::Terminate;
            else if(action=="CloseInput")result.Action=ProcessAction::CloseInput;
            else if(action=="Release")result.Action=ProcessAction::Release;
            else if(action=="Resize")
            {result.Action=ProcessAction::Resize;allowed.emplace("Height");allowed.emplace("Width");result.Height=static_cast<std::uint16_t>(Number(value.at("Height"),1000));result.Width=static_cast<std::uint16_t>(Number(value.at("Width"),1000));if(!result.Height||!result.Width)throw std::invalid_argument("Console dimensions must be nonzero");}
            else throw std::invalid_argument("Unsupported owned guest process action");
        }
        for(auto const& [key,item]:value.items())if(!allowed.count(key))throw std::invalid_argument("Unknown owned process request field");return result;
    }
}
