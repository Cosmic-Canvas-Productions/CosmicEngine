#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <Audio/Output.hpp>
#include "AudioFixture.hpp"
#include <Core/Paths.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace {
using namespace audioTest;
using namespace cosmic::audio;
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;

struct Sandbox {
    fs::path directory;
    Sandbox() {
        directory=fs::temp_directory_path()/("Cosmic-PCM-"+std::to_string(Clock::now().time_since_epoch().count()));
        check(fs::create_directory(directory),"Audio test directory unavailable");
    }
    ~Sandbox() {
        std::error_code ec;
        fs::remove(directory/"device.raw",ec);
        fs::remove(directory,ec);
    }
};

void hint(const char* key,const char* value) {
    check(SDL_SetHintWithPriority(key,value,SDL_HINT_OVERRIDE),"Cannot configure test driver");
}

void wait(Output& device,uint64_t frames,bool starved=false) {
    const auto limit=Clock::now()+std::chrono::seconds(5);
    while (true) {
        const auto status=device.status();
        check(!status.failures,"SDL audio stream rejected PCM");
        if (status.transport.played>=frames && (!starved || status.transport.underruns)) return;
        check(Clock::now()<limit,"SDL playback timed out");
        SDL_Delay(1);
    }
}

void unavailable() {
    hint(SDL_HINT_AUDIO_DRIVER,"cosmic-missing-driver");
    bool refused=false;
    try { Output device; }
    catch (const std::runtime_error&) { refused=true; }
    check(refused && !SDL_WasInit(SDL_INIT_AUDIO),"A failed audio startup retained the device subsystem");
}

void disk() {
    Sandbox temp;
    const auto path=temp.directory/"device.raw";
    hint(SDL_HINT_AUDIO_DRIVER,"disk");
    hint(SDL_HINT_AUDIO_DISK_OUTPUT_FILE,cosmic::pathToUtf8(path).c_str());
    hint(SDL_HINT_AUDIO_DISK_TIMESCALE,"0.5");
    hint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES,"512");

    // An asymmetric marker and an incommensurate loop reveal missing frames,
    // a channel swap, startup leakage and a wrong sample rate.
    std::vector<Sound> set;
    set.push_back({1,Clip::samples(2,{.25f,-.5f,.5f,-.25f,.125f,.125f,-.0625f,.25f,.375f,-.375f})});
    Mixer mixer(std::make_shared<const Bank>(std::move(set)));
    check(mixer.play({1,7,{1,0},Bus::Music,128,true})==StartResult::Started,"Test clip rejected");
    std::vector<Stereo> program(12288);
    mixer.render(program);
    {
        Output device({16384,1024,16384,0});
        const auto& spec=device.opened();
        check(spec.driver=="disk" && spec.channels==2 && spec.rate==rate && spec.frames>0,
              "Tests require SDL disk output at the mix rate");
        check(device.paused() && device.writable()==16384,"Device did not open paused");
        std::array<Stereo,1024> stale{};
        stale.fill({-.875f,.875f});
        check(device.submit(stale),"Failed to stage reset");
        device.reset();
        check(device.writable()==16384 && device.status().transport.skipped==stale.size(),"Reset retained old data");
        check(device.submit(program),"Program exceeds test capacity");
        device.resume();
        device.resume();
        wait(device,program.size(),true);
        device.pause();
        device.pause();
        check(device.paused(),"Pause failed");
        const auto status=device.status();
        check(status.transport.played==program.size() && status.transport.underruns==1 &&
              !status.transport.rejected && !status.failures && !status.transport.queued,"Unexpected delivery");
        std::cout<<"SDL nominal buffer="<<spec.frames<<" callbacks="<<status.callbacks
                 <<" submitted="<<status.transport.played<<" starvation events="<<status.transport.underruns<<'\n';
    }
    check(!SDL_WasInit(SDL_INIT_AUDIO),"Device release retained SDL audio");
    const auto length=fs::file_size(path);
    check(length%sizeof(Stereo)==0 && length<=64ull<<20,"Invalid device capture length");
    std::vector<Stereo> captured(size_t(length/sizeof(Stereo)));
    std::ifstream input(path,std::ios::binary);
    check(bool(input.read(reinterpret_cast<char*>(captured.data()),std::streamsize(length))),"Missing capture");
    const auto start=std::ranges::find_if(captured,[](Stereo s){return s!=Stereo{};});
    check(captured.end()-start>=std::ptrdiff_t(program.size()),"Short capture");
    const auto end=start+std::ptrdiff_t(program.size());
    check(std::equal(start,end,program.begin()) &&
          std::all_of(end,captured.end(),[](Stereo s){return s==Stereo{};}),"Output differs from the offline mix");
    std::cout<<"Disk driver matched every stereo frame and all surrounding silence\n";
}

void lifetimes() {
    hint(SDL_HINT_AUDIO_DRIVER,"dummy");
    hint(SDL_HINT_AUDIO_DUMMY_TIMESCALE,"0.25");
    // Match a host that already owns SDL audio. Destroy some devices
    // while active, others while paused, and restart on the same thread.
    check(SDL_InitSubSystem(SDL_INIT_AUDIO),"Missing SDL dummy driver");
    for (unsigned attempt=0;attempt<24;++attempt) {
        {
            Output device;
            check(device.opened().driver=="dummy" && device.paused(),"Expected an isolated dummy driver");
            std::array<Stereo,3200> samples{};
            samples.fill({.125f,-.0625f});
            check(device.submit(samples),"Dummy write");
            device.resume();
            wait(device,1);
            device.reset();
            auto before=device.status().transport.played;
            check(device.submit(samples),"Dummy restart");
            device.resume();
            wait(device,before+1);
            if (attempt%2) device.pause();
        }
        check(SDL_WasInit(SDL_INIT_AUDIO)==SDL_INIT_AUDIO,"Destroyed the host audio reference");
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    check(!SDL_WasInit(SDL_INIT_AUDIO),"Leaked a device reference");
    std::cout<<"24 device lifetimes survived pause, reset, resume and shutdown\n";
}
} // namespace

int main() {
    SDL_SetMainReady();
    try {
        check(SDL_Init(0),"SDL unavailable");
        unavailable();
        disk();
        lifetimes();
        SDL_Quit();
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<" SDL "<<SDL_GetError()<<'\n';
        SDL_Quit();
        return 1;
    }
}
