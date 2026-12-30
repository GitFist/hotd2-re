#include "lightguns.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace input {
namespace {
// SDL uses USB keyboard usages. Escape always cancels setup. System keys
// (GUI, Alt, lock keys) stay available to Windows.
bool BindableKey(int scan) {
    return (scan >= 4 && scan <= 40) || (scan >= 42 && scan <= 56) ||
           (scan >= 58 && scan <= 69) || (scan >= 73 && scan <= 82) ||
           (scan >= 84 && scan <= 100) || (scan >= 103 && scan <= 115) ||
           scan == 224 || scan == 225 || scan == 228 || scan == 229;
}
bool ValidButton(int b) {
    return std::find(kGunButtons.begin(), kGunButtons.end(), b) != kGunButtons.end() ||
           (b >= kGunKeyBase && BindableKey(b - kGunKeyBase));
}
std::string KeyName(int scan) {
    if(scan <= 29)return std::string(1,char('A'+scan-4));
    if(scan <= 39)return std::string(1,"1234567890"[scan-30]);
    if(scan == 40)return "ENTER";
    if(scan <= 56){
        constexpr const char* names[]={"BACK","TAB","SPACE","-","=","[","]","BACKSLASH","#",";","'","GRAVE",",",".","/"};
        return names[scan-42];
    }
    if(scan <= 69)return "F"+std::to_string(scan-57);
    if(scan <= 82){
        constexpr const char* names[]={"INS","HOME","PGUP","DEL","END","PGDN","RIGHT","LEFT","DOWN","UP"};
        return names[scan-73];
    }
    if(scan <= 99){
        constexpr const char* names[]={"/","*","-","+","ENTER","1","2","3","4","5","6","7","8","9","0","."};
        return std::string("PAD ")+names[scan-84];
    }
    if(scan == 100)return "ISO";
    if(scan == 103)return "PAD =";
    if(scan <= 115)return "F"+std::to_string(scan-91);
    return std::string(scan < 228 ? "L " : "R ") + (scan%2 ? "SHIFT" : "CTRL");
}
constexpr uint8_t kConfirm = 8;
constexpr uint8_t kActions[]{kTrigger,kReload,kConfirm,kStart};
}
std::string GunButtonName(uint16_t b) {
    if(b >= kGunKeyBase && ValidButton(b))return "KEY "+KeyName(b-kGunKeyBase);
    switch(b){case 1:return "LEFT";case 2:return "RIGHT";case 4:return "MIDDLE";case 8:return "BUTTON 4";case 16:return "BUTTON 5";default:return "NONE";}
}
bool LightgunProfile::UsesKey(uint16_t button) const {
    return button >= kGunKeyBase && std::find(buttons.begin(),buttons.end(),button)!=buttons.end();
}
void LightgunProfile::Bind(int action,uint16_t button) {
    if(action<0 || action>=4 || !ValidButton(button))return;
    auto old=buttons[action];
    for(int i=0;i<4;++i)if(i!=action && buttons[i]==button)buttons[i]=old;
    buttons[action]=button;
}
bool LightgunSettings::Load(const std::string& file) {
    std::ifstream f(file);if(!f)return false;
    LightgunSettings loaded;
    for(std::string line;std::getline(f,line);){
        auto eq=line.find('=');if(eq==std::string::npos)continue;
        auto key=line.substr(0,eq);std::istringstream v(line.substr(eq+1));int n=0;
        if(key=="manual" && v>>n)loaded.manual=n==1;
        for(int p=0;p<2;++p){
            auto prefix="p"+std::to_string(p+1)+".";auto& s=loaded.player[p];
            if(key==prefix+"device"){
                std::string id;v>>id;
                if(id.size()==16 && id.find_first_not_of("0123456789abcdef")==std::string::npos)s.device=id;
            }
            if(key==prefix+"buttons"){
                auto b=s.buttons;bool ok=true;
                for(auto& x:b){if(!(v>>n)||!ValidButton(n))ok=false;else x=uint16_t(n);}
                for(int i=0;i<4;++i)for(int j=0;j<i;++j)if(b[i]==b[j])ok=false;
                if(ok)s.buttons=b;
            }
            if(key==prefix+"calibration"){
                AimCalibration c;bool ok=true;
                for(auto& x:c.h)if(!(v>>x)||!std::isfinite(x)||std::abs(x)>1000)ok=false;
                auto& h=c.h;double det=h[0]*(h[4]*h[8]-h[5]*h[7])-h[1]*(h[3]*h[8]-h[5]*h[6])+h[2]*(h[3]*h[7]-h[4]*h[6]);
                if(ok&&std::abs(det)>1e-8){c.calibrated=true;s.calibration=c;}
            }
        }
    }
    if(!loaded.player[0].device.empty()&&loaded.player[0].device==loaded.player[1].device)loaded.player[1]={};
    // A driver can send all keys through one virtual keyboard. Never let
    // a malformed profile route one such press to both players.
    for(auto b:loaded.player[1].buttons)if(loaded.player[0].UsesKey(b)){
        loaded.player[1].buttons=LightgunProfile{}.buttons;
        break;
    }
    *this=loaded;return true;
}
bool LightgunSettings::Save(const std::string& file) const {
    std::ofstream f(file,std::ios::trunc);if(!f)return false;
    f<<"manual="<<manual<<'\n'<<std::setprecision(12);
    for(int p=0;p<2;++p){auto prefix="p"+std::to_string(p+1)+".";const auto& s=player[p];
        f<<prefix<<"device="<<s.device<<'\n'<<prefix<<"buttons=";for(auto b:s.buttons)f<<int(b)<<' ';f<<'\n';
        if(s.calibration.calibrated){f<<prefix<<"calibration=";for(auto x:s.calibration.h)f<<x<<' ';f<<'\n';}
    }
    f.flush();return bool(f);
}
void Lightguns::Feed(const std::string& id,float x,float y,bool inside,bool relative,uint8_t down,uint8_t up){
    if(id.empty()||!std::isfinite(x)||!std::isfinite(y))return;
    auto& r=devices_[id];const bool reconnect=!r.connected;
    r.connected=true;r.aim={x,y};r.onScreen=inside;r.relative=relative;r.sequence=++sequence_;
    down&=31;up&=31;
    uint8_t edge=down&~r.held;
    r.pressed|=edge;r.released|=up&r.held;r.held=(r.held|down)&~up;r.suppressed&=~up;
    // An explicitly assigned disconnected gun must not fire on the first reconnect report.
    if(reconnect && settings.manual && (id==settings.player[0].device||id==settings.player[1].device)){r.pressed=0;r.suppressed=r.held;}
    if(assigning_>=0 && r.sequence>assignAfter_ && edge){
        for(auto button:kGunButtons)if(edge&button){AssignDevice(id,button);break;}
        return;
    }
    if(!settings.manual && assigning_<0 && (edge&1)){
        if(settings.player[0].device!=id && settings.player[1].device!=id)
            for(auto& p:settings.player)if(p.device.empty()){p.device=id;break;}
    }
}
void Lightguns::AssignDevice(const std::string& id,uint16_t trigger){
    if(!settings.manual){settings.player={};settings.manual=true;}
    const int p=assigning_,other=1-p;
    if(settings.player[other].device==id)std::swap(settings.player[p],settings.player[other]);
    else if(settings.player[p].device!=id){settings.player[p]={};settings.player[p].device=id;}
    settings.player[p].Bind(0,trigger);
    assigning_=-1;assigned_=true;ReleaseButtons();
}
bool Lightguns::AssignKey(){
    if(assigning_<0||!capturedKey_)return false;
    const auto& other=settings.player[1-assigning_];
    if(other.UsesKey(capturedKey_))return false;
    // A key has no mouse ID. Pair it only with a fresh absolute aim report.
    // Ignore the desktop mouse and the other player's reserved gun. Never
    // guess based on report order when both guns are tracking.
    const std::string* candidate=nullptr;
    for(const auto& [id,r]:devices_){
        if(r.relative||!r.onScreen||r.sequence<=assignAfter_||(settings.manual&&id==other.device))continue;
        const double x=(r.aim.x-image_[0])/image_[2],y=(r.aim.y-image_[1])/image_[3];
        if(std::abs(x-.5)>.15||std::abs(y-.5)>.15)continue;
        if(candidate)return false;
        candidate=&id;
    }
    if(!candidate)return false;
    AssignDevice(*candidate,capturedKey_);
    return true;
}
bool Lightguns::FeedKey(uint16_t scan,bool down,bool repeat,bool binding){
    if(!BindableKey(scan))return false;
    const uint16_t button=kGunKeyBase+scan;
    if(down&&(assigning_>=0||binding)){
        if(!repeat&&!capturedKey_)capturedKey_=button;
        return true;
    }
    for(const auto& profile:settings.player){
        const auto match=std::find(profile.buttons.begin(),profile.buttons.end(),button);
        if(match==profile.buttons.end())continue;
        auto it=devices_.find(profile.device);
        if(it==devices_.end())continue;
        auto& r=it->second;
        const auto action=kActions[match-profile.buttons.begin()];
        if(down){
            if(repeat||(r.keyHeld&action))return true;
            r.keyHeld|=action;
            r.keyPressed|=action;
            r.sequence=++sequence_;
        }else{
            r.keyReleased|=r.keyHeld&action;
            r.keyHeld&=~action;
        }
        return true;
    }
    return false;
}
void Lightguns::RemoveDevice(const std::string& id){devices_.erase(id);}
void Lightguns::ClearLive(){devices_.clear();CancelAssign();assigned_=false;capturedKey_=0;}
void Lightguns::SetImage(float x,float y,float w,float h){if(w>0&&h>0)image_={x,y,w,h};}
GunReading Lightguns::Reading(int p)const{
    if(p<0||p>=2)return {};
    auto it=devices_.find(settings.player[p].device);if(it==devices_.end())return {};
    auto r=it->second;r.aim.x=(r.aim.x-image_[0])/image_[2];r.aim.y=(r.aim.y-image_[1])/image_[3];
    r.onScreen=r.onScreen&&r.aim.x>=0&&r.aim.x<1&&r.aim.y>=0&&r.aim.y<1;return r;
}
PlayerState Lightguns::Player(int p)const{
    auto r=Reading(p);if(!r.connected)return {};
    const auto& s=settings.player[p];PlayerState out;out.connected=true;out.relative=r.relative;
    AimPoint aim;bool valid=s.calibration.Apply(r.aim,aim);
    out.onScreen=valid&&r.onScreen&&aim.x>=0&&aim.x<1&&aim.y>=0&&aim.y<1;
    if(valid){out.x=float(aim.x);out.y=float(aim.y);}
    auto map=[&](uint8_t mouse,uint8_t keys){
        for(int i=0;i<4;++i)if(s.buttons[i]<kGunKeyBase&&(mouse&s.buttons[i]))keys|=kActions[i];
        return keys;
    };
    const auto held=map(r.held&~r.suppressed,r.keyHeld);
    const auto pressed=map(r.pressed&~r.suppressed,r.keyPressed);
    out.held=held&~kConfirm;out.pressed=pressed&~kConfirm;
    out.released=map(r.released,r.keyReleased)&~kConfirm;
    out.menuHeld=held&kConfirm;out.menuPressed=pressed&kConfirm;
    return out;
}
void Lightguns::BeginFrame(){
    capturedKey_=0;
    for(auto& [id,r]:devices_)r.pressed=r.released=r.keyPressed=r.keyReleased=0;
}
void Lightguns::ReleaseButtons(){
    BeginFrame();
    for(auto& [id,r]:devices_){r.suppressed|=r.held;r.keyHeld=0;}
}
void Lightguns::BeginAssign(int p){if(p>=0&&p<2){assigning_=p;assignAfter_=sequence_;assigned_=false;BeginFrame();}}
bool Lightguns::TakeAssigned(){bool a=assigned_;assigned_=false;return a;}
void Lightguns::SwapPlayers(){std::swap(settings.player[0],settings.player[1]);settings.manual=true;CancelAssign();ReleaseButtons();}
void Lightguns::ClearAssignments(){settings.player={};settings.manual=true;CancelAssign();ReleaseButtons();}
void Lightguns::ForgetPlayer(int p){if(p>=0&&p<2){settings.player[p]={};settings.manual=true;ReleaseButtons();}}
int Lightguns::ConnectedCount()const{return int(devices_.size());}
}
