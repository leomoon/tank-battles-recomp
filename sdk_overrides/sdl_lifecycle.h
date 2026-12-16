#pragma once
/* SDL subsystem bookkeeping in SDL2-compat/SDL3 is process-global. Keep
 * initialization on each subsystem's existing owner thread, but serialize it.
 * These C translation units use the same process-specific Windows mutex name;
 * a translation-unit-local critical section would not protect the other two.
 * No SDL lock is used: acquiring one can itself initialize SDL bookkeeping.
 */
#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
static BOOL CALLBACK tb_sdl_lifecycle_once(PINIT_ONCE once, PVOID parameter, PVOID* context)
{
    (void)once; (void)parameter;
    char name[80];
    snprintf(name,sizeof name,"Local\\TankBattles-SDL-lifecycle-%lu",(unsigned long)GetCurrentProcessId());
    *context=CreateMutexA(NULL,FALSE,name);
    return *context!=NULL;
}
static HANDLE tb_sdl_lifecycle_lock(void)
{
    static INIT_ONCE once=INIT_ONCE_STATIC_INIT;
    void* context=NULL;
    if(!InitOnceExecuteOnce(&once,tb_sdl_lifecycle_once,NULL,&context))return NULL;
    HANDLE mutex=(HANDLE)context;
    const DWORD result=WaitForSingleObject(mutex,INFINITE);
    return result==WAIT_OBJECT_0 || result==WAIT_ABANDONED ? mutex : NULL;
}
static void tb_sdl_lifecycle_release(HANDLE* mutex) { if(*mutex)ReleaseMutex(*mutex); }
#define TB_SDL_LIFECYCLE_GATE(failure) \
    HANDLE tb_sdl_lifecycle_held __attribute__((cleanup(tb_sdl_lifecycle_release))) = tb_sdl_lifecycle_lock(); \
    if(!tb_sdl_lifecycle_held) { failure; }
static int tb_sdl_init_subsystem(Uint32 flags)
{
    HANDLE mutex=tb_sdl_lifecycle_lock();
    if(!mutex)return SDL_SetError("Cannot lock SDL subsystem lifecycle");
    const int result=SDL_InitSubSystem(flags);
    ReleaseMutex(mutex);
    return result;
}
static Uint32 tb_sdl_was_init(Uint32 flags)
{
    HANDLE mutex=tb_sdl_lifecycle_lock();
    if(!mutex)return 0;
    const Uint32 result=SDL_WasInit(flags);
    ReleaseMutex(mutex);
    return result;
}
static void tb_sdl_quit_subsystem(Uint32 flags)
{
    HANDLE mutex=tb_sdl_lifecycle_lock();
    if(!mutex)return;
    SDL_QuitSubSystem(flags);
    ReleaseMutex(mutex);
}
#else
#define TB_SDL_LIFECYCLE_GATE(failure) ((void)0)
#define tb_sdl_init_subsystem SDL_InitSubSystem
#define tb_sdl_was_init SDL_WasInit
#define tb_sdl_quit_subsystem SDL_QuitSubSystem
#endif
