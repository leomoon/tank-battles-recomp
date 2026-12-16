// Three independent C translation units must serialize on the SAME lock.
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>
#include <cstdint>
extern "C" {
void sdl_worker_1(void);void sdl_worker_2(void);void sdl_worker_3(void);
}
static std::atomic<unsigned> active{0},overlaps{0},calls{0};
static void visit(){
    if(active.fetch_add(1)!=0)++overlaps;
    std::this_thread::sleep_for(std::chrono::microseconds(10));
    ++calls;--active;
}
extern "C" int SDL_InitSubSystem(uint32_t){visit();return 0;}
extern "C" uint32_t SDL_WasInit(uint32_t){visit();return 0;}
extern "C" void SDL_QuitSubSystem(uint32_t){visit();}
extern "C" int SDL_SetError(const char*,...){return -1;}
int main(){
    std::atomic<bool> start{false};std::vector<std::thread> threads;
    for(auto work:{sdl_worker_1,sdl_worker_2,sdl_worker_3})
        threads.emplace_back([&,work]{while(!start.load())std::this_thread::yield();work();});
    start=true;for(auto& t:threads)t.join();
    return overlaps.load()!=0 || calls.load()!=900;
}
