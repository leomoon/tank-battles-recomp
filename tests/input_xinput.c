/* Exercise the real generated dispatcher against neutral SDL and live XInput. */
#define main tb_sdl_positions_main
#include "positions.c"
#undef main

static unsigned connected_slots;
static WORD pressed;
static unsigned rumble_calls;
static DWORD WINAPI fake_get_state(DWORD slot, XINPUT_STATE* state)
{
    memset(state, 0, sizeof(*state));
    state->Gamepad.wButtons = pressed;
    return connected_slots & (1u << slot) ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}
static DWORD WINAPI fake_set_state(DWORD slot, XINPUT_VIBRATION* vibration)
{
    (void)slot; (void)vibration;
    ++rumble_calls;
    return ERROR_SUCCESS;
}
static void poll_now(void)
{
    memset(s_pad_empty_until, 0, sizeof(s_pad_empty_until));
    tb_host_sleep_us(20000);
    pad_poll_backend();
}
int main(void)
{
    setenv("PAD_NO_KEYBOARD", "1", 1);
    setenv("TB_PAD_BACKEND", "auto", 1);
    vm_base = calloc(1, 0x10000);
    assert(vm_base);
    assert(SDL_Init(SDL_INIT_GAMECONTROLLER) == 0);
    int index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, 6, 21, 1);
    SDL_Joystick* joy = SDL_JoystickOpen(index);
    assert(joy);
    assert(cellPadInit(4) == CELL_OK);
    p_xi_get_state = fake_get_state;
    p_xi_set_state = fake_set_state;
    connected_slots = 1;
    pressed = XINPUT_GAMEPAD_A;
    poll_now();
    assert(tb_use_xinput && s_host_state[0].buttons == CELL_PAD_CTRL_CROSS);
    assert(s_host_state[0].analog_lx == 128 && s_host_state[0].analog_ly == 128);
    /* A connected but neutral XInput pad must not fall back to phantom SDL input. */
    SDL_JoystickSetVirtualButton(joy, SDL_CONTROLLER_BUTTON_B, 1);
    pressed = 0;
    poll_now();
    assert(tb_use_xinput && s_host_state[0].buttons == 0);
    CellPadActParam* rumble = (CellPadActParam*)(vm_base + 0x3000);
    memset(rumble, 0, sizeof(*rumble));
    rumble->motor[CELL_PAD_ACTUATOR_PARAM_LARGE] = 128;
    assert(cellPadSetActDirect(0, (CellPadActParam*)(uintptr_t)0x3000) == CELL_OK);
    assert(rumble_calls == 1);
    /* SDL-only devices remain usable when no XInput slot is connected. */
    connected_slots = 0;
    poll_now();
    assert(!tb_use_xinput && s_host_state[0].buttons == CELL_PAD_CTRL_CIRCLE);
    assert(cellPadSetActDirect(0, (CellPadActParam*)(uintptr_t)0x3000) == CELL_OK);
    assert(rumble_calls == 1);
    /* Reconnect and override both ways, including an idle nonzero XInput slot. */
    connected_slots = 2;
    pressed = XINPUT_GAMEPAD_A;
    poll_now();
    assert(tb_use_xinput && !s_host_state[0].connected && s_host_state[0].buttons == 0);
    assert(s_host_state[1].buttons == CELL_PAD_CTRL_CROSS);
    setenv("TB_PAD_BACKEND", "sdl", 1);
    poll_now();
    assert(!tb_use_xinput && s_host_state[0].buttons == CELL_PAD_CTRL_CIRCLE);
    setenv("TB_PAD_BACKEND", "xinput", 1);
    connected_slots = 0;
    poll_now();
    assert(tb_use_xinput && !s_host_state[0].connected && s_host_state[0].buttons == 0);
    cellPadEnd();
    SDL_JoystickClose(joy);
    SDL_JoystickDetachVirtual(index);
    SDL_Quit();
    free(vm_base);
    puts("PASS: XInput priority, neutral state, rumble, disconnect, SDL fallback and overrides");
    return 0;
}
