// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "TargetFiles.h"
#include "../../src/AutomationIO.h"
#include <appmodel.h>
#include <appxpackaging.h>
#include <bcrypt.h>
#include <shlwapi.h>
#include <softpub.h>
#include <wintrust.h>
#include <wrl/client.h>
#include <algorithm>

namespace route::relay {
namespace {
using Microsoft::WRL::ComPtr;
constexpr wchar_t relative[]=L"app\\resources\\skydive\\Skydive.exe";

template<class Read> bool digest(LONGLONG remaining,char (&hex)[65],Read read) {
    BCRYPT_HASH_HANDLE ctx{};
    if(remaining<=0 || BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&ctx,nullptr,0,nullptr,0,0)<0)return false;
    struct Release { BCRYPT_HASH_HANDLE h; ~Release(){BCryptDestroyHash(h);} } release{ctx};
    BYTE block[8192],sum[32];
    while(remaining>0) {
        const auto want=static_cast<DWORD>(std::min<LONGLONG>(remaining,sizeof(block)));
        DWORD n{};
        if(!read(block,want,&n) || n!=want || BCryptHashData(ctx,block,n,0)<0)return false;
        remaining-=n;
    }
    if(BCryptFinishHash(ctx,sum,sizeof(sum),0)<0)return false;
    constexpr char digits[]="0123456789ABCDEF";
    for(size_t i=0;i<sizeof(sum);++i) {
        hex[2*i]=digits[sum[i]>>4];
        hex[2*i+1]=digits[sum[i]&15];
    }
    hex[64]=0;
    return true;
}

// Choose the newest registered main package. Do not fall back to older
// versions if the newest fails any of the remaining checks.
std::wstring newerPackage(UINT64 baseline) {
    if(!baseline)return {};
    PWSTR names[32]{};
    wchar_t text[ARRAYSIZE(names)*(PACKAGE_FULL_NAME_MAX_LENGTH+1)];
    UINT32 count=ARRAYSIZE(names),length=ARRAYSIZE(text);
    if(GetPackagesByPackageFamily(skyFamily,&count,names,&length,text)!=ERROR_SUCCESS ||
       count>ARRAYSIZE(names) || length>ARRAYSIZE(text))return {};
    PCWSTR newest=nullptr;
    for(UINT32 i=0;i<count;++i) {
        alignas(PACKAGE_ID) BYTE buffer[1024];
        UINT32 bytes=sizeof(buffer);
        if(!names[i] || PackageIdFromFullName(names[i],PACKAGE_INFORMATION_BASIC,&bytes,buffer)!=ERROR_SUCCESS ||
           bytes<sizeof(PACKAGE_ID))return {};
        const auto& id=*reinterpret_cast<const PACKAGE_ID*>(buffer);
        if(!id.name || !id.publisherId || !id.resourceId || *id.resourceId ||
           wcscmp(id.name,L"OpenAI.Codex") || wcscmp(id.publisherId,L"2p2nqsd0c76g0") ||
           id.processorArchitecture!=PROCESSOR_ARCHITECTURE_AMD64)continue;
        if(id.version.Version>baseline) { baseline=id.version.Version; newest=names[i]; }
    }
    PackageOrigin origin{};
    if(!newest || GetStagedPackageOrigin(newest,&origin)!=ERROR_SUCCESS || origin!=PackageOrigin_Store)return {};
    return newest;
}

// Check the embedded signature without UI or online certificate retrieval.
// Read the signer of the policy-verified signature, not an arbitrary
// certificate embedded in the image.
bool signedByPublisher(const std::wstring& path,HANDLE file) {
    WINTRUST_FILE_INFO image{};
    image.cbStruct=sizeof(image); image.pcwszFilePath=path.c_str(); image.hFile=file;
    WINTRUST_DATA trust{};
    trust.cbStruct=sizeof(trust); trust.dwUIChoice=WTD_UI_NONE;
    trust.dwUnionChoice=WTD_CHOICE_FILE; trust.pFile=&image;
    trust.dwStateAction=WTD_STATEACTION_VERIFY;
    trust.dwProvFlags=WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;
    GUID policy=WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const auto silent=reinterpret_cast<HWND>(INVALID_HANDLE_VALUE);
    bool valid=false;
    if(WinVerifyTrust(silent,&policy,&trust)==ERROR_SUCCESS) {
        auto data=WTHelperProvDataFromStateData(trust.hWVTStateData);
        auto signer=data ? WTHelperGetProvSignerFromChain(data,0,FALSE,0) : nullptr;
        if(signer && signer->csCertChain && signer->pasCertChain && signer->pasCertChain[0].pCert) {
            wchar_t org[128]{};
            char oid[]=szOID_ORGANIZATION_NAME;
            valid=CertGetNameStringW(signer->pasCertChain[0].pCert,CERT_NAME_ATTR_TYPE,0,oid,org,ARRAYSIZE(org))>1 &&
                  !wcscmp(org,L"OpenAI OpCo, LLC");
        }
    }
    trust.dwStateAction=WTD_STATEACTION_CLOSE;
    WinVerifyTrust(silent,&policy,&trust);
    return valid;
}

bool verifiedBlockMap(const std::wstring& root,StoreImage& image) {
    const auto sig=root+L"\\AppxSignature.p7x",map=root+L"\\AppxBlockMap.xml";
    automation::CheckPlainPath(sig);
    automation::CheckPlainPath(map);
    if(FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)))return false;
    struct Uninitialize {~Uninitialize(){CoUninitialize();}} uninitialize;
    ComPtr<IAppxFactory> factory;
    ComPtr<IStream> blocks,file;
    ComPtr<IAppxBlockMapReader> reader;
    ComPtr<IAppxBlockMapFile> entry;
    const DWORD flags=STGM_READ|STGM_SHARE_DENY_WRITE;
    STATSTG info{};
    UINT64 bytes=0;
    BOOL valid=FALSE;
    if(FAILED(CoCreateInstance(__uuidof(AppxFactory),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
       FAILED(SHCreateStreamOnFileEx(map.c_str(),flags,0,FALSE,nullptr,&blocks)) ||
       FAILED(blocks->Stat(&info,STATFLAG_NONAME)) || info.cbSize.QuadPart>32*1024*1024 ||
       FAILED(factory->CreateValidatedBlockMapReader(blocks.Get(),sig.c_str(),&reader)) ||
       FAILED(reader->GetFile(relative,&entry)) || FAILED(entry->GetUncompressedSize(&bytes)) ||
       bytes!=static_cast<UINT64>(image.size) ||
       FAILED(SHCreateStreamOnFileEx(image.path.c_str(),flags,0,FALSE,nullptr,&file)) ||
       FAILED(entry->ValidateFileHash(file.Get(),&valid)) || !valid ||
       FAILED(file->Seek({},STREAM_SEEK_SET,nullptr)))return false;
    // Derive the session pin from the same stream checked by Windows.
    return digest(image.size,image.hash,[&](BYTE* data,DWORD n,DWORD* actual){
        return file->Read(data,n,actual)==S_OK;
    });
}
} // namespace

Match matchFile(HANDLE file,LONGLONG expected,const char* hex) {
    LARGE_INTEGER length{};
    if(!file || file==INVALID_HANDLE_VALUE || !GetFileSizeEx(file,&length))return Match::Unavailable;
    if(length.QuadPart!=expected || expected<=0)return Match::Different;
    char actual[65];
    if(!digest(expected,actual,[&](BYTE* data,DWORD n,DWORD* count){
        return ReadFile(file,data,n,count,nullptr)!=FALSE;
    }))return Match::Unavailable;
    return !memcmp(actual,hex,64) ? Match::Exact : Match::Different;
}

StoreImage updatedSkydive(UINT64 baseline,LONGLONG knownSize,const char (&knownHash)[65]) noexcept {
    try {
        StoreImage image;
        image.package=newerPackage(baseline);
        wchar_t root[2048];
        UINT32 capacity=ARRAYSIZE(root);
        if(image.package.empty() || GetPackagePathByFullName(image.package.c_str(),&capacity,root)!=ERROR_SUCCESS)return {};
        image.path=std::wstring(root)+L"\\"+relative;
        automation::CheckPlainPath(image.path);
        automation::Handle lock(CreateFileW(image.path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
                                            OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        LARGE_INTEGER size{};
        if(!lock || !GetFileSizeEx(lock.value,&size) || size.QuadPart<=0 || size.QuadPart>256*1024*1024)return {};
        image.size=size.QuadPart;
        // The desktop package can change without changing Skydive. In that
        // case the existing exact pin still applies. Never mint a new pin
        // from this check. The dispatcher reopens and hashes the live image.
        if(image.size==knownSize) {
            const auto match=matchFile(lock.value,knownSize,knownHash);
            if(match!=Match::Different || !SetFilePointerEx(lock.value,{},nullptr,FILE_BEGIN))return {};
        }
        if(!signedByPublisher(image.path,lock.value) || !verifiedBlockMap(root,image))return {};
        return image;
    } catch(...) { return {}; }
}
} // namespace route::relay
