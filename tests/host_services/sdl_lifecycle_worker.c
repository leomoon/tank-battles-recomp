#include <stdint.h>
typedef uint32_t Uint32;
int SDL_InitSubSystem(Uint32);
Uint32 SDL_WasInit(Uint32);
void SDL_QuitSubSystem(Uint32);
int SDL_SetError(const char*, ...);
#include "sdk_overrides/sdl_lifecycle.h"
#define JOIN_(a,b) a##b
#define JOIN(a,b) JOIN_(a,b)
void JOIN(sdl_worker_,TB_SDL_SLOT)(void)
{
    for(unsigned n=0;n<100;++n){
        TB_SDL_LIFECYCLE_GATE(return);
        tb_sdl_was_init(1);
        tb_sdl_init_subsystem(1);
        tb_sdl_quit_subsystem(1);
    }
}
