// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsProcessManagement.h"
#include "HcsProcessStreams.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <array>

namespace NanaBox
{
    inline winrt::Windows::Foundation::IAsyncAction ShowGuestProcessManager(
        winrt::Windows::UI::Xaml::FrameworkElement anchor,GuestProcessViewOperations operations)
    {
        namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;using Json=nlohmann::json;
        if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||!operations.Bind||!operations.Execute)co_return;
        struct State
        {
            Controls::ContentDialog Dialog;Controls::ComboBox Action,Sessions,Processes,Signal;
            Controls::TextBox Application,Arguments,Directory,User,Environment,Input,Height,Width,Output;
            Controls::CheckBox Console;Controls::TextBlock Note;
            GuestProcessViewOperations Operations;std::string Runtime,LaunchNonce;Json PriorLaunch=nullptr;
            std::map<std::string,std::array<std::uint64_t,3>> Offsets;std::uint32_t NextPage=0;
            bool Closed=false,Busy=false,Chinese=false,Linux=false;
            winrt::hstring Text(wchar_t const* en,wchar_t const* zh)const{return Chinese?zh:en;}
            static std::string Selected(Controls::ComboBox const& box)
            {if(box.SelectedIndex()<0)throw winrt::hresult_invalid_argument(L"Select an item first.");return winrt::to_string(winrt::unbox_value<winrt::hstring>(box.SelectedItem().as<Controls::ComboBoxItem>().Tag()));}
            static std::string Id()
            {GUID id{};winrt::check_hresult(::CoCreateGuid(&id));wchar_t value[40]{};::StringFromGUID2(id,value,40);return CanonicalNativeCheckpointId(winrt::to_string(value));}
            static std::vector<std::string> Lines(winrt::hstring const& text)
            {
                std::vector<std::string> result;auto source=winrt::to_string(text);std::size_t start=0;
                while(start<source.size())
                {auto end=source.find('\n',start);auto line=source.substr(start,end==source.npos?source.npos:end-start);if(!line.empty()&&line.back()=='\r')line.pop_back();result.push_back(std::move(line));if(end==source.npos)break;start=end+1;}
                return result;
            }
            void Form()
            {
                auto action=Selected(Action);bool launch=action=="Launch",write=action=="Write",resize=action=="Resize";
                auto visible=[](bool value){return value?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed;};
                for(auto const& field:{Application,Arguments,Directory,User,Environment})field.Visibility(visible(launch));Console.Visibility(visible(launch));
                Height.Visibility(visible(launch||resize));Width.Visibility(visible(launch||resize));Input.Visibility(visible(write));Signal.Visibility(visible(action=="Signal"));
                Processes.Visibility(visible(action=="InspectExisting"));Sessions.Visibility(visible(action!="List"&&action!="NextPage"&&action!="Launch"&&action!="InspectExisting"));
                Dialog.IsPrimaryButtonEnabled(!Busy&&!Runtime.empty());
            }
            Json Request()
            {
                auto action=Selected(Action);Json request={{"Version",1},{"Action",action},{"ExpectedRuntimeId",Runtime}};
                if(action=="List"||action=="NextPage"){request["Action"]="List";request["Offset"]=action=="List"?0:NextPage;}
                else if(action=="Launch")
                {
                    HcsWorkflows::ProcessLaunch launch;launch.Application=winrt::to_string(Application.Text());launch.Arguments=Lines(Arguments.Text());
                    launch.WorkingDirectory=winrt::to_string(Directory.Text());launch.User=winrt::to_string(User.Text());launch.Console=Console.IsChecked().Value();
                    launch.Height=Dimension(Height);launch.Width=Dimension(Width);
                    for(auto const& line:Lines(Environment.Text()))
                    {
                        auto equals=line.find('=');if(equals==line.npos||!equals||launch.Environment.contains(line.substr(0,equals)))throw winrt::hresult_invalid_argument(L"Use one unique NAME=value environment entry per line.");
                        launch.Environment[line.substr(0,equals)]=line.substr(equals+1);
                    }
                    auto value=launch.Describe();if(LaunchNonce.empty()||PriorLaunch!=value){LaunchNonce=Id();PriorLaunch=value;}
                    request["RequestId"]=LaunchNonce;request["Launch"]=value;
                }
                else if(action=="InspectExisting")
                {auto item=Json::parse(Selected(Processes));request["ProcessId"]=item.at("ProcessId");request["CreateTimestamp"]=item.at("CreateTimestamp");}
                else
                {
                    auto session=Selected(Sessions);request["SessionId"]=session;auto& offsets=Offsets[session];
                    if(action=="Read"){request["StdoutOffset"]=offsets[0];request["StderrOffset"]=offsets[1];}
                    else if(action=="Write"){request["DataBase64"]=HcsWorkflows::EncodeProcessBytes(winrt::to_string(Input.Text()));request["ExpectedInputOffset"]=offsets[2];}
                    else if(action=="Signal")request["Signal"]=Selected(Signal);
                    else if(action=="Resize"){request["Height"]=Dimension(Height);request["Width"]=Dimension(Width);}
                }
                (void)HcsWorkflows::ParseProcessRequest(request);return request;
            }
            static std::uint16_t Dimension(Controls::TextBox const& box)
            {auto text=winrt::to_string(box.Text());if(text.empty()||text.size()>4||text.find_first_not_of("0123456789")!=text.npos)throw winrt::hresult_invalid_argument();auto value=std::stoul(text);if(!value||value>1000)throw winrt::hresult_invalid_argument();return static_cast<std::uint16_t>(value);}
            static void Item(Controls::ComboBox const& box,winrt::hstring const& label,std::string const& tag)
            {Controls::ComboBoxItem item;item.Content(winrt::box_value(label));item.Tag(winrt::box_value(winrt::to_hstring(tag)));box.Items().Append(item);}
            void Fill(Json const& result,Json const& request)
            {
                if(result.contains("Sessions"))
                {
                    auto prior=Sessions.SelectedIndex()>=0?Selected(Sessions):std::string();Sessions.Items().Clear();int selected=-1,index=0;
                    for(auto const& session:result.at("Sessions"))
                    {
                        auto id=session.at("SessionId").get<std::string>();auto pid=session.at("ProcessId").is_null()?"pending":session.at("ProcessId").dump();
                        Item(Sessions,winrt::to_hstring(pid+" · "+id),id);if(id==prior)selected=index;++index;
                    }
                    if(Sessions.Items().Size())Sessions.SelectedIndex(selected>=0?selected:0);
                }
                if(result.contains("Processes"))
                {
                    Processes.Items().Clear();for(auto const& process:result.at("Processes"))
                        if(process.contains("CreateTimestamp"))Item(Processes,winrt::to_hstring(process.at("ProcessId").dump()+" · "+process.value("ImageName",std::string())),process.dump());
                    if(Processes.Items().Size())Processes.SelectedIndex(0);NextPage=result.at("NextOffset").get<std::uint32_t>();
                }
                if(result.contains("Streams"))
                {
                    auto& offsets=Offsets[request.at("SessionId").get<std::string>()];auto const& streams=result.at("Streams");
                    offsets[0]=streams.at("Stdout").at("NextOffset").get<std::uint64_t>();offsets[1]=streams.at("Stderr").at("NextOffset").get<std::uint64_t>();
                    if(streams.contains("Input"))offsets[2]=streams.at("Input").at("AcceptedOffset").get<std::uint64_t>();
                }
                if(result.contains("Input"))Offsets[request.at("SessionId").get<std::string>()][2]=result.at("Input").at("AcceptedOffset").get<std::uint64_t>();
                Output.Text(winrt::to_hstring(result.dump(2)));if(request.at("Action")=="Launch")LaunchNonce.clear();
            }
        };
        auto state=std::make_shared<State>();state->Operations=std::move(operations);state->Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        state->Dialog.Title(winrt::box_value(state->Text(L"Guest processes",L"客体进程")));state->Dialog.XamlRoot(anchor.XamlRoot());
        state->Dialog.PrimaryButtonText(state->Text(L"Run selected action",L"执行所选操作"));state->Dialog.CloseButtonText(state->Text(L"Close",L"关闭"));state->Dialog.IsPrimaryButtonEnabled(false);
        state->Action.Header(winrt::box_value(state->Text(L"Action",L"操作")));
        for(auto const& action:std::vector<std::pair<std::string,std::pair<wchar_t const*,wchar_t const*>>>{{"List",{L"Refresh processes and sessions",L"刷新进程与会话"}},{"NextPage",{L"Next process page",L"下一页进程"}},{"Launch",{L"Launch a guest process",L"启动客体进程"}},{"Read",{L"Read session output",L"读取会话输出"}},{"Write",{L"Send UTF-8 input",L"发送 UTF-8 输入"}},{"Signal",{L"Send signal",L"发送信号"}},{"Resize",{L"Resize console",L"调整控制台大小"}},{"CloseInput",{L"Close input after queued bytes",L"在已排队数据之后关闭输入"}},{"Terminate",{L"Terminate this process",L"终止此进程"}},{"Release",{L"Release host session handles",L"释放宿主会话句柄"}},{"InspectExisting",{L"Inspect selected guest process (read-only)",L"检查所选客体进程（只读）"}}})
            State::Item(state->Action,state->Text(action.second.first,action.second.second),action.first);
        state->Action.SelectedIndex(0);state->Sessions.Header(winrt::box_value(state->Text(L"Owned process session",L"本应用创建的进程会话")));state->Processes.Header(winrt::box_value(state->Text(L"Guest process",L"客体进程")));
        auto field=[](Controls::TextBox const& box,wchar_t const* label,int limit,bool multiline=false){box.Header(winrt::box_value(label));box.MaxLength(limit);box.AcceptsReturn(multiline);box.TextWrapping(Xaml::TextWrapping::Wrap);};
        field(state->Application,L"Guest executable",4096);field(state->Arguments,L"Arguments: one per line; no implicit shell",32768,true);field(state->Directory,L"Guest working directory (optional)",4096);field(state->User,L"Guest user (optional; no password)",1024);field(state->Environment,L"Environment: one NAME=value per line",32768,true);field(state->Input,L"UTF-8 input (newline must be entered explicitly)",8192,true);
        field(state->Height,L"Console height",4);field(state->Width,L"Console width",4);state->Height.Text(L"30");state->Width.Text(L"120");state->Console.Content(winrt::box_value(state->Text(L"Emulate console",L"模拟控制台")));state->Console.IsChecked(true);
        state->Output.IsReadOnly(true);state->Output.AcceptsReturn(true);state->Output.TextWrapping(Xaml::TextWrapping::Wrap);state->Output.MinHeight(180);state->Output.MaxHeight(340);
        state->Note.Text(state->Text(L"Requires the Microsoft guest compute protocol supported by HCS. The NanaBox guest tool alone does not provide it. Executables and arguments run inside the selected guest; no shell is added. Output is bounded binary Base64 with byte offsets. Closing this dialog leaves the runtime and guest processes running. Terminate explicitly ends only the selected owned process; releasing handles may deliver EOF to it.",L"需要 HCS 支持的 Microsoft 客体计算协议；仅安装 NanaBox 客体工具并不提供此能力。程序与参数在所选客体中运行，不会隐式添加 shell。输出以有界 Base64 和字节偏移返回。关闭面板后运行时和客体进程继续运行。终止仅结束所选的本应用进程；释放句柄可能向其发送 EOF。"));state->Note.TextWrapping(Xaml::TextWrapping::Wrap);
        Controls::StackPanel content;content.Spacing(8);content.MinWidth(520);
        for(auto const& element:std::vector<Xaml::UIElement>{state->Note,state->Action,state->Sessions,state->Processes,state->Application,state->Arguments,state->Directory,state->User,state->Environment,state->Console,state->Height,state->Width,state->Input,state->Signal,state->Output})content.Children().Append(element);
        Controls::ScrollViewer scroll;scroll.MaxHeight(680);scroll.Content(content);state->Dialog.Content(scroll);std::weak_ptr<State> weak=state;
        state->Action.SelectionChanged([weak](auto const&,auto const&){if(auto value=weak.lock())value->Form();});
        state->Dialog.PrimaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)->winrt::fire_and_forget
        {
            args.Cancel(true);auto state=weak.lock();if(!state||state->Closed||state->Busy)co_return;auto deferral=args.GetDeferral();auto ui=winrt::apartment_context();state->Busy=true;state->Dialog.IsPrimaryButtonEnabled(false);state->Action.IsEnabled(false);
            winrt::hstring error;
            try
            {
                auto request=state->Request();co_await winrt::resume_background();auto result=state->Operations.Execute(request);
                if(!result.value("Success",false))throw winrt::hresult_error(E_FAIL,winrt::to_hstring(result.value("Message",std::string("Process action failed"))));
                // Rebuild inventory after launch so the returned owned session
                // can be selected without typing an identifier.
                Json catalog=nullptr;
                if(request.at("Action")=="Launch")catalog=state->Operations.Execute({{"Version",1},{"Action","List"},{"ExpectedRuntimeId",state->Runtime}});
                co_await ui;if(!state->Closed){if(!catalog.is_null())state->Fill(catalog,{{"Action","List"}});state->Fill(result,request);}
            }
            catch(winrt::hresult_error const& failure){error=failure.message();}
            catch(std::exception const& failure){error=winrt::to_hstring(failure.what());}
            catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
            co_await ui;if(!state->Closed){if(!error.empty())state->Output.Text(error);state->Busy=false;state->Action.IsEnabled(true);state->Form();}deferral.Complete();
        });
        auto unloaded=anchor.Unloaded(winrt::auto_revoke,[weak](auto const&,auto const&){if(auto value=weak.lock()){value->Closed=true;value->Dialog.Hide();}});
        auto ui=winrt::apartment_context();co_await winrt::resume_background();auto binding=state->Operations.Bind();state->Runtime=CanonicalNativeCheckpointId(binding.at("RuntimeId").get<std::string>());
        auto inventory=state->Operations.Execute({{"Version",1},{"Action","List"},{"ExpectedRuntimeId",state->Runtime}});co_await ui;
        if(state->Closed||!anchor.IsLoaded())co_return;state->Linux=inventory.value("RuntimeOsType",std::string())=="Linux";
        for(auto const& signal:state->Linux?std::vector<std::string>{"SIGHUP","SIGINT","SIGTERM","SIGUSR1","SIGUSR2"}:std::vector<std::string>{"CtrlC","CtrlBreak","CtrlClose","CtrlLogOff","CtrlShutdown"})State::Item(state->Signal,winrt::to_hstring(signal),signal);
        state->Signal.SelectedIndex(0);state->Fill(inventory,{{"Action","List"}});state->Form();co_await state->Dialog.ShowAsync();state->Closed=true;
    }
}
