#include <assert.h>
/* A real SDL window and swapchain with a synthetic textured scene: a 4x4
 * checkerboard sampled by a fullscreen triangle, presented, then presented
 * again after several resizes. Included after the actual generated Vulkan
 * backend, so it exercises the production window, surface and swapchain path.
 * It needs a desktop session; headless hosts must not register it. */
static const char* tb_win_vs =
"cbuffer V : register(b0) { float4 shift; };\n"
"struct I { float4 p : POSITION; };\n"
"float4 main(I v) : SV_Position { return v.p + shift; }\n";
static const char* tb_win_ps =
"Texture2D rsx_tex[16] : register(t0); SamplerState rsx_samp[16] : register(s0);\n"
"float4 main(float4 p : SV_Position) : SV_Target0 { return rsx_tex[0].Sample(rsx_samp[0], p.xy / 64.0); }\n";

enum { TB_W = 256, TB_H = 128 };

static void tb_win_expect(u32 target, int x, int y, const u8* rgb)
{
    u8 px[4] = {0};
    vk_eng_readback(NULL, target, x, y, 1, 1, px, 4);
    if (abs(px[0] - rgb[0]) > 1 || abs(px[1] - rgb[1]) > 1 || abs(px[2] - rgb[2]) > 1) {
        fprintf(stderr, "scene pixel %d,%d: %u,%u,%u wanted %u,%u,%u\n", x, y, px[0], px[1], px[2], rgb[0], rgb[1], rgb[2]);
        abort();
    }
}

static void tb_win_pump(unsigned milliseconds)
{
    const Uint64 until = SDL_GetTicks64() + milliseconds;
    do {
        assert(rsx_vulkan_backend_pump_messages() == 0);
        SDL_Delay(5);
    } while (SDL_GetTicks64() < until);
}

/* The swapchain must follow the window's drawable size (2x the logical size on Retina). */
static void tb_win_check_extent(const char* what)
{
    int dw = 0, dh = 0, lw = 0, lh = 0;
    SDL_Vulkan_GetDrawableSize(s_vk.window, &dw, &dh);
    SDL_GetWindowSize(s_vk.window, &lw, &lh);
    printf("%s: window %dx%d, drawable %dx%d, swapchain %ux%u, flags 0x%x\n", what, lw, lh, dw, dh,
           s_vk.sc_extent.width, s_vk.sc_extent.height, SDL_GetWindowFlags(s_vk.window));
    assert(s_vk.windowed && s_vk.window && s_vk.swapchain);
    assert((int)s_vk.sc_extent.width == dw && (int)s_vk.sc_extent.height == dh);
}

static void tb_win_present(u32 target)
{
    s_vk.eng_active = 1;
    s_vk.present_split = 1;
    vk_eng_present(NULL, target);
    rsx_vulkan_backend_present_finish();
    s_vk.eng_active = 0;
    s_vk.present_split = 0;
}

int main(void)
{
    SDL_SetMainReady();
    setenv("VK_DRAW_BATCH", "0", 1);
    setenv("PS3RECOMP_VK_GUEST_PROGRAMS", "1", 1);
    setenv("PS3RECOMP_VK_WINDOW", "1", 1);
    setenv("PS3RECOMP_FULLSCREEN", "0", 1);
    if (vk_init_all(1280, 720, "Vulkan window fixture") != 0) {
        fprintf(stderr, "FAIL: Vulkan window initialization failed\n");
        return 1;
    }
    assert(s_vk.windowed && s_vk.window && s_vk.swapchain);
    assert(vk_eng_init(NULL, TB_W, TB_H) == 0);
    tb_win_check_extent("initial");

    const rsx_vertex_layout_plan layout = { .count = 1, .stride = 16 };
    rsx_be_render_state state = { .color_mask = 0xffffffff, .depth_func = 0x207 };
    const u32 pipeline = vk_eng_pipeline_create(NULL, tb_win_vs, tb_win_ps, &state, &layout, 16, RSX_BE_FMT_R8G8B8A8, 1);
    const u32 target = vk_eng_color_target_create(NULL, RSX_BE_FMT_R8G8B8A8, TB_W, TB_H, NULL, 0);
    const u32 texture = vk_eng_texture_create(NULL, RSX_BE_FMT_R8G8B8A8, 4, 4, 1, 1, 0xAAE4, 0x85);
    assert(pipeline && target && texture);
    static const u8 red[4] = { 255, 0, 0, 255 }, blue[4] = { 0, 0, 255, 255 };
    u8 texels[4 * 4 * 4];
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) memcpy(texels + (y * 4 + x) * 4, ((x + y) & 1) ? blue : red, 4);
    vk_eng_texture_upload(NULL, texture, 0, 0, 4, 4, texels, 16, 4);

    /* p.xy / 64 over a 4x4 REPEAT texture, nearest: each texel covers 16x16 pixels, repeating every 64. */
    rsx_be_sampler_desc samplers[RSX_MAX_TEXTURES];
    memset(samplers, 0, sizeof samplers);
    samplers[0].wrap_s = samplers[0].wrap_t = samplers[0].wrap_r = 1;
    samplers[0].max_lod = 13.0f;
    u32 textures[RSX_MAX_TEXTURES] = { texture };
    vk_eng_bind_pipeline(NULL, pipeline);
    vk_eng_bind_targets(NULL, &target, 1, 0);
    vk_eng_bind_textures(NULL, textures, samplers, 1);
    const float shift[4] = { 0, 0, 0, 0 };
    const float vertices[3][4] = { { -1, -1, .5f, 1 }, { 3, -1, .5f, 1 }, { -1, 3, .5f, 1 } };
    vk_eng_bind_vs_constants(NULL, shift, sizeof shift);
    vk_eng_set_scissor(NULL, 0, 0, TB_W, TB_H);
    vk_eng_draw(NULL, RSX_TOPOLOGY_TRIANGLES, vertices, 3, 16, NULL, 0);
    for (int cy = 0; cy < 4; cy++)
        for (int cx = 0; cx < 4; cx++)
            tb_win_expect(target, cx * 16 + 8, cy * 16 + 8, ((cx + cy) & 1) ? blue : red);
    puts("PASS: textured scene rendered with exact texel colours");

    tb_win_present(target);
    tb_win_check_extent("first present");
    /* The scene centre is pixel 128,64: texel (0,0)+..., checker cell (8,4) -> even -> red. */
    assert(rsx_vulkan_backend_presented_center() == 0xffff0000u);

    /* Some window managers (observed: macOS 27 with SDL 2.32 via sdl2-compat) answer a programmatic size
     * request with a size of their own choosing. The swapchain only has to follow whatever the drawable
     * really is, and at least one change must have been followed. */
    const VkExtent2D first_extent = s_vk.sc_extent;
    int extent_changes = 0;
    static const int sizes[][2] = { { 900, 600 }, { 1600, 900 }, { 640, 360 }, { 1280, 720 } };
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        SDL_SetWindowSize(s_vk.window, sizes[i][0], sizes[i][1]);
        tb_win_pump(400);
        tb_win_present(target);
        tb_win_pump(50);
        tb_win_present(target);
        char what[64];
        snprintf(what, sizeof what, "resized to %dx%d", sizes[i][0], sizes[i][1]);
        tb_win_check_extent(what);
        assert(rsx_vulkan_backend_presented_center() == 0xffff0000u);
        extent_changes += s_vk.sc_extent.width != first_extent.width || s_vk.sc_extent.height != first_extent.height;
    }
    assert(extent_changes > 0);
    puts("PASS: real window presents the textured scene and follows resizes");

    /* Borderless fullscreen (the production F11 / Cmd+F path) and back. */
    assert(SDL_SetWindowFullscreen(s_vk.window, SDL_WINDOW_FULLSCREEN_DESKTOP) == 0);
    tb_win_pump(1500);
    tb_win_present(target);
    tb_win_pump(100);
    tb_win_present(target);
    tb_win_check_extent("fullscreen");
    assert(SDL_GetWindowFlags(s_vk.window) & SDL_WINDOW_FULLSCREEN_DESKTOP);
    assert(rsx_vulkan_backend_presented_center() == 0xffff0000u);
    assert(SDL_SetWindowFullscreen(s_vk.window, 0) == 0);
    tb_win_pump(1500);
    tb_win_present(target);
    tb_win_pump(100);
    tb_win_present(target);
    tb_win_check_extent("windowed again");
    assert(!(SDL_GetWindowFlags(s_vk.window) & SDL_WINDOW_FULLSCREEN_DESKTOP));
    puts("PASS: borderless fullscreen and back keep presenting at the drawable size");

    /* Minimized: presenting is skipped without error; restoring recreates the swapchain. */
    SDL_MinimizeWindow(s_vk.window);
    tb_win_pump(1000);
    tb_win_present(target);
    SDL_RestoreWindow(s_vk.window);
    tb_win_pump(1500);
    tb_win_present(target);
    tb_win_pump(100);
    tb_win_present(target);
    tb_win_check_extent("restored");
    puts("PASS: minimize and restore keep the swapchain usable");

    vk_eng_texture_release(NULL, texture);
    vk_eng_color_target_release(NULL, target);
    vk_eng_pipeline_release(NULL, pipeline);
    vk_eng_shutdown(NULL);
    vk_guest_shutdown();
    pvkDeviceWaitIdle(s_vk.device);
    return 0;
}
