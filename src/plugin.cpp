#define NOMINMAX
#include <windows.h>
#include <ProToolkit.h>
#include <ProMdl.h>
#include <ProNotify.h>
#include <ProFeature.h>
#include <ProSolid.h>
#include <ProParameter.h>
#include <ProFamtable.h>
#include <ProFaminstance.h>
#include <ProUtil.h>
#include <ProWindows.h>
#include <filesystem>
#include <deque>
#include <algorithm>
#include <fstream>
#include <string>
#include <stdexcept>
#include <vector>
namespace fs = std::filesystem;
namespace {
constexpr UINT_PTR editDispatch = 91;
constexpr wchar_t windowClass[] = L"CreoEditBackupDispatch_v1";
HWND window{};
HINSTANCE module{};
bool copying{};
std::vector<ProNotifyType> registered;
struct Work {
    ProMdl model;
    ProMdlName name;
    ProMdlfileType type;
    fs::path work;
    bool newlyCreated{};
    unsigned attempts{};
    ULONGLONG due{};
};
std::deque<Work> pending;

void log(const std::wstring& message) noexcept {
    try {
        wchar_t local[MAX_PATH]{};
        if(!GetEnvironmentVariableW(L"LOCALAPPDATA",local,MAX_PATH)) return;
        auto folder=fs::path(local)/L"CreoEditBackup";
        fs::create_directories(folder);
        std::wofstream out(folder/L"status.log",std::ios::app);
        out.imbue(std::locale(""));
        SYSTEMTIME t{};GetLocalTime(&t);
        out<<t.wYear<<L"-"<<t.wMonth<<L"-"<<t.wDay<<L" "<<t.wHour<<L":"<<t.wMinute<<L":"<<t.wSecond<<L" "<<message<<L"\n";
    }catch(...){}
}
void require(ProError e,const char* op){
    if(e!=PRO_TK_NO_ERROR)throw std::runtime_error(std::string(op)+" "+std::to_string(e));
}
void setDirectory(const fs::path& dir){
    ProPath value{};
    if(dir.native().size()>=_countof(value))throw std::runtime_error("directory too long");
    wcscpy_s(value,dir.c_str());
    require(ProDirectoryChange(value),"set working directory");
}
fs::path getDirectory(){
    ProPath value{};require(ProDirectoryCurrentGet(value),"get working directory");return value;
}
std::wstring lower(std::wstring s){ for(auto& c:s)c=towlower(c);return s; }
fs::path backupFolder(const Work& job){
    auto back=job.work/L"back";
    ProPath origin{};
    if(ProMdlDirectoryPathGet(job.model,origin)==0 && *origin){
        auto source=fs::path(origin).lexically_normal();
        if(lower(source.native())!=lower(job.work.lexically_normal().native())){
            unsigned long long hash=14695981039346656037ull;
            for(wchar_t c:lower(source.native())){hash^=c;hash*=1099511628211ull;}
            back/=L"source-"+std::to_wstring(hash);
        }
    }
    return back;
}
struct Stage {
    fs::path path;
    ~Stage(){std::error_code ec;fs::remove_all(path,ec);}
};
struct SwitchDir {
    fs::path previous;
    bool active=true;
    void restore(){if(active){setDirectory(previous);active=false;}}
    ~SwitchDir(){if(active)try{restore();}catch(...){log(L"ERROR restoring working directory: "+previous.wstring());}}
};
bool familyMember(ProMdl model){
    ProMdl generic{};auto e=ProFaminstanceGenericGet(model,1,&generic);
    if(e!=PRO_TK_E_NOT_FOUND)return true;
    ProFamtable table{};
    if(ProFamtableInit(model,&table)!=0)return false;
    e=ProFamtableCheck(&table);return e!=PRO_TK_EMPTY && e!=PRO_TK_E_NOT_FOUND;
}
void snapshot(Work& job,ProMdl& copy,bool changedOnly=true){
    ProMdl current{};
    if(ProMdlnameInit(job.name,job.type,&current)!=0 || (job.model && current!=job.model))return;
    job.model=current;
    ProBoolean modified{};
    require(ProMdlModificationVerify(current,&modified),"check modification");
    if(changedOnly && !job.newlyCreated && !modified)return;
    if(familyMember(current))throw std::runtime_error("family table or unsupported generic relationship");
    auto back=backupFolder(job);
    fs::create_directories(back);
    auto ext=job.type==PRO_MDLFILE_PART?L".prt":L".asm";
    auto target=back/(lower(job.name)+ext+L".bak");
    GUID guid{};if(FAILED(CoCreateGuid(&guid)))throw std::runtime_error("unique stage name");
    wchar_t serial[40]{};StringFromGUID2(guid,serial,40);
    std::wstring token(serial+1,32);token.erase(std::remove(token.begin(),token.end(),L'-'),token.end());
    auto alias=L"eb_"+token.substr(0,12);
    auto stagePath=back/(L".pending-"+token);
    if(!fs::create_directory(stagePath)) throw std::runtime_error("cannot create stage");
    Stage stage{stagePath};
    SwitchDir cwd{getDirectory()};
    setDirectory(stage.path);
    ProMdlName tempName{};wcscpy_s(tempName,alias.c_str());
    require(ProMdlnameCopy(current,tempName,&copy),"save in-memory copy");
    cwd.restore();
    const auto filename=lower(alias+ext);
    fs::path written;
    for(const auto& file:fs::directory_iterator(stage.path)){
        auto n=lower(file.path().filename().wstring());
        auto suffix=n.substr((std::min)(n.size(),filename.size()));
        if(n==filename || (n.rfind(filename+L".",0)==0 && suffix.size()>1 && suffix.find_first_not_of(L"0123456789",1)==std::wstring::npos)){
            if(!written.empty())throw std::runtime_error("multiple candidate snapshots");
            written=file.path();
        }
    }
    if(written.empty())throw std::runtime_error("Creo copy missing from staging directory");
    if(!fs::file_size(written))throw std::runtime_error("Creo copy is zero bytes");
    if(!MoveFileExW(written.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("publish backup "+std::to_string(GetLastError()));
}
void schedule(){
    if(pending.empty() || !window)return;
    auto earliest=std::min_element(pending.begin(),pending.end(),[](const Work& a,const Work& b){return a.due<b.due;})->due;
    auto now=GetTickCount64();
    if(!SetTimer(window,editDispatch,static_cast<UINT>(earliest>now?earliest-now:1),nullptr))log(L"Could not schedule edit backup");
}
void dispatch(){
    if(copying || pending.empty())return;
    auto ready=std::find_if(pending.begin(),pending.end(),[](const Work& w){return w.due<=GetTickCount64();});
    if(ready==pending.end()){schedule();return;}
    copying=true;
    Work job=std::move(*ready);pending.erase(ready);
    ProMdl copy{};
    try{snapshot(job,copy);}
    catch(const std::exception& ex){
        auto s=std::string(ex.what());
        if(s.rfind("save in-memory copy ",0)==0 && job.attempts<3){
            const unsigned delays[]={300,900,2200};
            job.due=GetTickCount64()+delays[job.attempts++];
            pending.push_back(job);
        }else log(std::wstring(job.name)+L": "+std::wstring(s.begin(),s.end()));
    }
    schedule();
    if(copy)ProMdlErase(copy);
    copying=false;
}
LRESULT CALLBACK procedure(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_TIMER && w==editDispatch){KillTimer(h,editDispatch);try{dispatch();}catch(...){copying=false;log(L"dispatch failed");schedule();}return 0;}
    return DefWindowProcW(h,m,w,l);
}
void enqueue(Work job){
    job.work=getDirectory();
    job.due=GetTickCount64()+100;
    auto same=[&](const Work& x){return x.type==job.type && x.work==job.work && _wcsicmp(x.name,job.name)==0;};
    auto existing=std::find_if(pending.begin(),pending.end(),same);
    if(existing==pending.end())pending.push_back(job);
    else {
        existing->newlyCreated|=job.newlyCreated;
        if(job.model)existing->model=job.model;
        existing->attempts=0;
        existing->due=job.due;
    }
    schedule();
}
ProError queue(ProMdl model,bool newlyCreated=false) noexcept {
    if(!model || copying || !window)return PRO_TK_NO_ERROR;
    try{
        ProMdlType type{};Work job{};
        if(ProMdlTypeGet(model,&type)!=0 || (type!=PRO_MDL_PART && type!=PRO_MDL_ASSEMBLY))return PRO_TK_NO_ERROR;
        job.type=type==PRO_MDL_PART?PRO_MDLFILE_PART:PRO_MDLFILE_ASSEMBLY;
        job.model=model;
        job.newlyCreated=newlyCreated;
        if(ProMdlMdlnameGet(model,job.name)!=0)return PRO_TK_NO_ERROR;
        enqueue(job);
    }catch(...){log(L"could not enqueue edit");}
    return PRO_TK_NO_ERROR;
}
ProError created(ProMdlName name,ProMdlExtension ext){
    if(copying || !window || !name || !ext)return PRO_TK_NO_ERROR;
    try{
        std::wstring suffix=lower(ext);
        if(!suffix.empty() && suffix.front()==L'.')suffix.erase(0,1);
        if(suffix!=L"prt" && suffix!=L"asm")return PRO_TK_NO_ERROR;
        Work job{};wcscpy_s(job.name,name);
        job.type=suffix==L"prt"?PRO_MDLFILE_PART:PRO_MDLFILE_ASSEMBLY;
        job.newlyCreated=true;enqueue(job);
    }catch(...){log(L"Could not enqueue new model");}
    return PRO_TK_NO_ERROR;
}
ProError windowModel(ProMdl model,int){
    ProPath origin{};
    if(!copying && ProMdlOriginGet(model,origin)==0 && !*origin)return queue(model,true);
    return PRO_TK_NO_ERROR;
}
ProError feature(ProFeature* f){return queue(f?f->owner:nullptr);}
ProError copied(ProFeature*,ProFeature* to,ProFeatcopyType){return feature(to);}
ProError regenerated(ProSolid m,ProFeature*,ProError status){return status==0?queue((ProMdl)m):PRO_TK_NO_ERROR;}
ProError parameter(ProParameter* p){
    if(!p)return PRO_TK_NO_ERROR;
    return queue(p->owner.type==PRM_MODEL?p->owner.who.model:p->owner.who.item.owner);
}
ProError modified(ProParameter* p,ProParamvalue*,ProUnititem*,ProParamvalue*,ProUnititem*){return parameter(p);}
ProError deleted(ProModelitem* p,ProName,ProUnititem*,ProParamvalue*){return queue(p?p->owner:nullptr);}
void subscribe(ProNotifyType event,ProFunction callback){
    require(ProNotificationSet(event,callback),"register event");registered.push_back(event);
}
void stop(){
    for(auto event:registered)ProNotificationUnset(event);
    registered.clear();pending.clear();
    if(window){DestroyWindow(window);window=nullptr;}
    if(module)UnregisterClassW(windowClass,module);
}
}
extern "C" int user_initialize(int,char**,char*,char*,wchar_t err[80]){
    try{
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)&procedure,&module);
        WNDCLASSW cls{};cls.lpfnWndProc=procedure;cls.hInstance=module;cls.lpszClassName=windowClass;
        if(!RegisterClassW(&cls))throw std::runtime_error("register dispatch window");
        window=CreateWindowExW(0,windowClass,L"",0,0,0,0,0,HWND_MESSAGE,nullptr,module,nullptr);
        if(!window)throw std::runtime_error("create dispatch window");
        for(auto event:{PRO_FEATURE_CREATE_POST,PRO_FEATURE_REDEFINE_POST,PRO_FEATURE_DELETE_POST,PRO_FEATURE_SUPPRESS_POST,PRO_FEATURE_RESUME_POST,PRO_FEATURE_REROUTE_POST,PRO_FEATURE_REPLACE_POST})
            subscribe(event,(ProFunction)feature);
        subscribe(PRO_FEATURE_COPY_POST,(ProFunction)copied);
        subscribe(PRO_MODEL_CREATE_POST,(ProFunction)created);
        subscribe(PRO_WINDOW_OCCUPY_MODEL_POST,(ProFunction)windowModel);
        subscribe(PRO_SOLID_REGEN_POST,(ProFunction)regenerated);
        subscribe(PRO_PARAM_CREATE_POST,(ProFunction)parameter);
        subscribe(PRO_PARAM_MODIFY_W_UNITS_POST,(ProFunction)modified);
        subscribe(PRO_PARAM_DELETE_W_UNITS_POST,(ProFunction)deleted);
        log(L"Started");return 0;
    }catch(const std::exception& ex){stop();std::string s=ex.what();log(std::wstring(s.begin(),s.end()));wcscpy_s(err,80,L"EditBackup initialization failed. See status.log.");return -1;}
}
extern "C" void user_terminate(){stop();}

