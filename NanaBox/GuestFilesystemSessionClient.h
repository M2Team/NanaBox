// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include <wrl/client.h>
#include <oleauto.h>
#pragma comment(lib,"oleaut32.lib")
#pragma comment(lib,"ole32.lib")

namespace NanaBox
{
    inline nlohmann::json ExecuteGuestFilesystemSessionAction(nlohmann::json const& request)
    {
        using namespace Microsoft::WRL;
        auto initialized=::CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        if(initialized!=RPC_E_CHANGED_MODE)winrt::check_hresult(initialized);
        struct Apartment{bool Owned;~Apartment(){if(Owned)::CoUninitialize();}} apartment{SUCCEEDED(initialized)};
        ComPtr<IDispatch> server;
        winrt::check_hresult(::CoCreateInstance(GuestFilesystemSession::ClassId,nullptr,
            CLSCTX_LOCAL_SERVER|CLSCTX_DISABLE_AAA|CLSCTX_NO_CUSTOM_MARSHAL,IID_PPV_ARGS(&server)));
        winrt::check_hresult(::CoSetProxyBlanket(server.Get(),RPC_C_AUTHN_WINNT,RPC_C_AUTHZ_NONE,nullptr,
            RPC_C_AUTHN_LEVEL_PKT_PRIVACY,RPC_C_IMP_LEVEL_IDENTIFY,nullptr,EOAC_NONE));
        auto body=winrt::to_hstring(request.dump());if(body.size()>4096)throw winrt::hresult_invalid_argument();
        struct Variant
        {
            VARIANT Value{};~Variant(){::VariantClear(&Value);}
        } input,output;
        input.Value.vt=VT_BSTR;input.Value.bstrVal=::SysAllocStringLen(body.data(),body.size());winrt::check_pointer(input.Value.bstrVal);
        DISPPARAMS arguments{&input.Value,nullptr,1,0};
        winrt::check_hresult(server->Invoke(1,IID_NULL,LOCALE_INVARIANT,DISPATCH_METHOD,&arguments,&output.Value,nullptr,nullptr));
        if(output.Value.vt!=VT_BSTR||!output.Value.bstrVal||::SysStringLen(output.Value.bstrVal)>1024*1024)
            throw winrt::hresult_error(E_UNEXPECTED,L"The desktop filesystem session returned an invalid response.");
        auto result=nlohmann::json::parse(winrt::to_string(std::wstring_view(output.Value.bstrVal,::SysStringLen(output.Value.bstrVal))));
        if(!result.is_object()||result.at("Version")!=1||!result.at("Success").is_boolean())
            throw winrt::hresult_error(E_UNEXPECTED,L"The desktop filesystem session returned an invalid response.");
        if(!result.at("Success").get<bool>())
            throw winrt::hresult_error(E_FAIL,winrt::to_hstring(result.value("Error",std::string("The desktop filesystem operation failed"))));
        return result;
    }
}
