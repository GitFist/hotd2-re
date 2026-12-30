#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include "game/world.h"
#include "platform/platform.h"
#include "scene/scene.h"

static void Check(bool ok,const char* why){if(!ok){fprintf(stderr,"FAIL: %s\n",why);std::exit(1);}}
static std::vector<uint8_t> Read(const std::filesystem::path& p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
int main(int argc,char** argv){
    if(argc<3)return 2;
    const std::filesystem::path dir=argv[1],out=argv[2];std::filesystem::create_directories(out);
    game::EventMemory memory;memory.Load(memory.kCommonBase,Read(dir/"evt/comevtbl.bin"));memory.Load(memory.kStageBase,Read(dir/"evt/st2evtbl.bin"));
    game::World world;std::string error;Check(world.Load(dir.string(),1,&error),error.c_str());
    game::WorldConfig c;c.eventMode=1;c.scene=8;c.gameMode=6;c.portFeatures=true;c.livesSetting=99;c.playerState[0]=0;
    Check(world.StartStage(c,&error),error.c_str());
    // Start this isolated scene with its authored resource-loading variant,
    // normally visited before its playable variant during the campaign.
    auto& events=const_cast<game::EventRunner&>(world.Events());events.variant=0;events.script=memory.Script(1,8,0);
    for(int frame=0;frame<200;++frame)world.Step();
    Check(events.camera.camId==0x47,"fixture reaches the Sunset Bridge TV camera");
    for(const auto& draw:world.Draws())if(draw.fn==0x401260)printf("TV stage model %d\n",draw.model);
    platform::Platform platform;platform::Options opt;opt.window=false;Check(platform.Init(opt,&error),error.c_str());
    auto gpu=platform.CreateGpu(platform::Renderer::D3D11,640,480,false,0,&error);Check(bool(gpu),error.c_str());
    port::AssetStore assets;Check(assets.Open(dir.string(),&error),error.c_str());
    if(argc>3)Check(assets.LoadNaomiVisuals(argv[3],&error),error.c_str());
    for(bool native:{false,true}){
        Check(assets.SetNaomiGraphics(native,&error),error.c_str());
        port::GraphicsOptions graphics;graphics.naomiGraphics=native;Check(gpu->ConfigureGraphics(graphics,&error),error.c_str());
        port::ModelRenderer renderer;Check(renderer.Init(gpu.get(),&error),error.c_str());
        port::Scene scene;port::SceneDef def;def.useWorld=def.externalWorld=true;Check(scene.Init(assets,def,&error),error.c_str());
        Check(scene.PrepareWorld(renderer,world),"prepare real TV scene resources");
        const auto vp=scene.BuildFromWorld(renderer,world);const float black[]={0,0,0,1};Check(gpu->BeginFrame(black),"begin TV frame");
        renderer.DrawGame(640,480,vp.m,&scene.lighting,&scene.fog,scene.view.m,nullptr,&scene.itemLights,scene.projection.m);
        std::vector<uint8_t> pixels;Check(gpu->ReadPixels(&pixels),"read TV image");gpu->EndFrame();
        Check(platform::Platform::SavePng((out/(native?"tv-naomi.png":"tv-pc.png")).string(),pixels,640,480),"write TV check");
        printf("rendered %s TV camera, %zu world submissions\n",native?"Naomi":"PC",world.Draws().size());
    }
}
