#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <SDL2/SDL.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
/* Each fixture still accepts normal input, but a shared physical controller
 * must operate only the focused test window. SDL deliberately supports
 * background controllers in the player (including the macOS host process),
 * so leave that production behavior alone and isolate only these test peers. */
static int physical_focus(void) {
    SDL_Window *(*real)(void) = dlsym(RTLD_NEXT, "SDL_GetKeyboardFocus");
    return real() != NULL;
}
static int injected(void) {
    const char *path = getenv("TB_TEST_INPUT_FILE");
    if (!path)
        return 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    int n = 0;
    if (fscanf(f, "%d", &n) != 1)
        n = 0;
    fclose(f);
    return n;
}
const Uint8 *SDL_GetKeyboardState(int *count) {
    static _Thread_local Uint8 keys[SDL_NUM_SCANCODES];
    const Uint8 *(*real)(int *) = dlsym(RTLD_NEXT, "SDL_GetKeyboardState");
    int n = 0;
    const Uint8 *state = real(&n);
    memset(keys, 0, sizeof keys);
    if (physical_focus())
        memcpy(keys, state, n < SDL_NUM_SCANCODES ? n : SDL_NUM_SCANCODES);
    int key = injected();
    if (key > 0 && key < SDL_NUM_SCANCODES)
        keys[key] = 1;
    if (count)
        *count = SDL_NUM_SCANCODES;
    return keys;
}
SDL_Window *SDL_GetKeyboardFocus(void) {
    SDL_Window *(*real)(void) = dlsym(RTLD_NEXT, "SDL_GetKeyboardFocus");
    SDL_Window *current = real();
    if (!current && injected()) {
        SDL_Window *(*get)(Uint32) = dlsym(RTLD_NEXT, "SDL_GetWindowFromID");
        return get(1);
    }
    return current;
}
Uint8 SDL_GameControllerGetButton(SDL_GameController *controller, SDL_GameControllerButton button) {
    Uint8 (*real)(SDL_GameController *, SDL_GameControllerButton) =
        dlsym(RTLD_NEXT, "SDL_GameControllerGetButton");
    int key = injected();
    if ((key == 81 && button == SDL_CONTROLLER_BUTTON_DPAD_DOWN) ||
        (key == 82 && button == SDL_CONTROLLER_BUTTON_DPAD_UP) ||
        (key == 80 && button == SDL_CONTROLLER_BUTTON_DPAD_LEFT) ||
        (key == 79 && button == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) ||
        (key == 29 && button == SDL_CONTROLLER_BUTTON_A) ||
        (key == 27 && button == SDL_CONTROLLER_BUTTON_B) ||
        (key == 40 && button == SDL_CONTROLLER_BUTTON_START) ||
        (key == SDL_SCANCODE_A && button == SDL_CONTROLLER_BUTTON_X))
        return 1;
    return physical_focus() ? real(controller, button) : 0;
}
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
/* Linux-only fixture: RPCN discovery is allowed, every direct peer sendto is
 * rejected. Relay and wake sockets use their connected send paths. */
ssize_t sendto(int fd, const void *data, size_t size, int flags, const struct sockaddr *to,
               socklen_t length) {
    ssize_t (*real)(int, const void *, size_t, int, const struct sockaddr *, socklen_t) =
        dlsym(RTLD_NEXT, "sendto");
    const char *block_file=getenv("TB_TEST_BLOCK_DIRECT_FILE");
    const int blocked=!getenv("TB_TEST_ALLOW_DIRECT") || (block_file && access(block_file,F_OK)==0);
    if (getenv("TB_TEST_INPUT_FILE") && blocked && to && length >= sizeof(struct sockaddr_in) &&
        to->sa_family == AF_INET) {
        const struct sockaddr_in *address = (const struct sockaddr_in *)to;
        if (ntohl(address->sin_addr.s_addr) != 0x7f000002 || ntohs(address->sin_port) != 3657) {
            errno = EHOSTUNREACH;
            fprintf(stderr, "[fixture-direct-block] rejected direct UDP send\n");
            return -1;
        }
    }
    return real(fd, data, size, flags, to, length);
}
Sint16 SDL_GameControllerGetAxis(SDL_GameController *controller, SDL_GameControllerAxis axis) {
    Sint16 (*real)(SDL_GameController *, SDL_GameControllerAxis) = dlsym(RTLD_NEXT, "SDL_GameControllerGetAxis");
    int key = injected();
    if (axis == SDL_CONTROLLER_AXIS_LEFTX && (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT))
        return key == SDL_SCANCODE_LEFT ? -32768 : 32767;
    if (axis == SDL_CONTROLLER_AXIS_LEFTY && (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_DOWN))
        return key == SDL_SCANCODE_UP ? -32768 : 32767;
    return physical_focus() ? real(controller, axis) : 0;
}
