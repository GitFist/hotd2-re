// Actual shop purchases and Continue-screen input, through the port's adapters.
#include <cstdio>
#include <cstdlib>
#include "game/world.h"
#include "play/gun_input.h"
#include "play/keyboard.h"
#include "play/widescreen.h"

static void Check(bool ok, const char* why) {
    if (!ok) { std::fprintf(stderr,"FAIL: %s\n",why); std::exit(1); }
}
static void Step(game::World& w, game::WorldInput a = {}, game::WorldInput b = {}) {
    w.SetInput(0,a); w.SetInput(1,b); w.Step();
}
static game::WorldInput Click(int x,int y) { return game::MakeWorldInput(x/640.f,y/480.f,1,0); }
static void Shop(const char* dir,float aspect,int players) {
    game::World w; Check(w.Load(dir),"load shop world");
    game::WorldConfig c; c.portFeatures=c.portModernMenu=c.gameOver=true;
    w.Boot(c); w.ForceMode(4,0x10000,0,0);
    for(int i=0;i<3;++i) Step(w,game::MakeWorldInput(.99f,.99f,0,0));
    Step(w,Click(100,176)); Step(w); Step(w,Click(100,291)); Step(w);
    bool store=false;
    for(int i=0;i<1800;++i) {
        game::WorldInput second;
        if(players==2 && w.GameMode()==6 && w.Hud().player[1].state==9) second.pressed=8;
        Step(w,{},second);
        if(w.PortHordeRun().active && (w.Hud().flags5900&0x20) && !w.Hud().canShoot) {store=true;break;}
    }
    Check(store,"reach real Horde shop through Play menu");
    auto trigger = [&](int p, float x, float y) {
        play::DevicePlayer device;
        device.connected = true;
        device.pressed = 1;
        device.x = .5f + (x - 320.f) / (480.f * aspect);
        device.y = y / 480.f;
        uint8_t previous = 0;
        auto input = play::DeviceWorldInput(device, w.Hud().player[p].state, previous);
        return play::AspectedWorldInput(input, device.x, device.y, aspect);
    };
    for(int p=0;p<players;++p) {
        Check(w.Hud().player[p].state==5,"shop buyer is playing");
        // Pistol magazine upgrade: the same centered cell on every viewport.
        const int oldAmmo=w.Hud().player[p].ammo;
        auto click=trigger(p,92,179);
        Step(w,p==0?click:game::WorldInput{},p==1?click:game::WorldInput{});
        Check(w.Hud().player[p].ammo>oldAmmo,"trigger buys and equips larger magazine at displayed shop cell");
        Step(w);
    }
    game::WorldInput escape; escape.pressed=play::WorldKeyboardBits(play::kEscapeKey,true,play::EnterFires(w,0));
    Step(w,escape); Check(w.Hud().paused,"Escape pauses instead of leaving the shop");
    for(int i=0;i<5;++i) Step(w);
    Step(w,escape); Step(w); Step(w);
    Check(!w.Hud().paused && (w.Hud().flags5900&0x20),"return to shop without readying up");
    game::WorldInput ready; ready.pressed=play::WorldKeyboardBits(8,true,play::EnterFires(w,0));
    Step(w,ready,players==2?trigger(1,548,359):game::WorldInput{}); Step(w);
    Check((w.Hud().flags5900&0x20)==0,"Enter and clicking Ready both resume combat");
    std::printf("PASS shop %.3f aspect, %d players\n",aspect,players);
}
static void Continue(const char* dir,int players) {
    game::World w; Check(w.Load(dir,1),"load continue world");
    game::WorldConfig c; c.eventMode=1;c.gameMode=6;c.gameOver=true;c.portFeatures=true;
    c.playerState[0]=0;c.playerState[1]=players==2?0:9;c.livesSetting=1;c.freePlay=false;c.credits=9;c.seedCounter=12345;
    std::string error; Check(w.StartStage(c,&error),error.c_str());
    for(int i=0;i<15000 && w.Hud().subState!=4;++i) Step(w);
    Check(w.Hud().subState==4 && w.Hud().player[0].state==4,"actual death reaches Continue countdown");
    const int credits=w.Hud().credits,timer=w.Hud().continueTimer;
    const bool gameplay=w.GameMode()==6 && !w.Hud().stageResults.active && (w.Hud().flags5900&0x18)==0;
    game::WorldInput escape; escape.pressed=play::WorldKeyboardBits(play::kEscapeKey,gameplay,play::EnterFires(w,0));
    Step(w,escape);
    Check(w.Hud().paused && w.Hud().credits==credits && w.Hud().player[0].state==4,"Escape pauses without spending a credit");
    for(int i=0;i<90;++i) Step(w);
    Check(w.Hud().continueTimer==timer && w.Hud().credits==credits,"paused Continue countdown and credits stay unchanged");
    Step(w,escape); Check(!w.Hud().paused,"Escape resumes Continue");
    Step(w);Step(w);
    game::WorldInput enter;enter.pressed=play::WorldKeyboardBits(8,gameplay,play::EnterFires(w,0));
    Step(w,enter); Step(w);
    Check(w.Hud().player[0].state==5 && w.Hud().player[0].lives==1 && w.Hud().credits==credits-1,
          "Enter still continues and spends exactly one credit");
    std::printf("PASS Continue pause/resume/credit use, %d players\n",players);
}
int main(int argc,char** argv) {
    if(argc!=2)return 2;
#ifdef _WIN32
    _putenv_s("HOTD2_HORDE_DEBUG","1");_putenv_s("HOTD2_HORDE_STORE","1");
#else
    setenv("HOTD2_HORDE_DEBUG","1",1);setenv("HOTD2_HORDE_STORE","1",1);
#endif
    for(float aspect:{4.f/3.f,16.f/9.f,21.f/9.f,32.f/9.f})for(int players:{1,2})Shop(argv[1],aspect,players);
#ifdef _WIN32
    _putenv_s("HOTD2_HORDE_DEBUG","");_putenv_s("HOTD2_HORDE_STORE","");
#else
    unsetenv("HOTD2_HORDE_DEBUG");unsetenv("HOTD2_HORDE_STORE");
#endif
    for(int players:{1,2})Continue(argv[1],players);
}
