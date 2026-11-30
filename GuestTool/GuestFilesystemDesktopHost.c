// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// Deliberately separate from XAML, RPC, COM and WinFsp loader initialization.
#define WIN32_LEAN_AND_MEAN
#include "GuestFilesystemDesktopProtocol.h"
#include <tlhelp32.h>
#include <stdlib.h>

static BOOL SystemContext(void)
{
    HANDLE token=NULL, effective=NULL;
    union {TOKEN_USER Alignment;BYTE Bytes[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE];} user;
    DWORD bytes=0,session=MAXDWORD;
    BOOL valid=FALSE;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return FALSE;
    if(GetTokenInformation(token,TokenUser,user.Bytes,sizeof(user),&bytes)&&
        IsWellKnownSid(((TOKEN_USER*)user.Bytes)->User.Sid,WinLocalSystemSid)&&
        ProcessIdToSessionId(GetCurrentProcessId(),&session)&&session==0)valid=TRUE;
    CloseHandle(token);
    if(OpenThreadToken(GetCurrentThread(),TOKEN_QUERY,TRUE,&effective))
    {CloseHandle(effective);return FALSE;}
    return valid&&GetLastError()==ERROR_NO_TOKEN;
}

static DWORD SingleThread(HANDLE parent,HANDLE stop)
{
    ULONGLONG deadline=GetTickCount64()+45000;
    HANDLE events[2]={parent,stop};
    for(;;)
    {
        DWORD wait=WaitForMultipleObjects(2,events,FALSE,0),count=0,error;
        HANDLE snapshot;
        THREADENTRY32 entry;
        if(wait!=WAIT_TIMEOUT)return wait==WAIT_FAILED?GetLastError():ERROR_CANCELLED;
        snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
        if(snapshot==INVALID_HANDLE_VALUE)return GetLastError();
        ZeroMemory(&entry,sizeof(entry));entry.dwSize=sizeof(entry);
        if(!Thread32First(snapshot,&entry)){error=GetLastError();CloseHandle(snapshot);return error;}
        do {if(entry.th32OwnerProcessID==GetCurrentProcessId())++count;}while(Thread32Next(snapshot,&entry));
        error=GetLastError();CloseHandle(snapshot);
        if(error!=ERROR_NO_MORE_FILES)return error;
        if(count==1)
        {
            wait=WaitForMultipleObjects(2,events,FALSE,0);
            return wait==WAIT_TIMEOUT?ERROR_SUCCESS:wait==WAIT_FAILED?GetLastError():ERROR_CANCELLED;
        }
        if(GetTickCount64()>=deadline)return ERROR_BUSY;
        wait=WaitForMultipleObjects(2,events,FALSE,100);
        if(wait!=WAIT_TIMEOUT)return wait==WAIT_FAILED?GetLastError():ERROR_CANCELLED;
    }
}

static BOOL ValidDescriptor(void* value,DWORD bytes)
{
    SECURITY_DESCRIPTOR_CONTROL control=0;DWORD revision=0;
    BOOL present=FALSE,defaulted=FALSE;PACL acl=NULL;PSID owner=NULL;
    return bytes>=SECURITY_DESCRIPTOR_MIN_LENGTH&&bytes<=NBGFS_DESKTOP_SD_BYTES&&
        IsValidSecurityDescriptor(value)&&GetSecurityDescriptorLength(value)==bytes&&
        GetSecurityDescriptorControl(value,&control,&revision)&&(control&SE_SELF_RELATIVE)&&(control&SE_DACL_PROTECTED)&&
        GetSecurityDescriptorOwner(value,&owner,&defaulted)&&owner&&IsWellKnownSid(owner,WinLocalSystemSid)&&
        GetSecurityDescriptorDacl(value,&present,&acl,&defaulted)&&present&&acl&&IsValidAcl(acl);
}

static DWORD CreateObjects(NBGFS_DESKTOP_SETUP* request,HANDLE parent,HANDLE stop,
    HWINSTA* station,HDESK* desktop)
{
    static const WCHAR prefix[]=L"NanaBox.GuestFiles.";
    SIZE_T i;DWORD error;HWINSTA previous;HDESK previousDesktop;
    SECURITY_ATTRIBUTES stationAttributes,desktopAttributes;
    if(request->Magic!=NBGFS_DESKTOP_MAGIC||request->Size!=sizeof(*request))return ERROR_INVALID_DATA;
    for(i=0;i<ARRAYSIZE(prefix)-1;++i)if(request->Name[i]!=prefix[i])return ERROR_INVALID_NAME;
    for(;i<ARRAYSIZE(request->Name);++i)
    {
        WCHAR c=request->Name[i];
        if(!c)break;
        if(!((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||(c>=L'0'&&c<=L'9')||c==L'-'||c==L'{'||c==L'}'))return ERROR_INVALID_NAME;
    }
    if(i==ARRAYSIZE(request->Name)||i==ARRAYSIZE(prefix)-1)return ERROR_INVALID_NAME;
    if(!ValidDescriptor(request->StationSecurity,request->StationBytes)||
        !ValidDescriptor(request->DesktopSecurity,request->DesktopBytes))return ERROR_INVALID_SECURITY_DESCR;
    previous=GetProcessWindowStation();if(!previous)return ERROR_INVALID_HANDLE;
    previousDesktop=GetThreadDesktop(GetCurrentThreadId());if(!previousDesktop)return ERROR_INVALID_HANDLE;
    stationAttributes.nLength=sizeof(stationAttributes);stationAttributes.lpSecurityDescriptor=request->StationSecurity;stationAttributes.bInheritHandle=FALSE;
    desktopAttributes.nLength=sizeof(desktopAttributes);desktopAttributes.lpSecurityDescriptor=request->DesktopSecurity;desktopAttributes.bInheritHandle=FALSE;
    *station=CreateWindowStationW(request->Name,CWF_CREATE_ONLY,WINSTA_ALL_ACCESS|READ_CONTROL,&stationAttributes);
    if(!*station)return GetLastError();
    error=SingleThread(parent,stop);if(error)return error;
    if(!SetProcessWindowStation(*station))return GetLastError();
    *desktop=CreateDesktopW(L"Default",NULL,NULL,0,0x01ff|READ_CONTROL,&desktopAttributes);
    error=*desktop?ERROR_SUCCESS:GetLastError();
    if(!SetProcessWindowStation(previous))return GetLastError();
    // CreateDesktop can assign its new desktop to this SYSTEM thread. Restore
    // that association as well; the holder must not run on the decoder's desk.
    if(GetThreadDesktop(GetCurrentThreadId())!=previousDesktop&&!SetThreadDesktop(previousDesktop))return GetLastError();
    return error;
}

static HANDLE ParseHandle(WCHAR const* text)
{
    WCHAR* end=NULL;unsigned __int64 number;
    if(!text||!*text||*text==L'-'||*text==L'+')return NULL;
    number=_wcstoui64(text,&end,10);
    if(!end||*end||!number||number==(unsigned __int64)(ULONG_PTR)INVALID_HANDLE_VALUE||
        number!=(unsigned __int64)(ULONG_PTR)number)return NULL;
    return (HANDLE)(ULONG_PTR)number;
}

int wmain(int argc,WCHAR** argv)
{
    HANDLE section,ready,stop,parent,events[2];
    NBGFS_DESKTOP_SETUP* request;HWINSTA station=NULL;HDESK desktop=NULL;DWORD result;
    // No ordinary user may drive this setup executable, even with crafted
    // inherited handles. It never reads a named pipe or an on-disk request.
    if(!SystemContext())return ERROR_ACCESS_DENIED;
    if(argc!=6||lstrcmpW(argv[1],L"--decoder-desktop-setup"))return ERROR_INVALID_PARAMETER;
    section=ParseHandle(argv[2]);ready=ParseHandle(argv[3]);stop=ParseHandle(argv[4]);parent=ParseHandle(argv[5]);
    if(!section||!ready||!stop||!parent)return ERROR_INVALID_HANDLE;
    request=(NBGFS_DESKTOP_SETUP*)MapViewOfFile(section,FILE_MAP_READ|FILE_MAP_WRITE,0,0,sizeof(*request));
    if(!request)return (int)GetLastError();
    result=CreateObjects(request,parent,stop,&station,&desktop);
    InterlockedExchange(&request->Result,(LONG)result);
    if(!SetEvent(ready))result=GetLastError();
    UnmapViewOfFile(request);CloseHandle(section);CloseHandle(ready);
    if(result==ERROR_SUCCESS)
    {
        events[0]=parent;events[1]=stop;
        if(WaitForMultipleObjects(2,events,FALSE,INFINITE)==WAIT_FAILED)result=GetLastError();
    }
    if(desktop)CloseDesktop(desktop);
    if(station)CloseWindowStation(station);
    CloseHandle(parent);CloseHandle(stop);
    return (int)result;
}
