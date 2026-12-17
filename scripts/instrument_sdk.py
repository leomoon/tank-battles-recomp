"""Generate reviewable instrumented SDK source copies without editing vendored sources."""
import argparse,hashlib,json,re
from pathlib import Path

EDITS={
 'libs/system/cellRtc.c':[
  ('s32 cellRtcGetTick(', '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/rtc_epoch.inc')+'"\n\ns32 cellRtcGetTick('),
  ('    struct tm t = datetime_to_tm(&dt_g);\n#ifdef _WIN32\n    time_t tt = _mkgmtime(&t);\n#else\n    time_t tt = timegm(&t);\n#endif\n\n    rtc_tick_write(pTick, time_t_to_tick((s64)tt) + dt_g.microsecond);\n    return CELL_OK;', '    return tb_rtc_get_tick(&dt_g, pTick);')],
 'runtime/syscalls/sys_semaphore.c':[
 ('    int64_t r = sys_semaphore_wait_impl(ctx);',
  '''    const uint64_t tb_start = PS3_FT_ON() ? ps3_ft_now() : 0;
    const uint32_t tb_sem = (uint32_t)ctx->gpr[3];
    int64_t r = sys_semaphore_wait_impl(ctx);
    if (tb_start) ps3_ft_span(TB_FT_SEMAPHORE_WAIT, (uint32_t)ctx->thread_id,
                              tb_sem, (uint32_t)r, tb_start, ps3_ft_now());'''),
 ('int64_t sys_semaphore_post(ppu_context* ctx)\n{',
  '''static int64_t tb_semaphore_post_impl(ppu_context* ctx);
int64_t sys_semaphore_post(ppu_context* ctx)
{
    const uint64_t start = PS3_FT_ON() ? ps3_ft_now() : 0;
    const uint32_t sem = (uint32_t)ctx->gpr[3], count = (uint32_t)ctx->gpr[4];
    const int64_t result = tb_semaphore_post_impl(ctx);
    if (start && !result) ps3_ft_span(TB_FT_SEMAPHORE_POST, (uint32_t)ctx->thread_id,
                                     sem, count, start, ps3_ft_now());
    return result;
}
static int64_t tb_semaphore_post_impl(ppu_context* ctx)
{''')],
 'libs/network/sceNpTrophy.c':[
 ('    int in_use;\n} TrophyHandle;', '    int in_use;\n    int aborted;\n} TrophyHandle;'),
 ('static TrophyHandle  s_handles[SCE_NP_TROPHY_MAX_HANDLES + 1];',
  '''static TrophyHandle  s_handles[SCE_NP_TROPHY_MAX_HANDLES + 1];

static s32 tb_trophy_handle_error(SceNpTrophyHandle handle)
{
    if (!s_trophy_initialized) return SCE_NP_TROPHY_ERROR_NOT_INITIALIZED;
    if (handle <= 0 || handle > SCE_NP_TROPHY_MAX_HANDLES || !s_handles[handle].in_use)
        return SCE_NP_TROPHY_ERROR_INVALID_HANDLE;
    return __atomic_load_n(&s_handles[handle].aborted, __ATOMIC_ACQUIRE)
        ? SCE_NP_TROPHY_ERROR_ABORT : CELL_OK;
}

s32 tb_trophy_abort_handle(SceNpTrophyHandle handle)
{
    const s32 error = tb_trophy_handle_error(handle);
    if (error && error != (s32)SCE_NP_TROPHY_ERROR_ABORT) return error;
    /* Trophy work is synchronous here; the permanent aborted state prevents
     * further operations until this handle is destroyed and recreated. */
    __atomic_store_n(&s_handles[handle].aborted, 1, __ATOMIC_RELEASE);
    return CELL_OK;
}'''),
 ('            s_handles[i].in_use = 1;',
  '            s_handles[i].in_use = 1;\n            __atomic_store_n(&s_handles[i].aborted, 0, __ATOMIC_RELEASE);'),
 ('    if (!s_handles[handle].in_use) return SCE_NP_TROPHY_ERROR_INVALID_HANDLE;',
  '''    if (!s_handles[handle].in_use) return SCE_NP_TROPHY_ERROR_INVALID_HANDLE;
    if (__atomic_load_n(&s_handles[handle].aborted, __ATOMIC_ACQUIRE)) {
        s_contexts[context].registered = 0;
        return SCE_NP_TROPHY_ERROR_ABORT;
    }''')],
 'libs/system/cellMsgDialog.c':[(
  'static int                   s_dialog_open = 0;',
  'static int                   s_dialog_open = 0;\nint tb_system_dialog_active(void) { return s_dialog_open; }'),
 ('            result = CELL_MSGDIALOG_BUTTON_NONE;',
  # This is the headless USER dismissal only. A title-driven Close() still
  # returns NONE; progress notices still wait for Close/Abort. Tank Battles
  # maps NONE to result 4 and keeps waiting after a disconnect; ESCAPE
  # completes its cancellable notice and returns to the menu.
  '            result = (type & CELL_MSGDIALOG_TYPE_DISABLE_CANCEL_ON)\n                ? CELL_MSGDIALOG_BUTTON_NONE : CELL_MSGDIALOG_BUTTON_ESCAPE;'),
 ('            printf("[cellMsgDialog] Auto-responding: NONE (no buttons)\\n");',
  '            printf("[cellMsgDialog] Auto-responding: %s (no buttons)\\n",\n                   result == CELL_MSGDIALOG_BUTTON_ESCAPE ? "ESCAPE" : "NONE");'),
 ('        queue_dialog_callback(cb, CELL_MSGDIALOG_BUTTON_NONE, s_userdata);',
  '        queue_dialog_callback(cb, (s_type & CELL_MSGDIALOG_TYPE_DISABLE_CANCEL_ON)\n            ? CELL_MSGDIALOG_BUTTON_NONE : CELL_MSGDIALOG_BUTTON_ESCAPE, s_userdata);')],
 'runtime/syscalls/sys_ppu_thread.c':[(
  '    if (priority < 256)\n        SetThreadPriority(t->host_thread, THREAD_PRIORITY_ABOVE_NORMAL);',
  '    /* Tank Battles SurMixer producers use guest priorities 400..404.\n     * Preserve their precedence over the main thread (1001) on Windows. */\n    if (priority < 512) {\n        SetThreadPriority(t->host_thread, THREAD_PRIORITY_ABOVE_NORMAL);\n        if (getenv("AUDIO_RATE")) fprintf(stderr,"[audio-priority] guest=%d host=%d name=%s\\n",\n            priority,GetThreadPriority(t->host_thread),t->name);\n    }')],
 'libs/video/rsx_texture_layout.c': [('void rsx_texture_decode(void* dst, u32 dst_pitch,', 'void tb_texture_decode_reference(void* dst, u32 dst_pitch,')],
 'runtime/syscalls/sys_fs.c':[(
  '    FILE* fp = fopen(host_path, mode);\n    const int open_errno = errno;',
  '    struct stat tb_directory;\n    if (stat(host_path, &tb_directory) == 0 && (tb_directory.st_mode & S_IFMT) == S_IFDIR)\n        return (int64_t)(int32_t)CELL_EISDIR;\n    FILE* fp = fopen(host_path, mode);\n    const int open_errno = errno;')],
 'libs/filesystem/cellFs.c':[(
  '    const char* mode = flags_to_mode(flags);\n    FILE* fp = fopen(host_path, mode);',
  '    HOST_STAT_T tb_directory;\n    if (HOST_STAT(host_path, &tb_directory) == 0 && (tb_directory.st_mode & S_IFMT) == S_IFDIR)\n        return (s32)CELL_EISDIR;\n    const char* mode = flags_to_mode(flags);\n    FILE* fp = fopen(host_path, mode);')],
 'libs/system/cellGame.c':[('static char s_content_path[CELL_GAME_PATH_MAX] = "./gamedata/dev_hdd0/game";','/* Host paths (the repository can live anywhere) need more than the 128-byte\n * guest limit CELL_GAME_PATH_MAX: a truncated host USRDIR path created stray\n * prefix directories such as USR or USRD. Guest-visible paths keep the limit. */\n#define TB_HOST_PATH_MAX 4096\nstatic char s_content_path[TB_HOST_PATH_MAX] = "./gamedata/dev_hdd0/game";'),
 ('static char s_content_info_path[CELL_GAME_PATH_MAX] = "";\nstatic char s_usrdir_path[CELL_GAME_PATH_MAX] = "";\nstatic char s_tmp_path[CELL_GAME_PATH_MAX] = "";','static char s_content_info_path[TB_HOST_PATH_MAX] = "";\nstatic char s_usrdir_path[TB_HOST_PATH_MAX] = "";\nstatic char s_tmp_path[TB_HOST_PATH_MAX] = "";'),
 ('static void ensure_dirs(const char* path)\n{\n    char tmp[CELL_GAME_PATH_MAX];','static void ensure_dirs(const char* path)\n{\n    char tmp[TB_HOST_PATH_MAX];'),
 ('static s32 content_free_kb(void)\n{\n    char path[CELL_GAME_PATH_MAX];','static s32 content_free_kb(void)\n{\n    char path[TB_HOST_PATH_MAX];'),
 ('    char path[CELL_GAME_PATH_MAX];\n    snprintf(path, sizeof(path), "%s/%s", content_root(), check_dir);','    char path[TB_HOST_PATH_MAX];\n    snprintf(path, sizeof(path), "%s/%s", content_root(), check_dir);'),
 ('    char path[CELL_GAME_PATH_MAX];\n    snprintf(path, sizeof(path), "%s/%s", content_root(), create_dir);','    char path[TB_HOST_PATH_MAX];\n    snprintf(path, sizeof(path), "%s/%s", content_root(), create_dir);'),
 ('    char usrdir[CELL_GAME_PATH_MAX];\n    snprintf(usrdir, sizeof(usrdir), "%s/USRDIR", path);','    char usrdir[TB_HOST_PATH_MAX];\n    snprintf(usrdir, sizeof(usrdir), "%s/USRDIR", path);'),
 (
  '            extern const char* ppu_vfs_root;\n            char vpath[CELL_GAME_PATH_MAX];\n            snprintf(vpath, sizeof vpath, "%s/game/%s/USRDIR", ppu_vfs_root, s_check_dir);\n            ensure_dirs(vpath);',
  '            /* Only for a disc-style VFS root with no separate HDD0 mount. Here the\n             * VFS root is the installed, read-only title folder and /dev_hdd0 is\n             * PS3_HDD0_ROOT (already created above), so this made\n             * NPUB30154/game/NPUB30154/USRDIR inside the game. */\n            extern const char* ppu_vfs_root;\n            const char* tb_hdd0 = getenv("PS3_HDD0_ROOT");\n            if (!tb_hdd0 || !*tb_hdd0) {\n            char vpath[TB_HOST_PATH_MAX];\n            snprintf(vpath, sizeof vpath, "%s/game/%s/USRDIR", ppu_vfs_root, s_check_dir);\n            ensure_dirs(vpath);\n            }')],
 'libs/input/cellPad.c':[
 ('    if (!pad_host_window_focused()) {',
  '    if (tb_friends_keyboard_captured() || !pad_host_window_focused()) {\n        (void)tb_keyboard_take();'),
 ('    u16 btns = 0;\n    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)',
  '    u16 btns = (u16)tb_keyboard_peek();\n    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++)'),
 ('    if (!s_host_state[0].connected) pad_poll_keyboard();',
  '''    if (!s_host_state[0].connected) pad_poll_keyboard();
    else {
        /* Keyboard and a physical controller share local player one. Poll
         * into a neutral report so keyboard focus loss cannot erase the pad. */
        const PadHostState physical = s_host_state[0];
        memset(&s_host_state[0], 0, sizeof s_host_state[0]);
        s_host_state[0].analog_lx = s_host_state[0].analog_ly = 128;
        s_host_state[0].analog_rx = s_host_state[0].analog_ry = 128;
        pad_poll_keyboard();
        const PadHostState keyboard = s_host_state[0];
        s_host_state[0] = physical;
        s_host_state[0].buttons |= keyboard.buttons;
        if (keyboard.analog_lx != 128) s_host_state[0].analog_lx = keyboard.analog_lx;
        if (keyboard.analog_ly != 128) s_host_state[0].analog_ly = keyboard.analog_ly;
        if (keyboard.trigger_l2 > physical.trigger_l2) s_host_state[0].trigger_l2 = keyboard.trigger_l2;
        if (keyboard.trigger_r2 > physical.trigger_r2) s_host_state[0].trigger_r2 = keyboard.trigger_r2;
    }'''),
 ('    if (off) return;\n\n    PadHostState* hs = &s_host_state[0];',
  '    { static int last=-1; if(getenv("TB_INPUT_TRACE") && last!=off) { fprintf(stderr,"[cellPad] keyboard disabled=%d\\n",off); last=off; } }\n    if (off) { (void)tb_keyboard_take(); return; }\n    if (getenv("TB_INPUT_TRACE")) { static int last=-1; static unsigned n; int state=pad_host_window_focused() | (pad_key_down(PADKEY_Z)<<1) | (pad_key_down(PADKEY_X)<<2) | (pad_key_down(PADKEY_DOWN)<<3); if(state!=last && n++<64) { fprintf(stderr,"[cellPad] keyboard focus/Z/X/Down bits=0x%x\\n",state); last=state; } }\n\n    PadHostState* hs = &s_host_state[0];'),
 ('    if (!s_sdl_inited) {',
  '    /* PS button prompts refer to physical positions, including Nintendo-mode pads. */\n    SDL_SetHint("SDL_GAMECONTROLLER_USE_BUTTON_LABELS", "0");\n    if (!s_sdl_inited) {'),
 ('        const char* name = SDL_GameControllerName(gc);',
  '        const char* name = SDL_GameControllerName(gc);\n        char* tb_mapping = SDL_GameControllerMapping(gc);\n        fprintf(stderr, "[cellPad] SDL mapping: %s; use_button_labels=%s\\n", tb_mapping ? tb_mapping : "?", SDL_GetHint("SDL_GAMECONTROLLER_USE_BUTTON_LABELS"));\n        SDL_free(tb_mapping);'),
 ('        s_host_state[i].buttons = btns;\n\n        /* Analog sticks */',
  '        s_host_state[i].buttons = btns;\n        tb_input_sample(0,(uint32_t)i,btns);\n\n        /* Analog sticks */'),
 ('emit:\n    /* A non-zero len',
  'emit:\n    if (data->len > 0 && port_no == 0) tb_keyboard_ack((uint32_t)data->button[CELL_PAD_BTN_OFFSET_DIGITAL1] | ((uint32_t)data->button[CELL_PAD_BTN_OFFSET_DIGITAL2] << 8));\n    if (data->len > 0) tb_input_sample(1,port_no,(uint32_t)data->button[CELL_PAD_BTN_OFFSET_DIGITAL1] | ((uint32_t)data->button[CELL_PAD_BTN_OFFSET_DIGITAL2] << 8));\n    /* A non-zero len')],
 'libs/audio/cellAudio.c':[(
 ('    SDL_PauseAudioDevice(s_sdl_audio_dev, 0); /* Start playback */'),
 ('    SDL_PauseAudioDevice(s_sdl_audio_dev, 0); /* Start playback */\n    if(getenv("TB_GAMEPLAY_TIMING")) fprintf(stderr,"[gameplay-audio] driver=%s rate=%d channels=%u samples=%u format=0x%X\\n",SDL_GetCurrentAudioDriver(),have.freq,have.channels,have.samples,have.format);')
 )],
 'runtime/ppu/ppu_fs.cpp':[(
  '    size_t n = fread(vm_base + buf, 1, (size_t)nbytes, f);',
  '    size_t n = fread(vm_base + buf, 1, (size_t)nbytes, f);\n    tb_resource_read(fileno(f),(uint64_t)fpos_before,vm_base+buf,n,buf);')],
 'libs/filesystem/edat.c':[
 ('    fclose(in);\n    fclose(out);\n\n    if (rc == 0)',
  '    fclose(in);\n    if (fclose(out) != 0 && rc == 0) rc = -12;\n\n    if (rc == 0)'),
 ('const char* edat_resolve(const char* host_path, char* buf, size_t cap)',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/edat_cache.inc')+'"\nstatic const char* tb_original_edat_resolve(const char* host_path, char* buf, size_t cap)')],
 'libs/video/rsx_draw_engine.c':[
 ('static void dc_fetch(const rsx_vertex_layout_plan* layout, int allow_remap)',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/index_remap_cache.inc')+'"\nstatic void dc_fetch(const rsx_vertex_layout_plan* layout, int allow_remap)'),
 ('rsx_vertex_remap_build(&dc.ref_remap, dc.refs, dc.n_refs, &unique)', 'tb_remap_build(&dc.ref_remap, dc.refs, dc.n_refs, &unique)'),
 ('        u8* src = rows + (size_t)r * n * bpp;\n        if (bpp == 8u) {',
  '        u8* src = tb_cached ? (u8*)tb_cached+(size_t)r*s->w*bpp : rows+(size_t)r*n*bpp;\n        if (!tb_cached && bpp == 8u) {'),
 ('        } else if (!rgba) {\n            eng_row_convert(src, src, n, 0, 1);',
  '        } else if (!tb_cached && !rgba) {\n            eng_row_convert(src, src, n, 0, 1);'),

 ('static void eng_row_convert(u8* dst, const u8* src, u32 w, int rgba, int to_guest)',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/color_readback_cache.inc')+'"\nstatic void eng_row_convert(u8* dst, const u8* src, u32 w, int rgba, int to_guest)'),
 ('    g.be->submit_and_wait(g.be->user, RSX_BE_FLUSH_GUEST_REFERENCE);\n    g.be->readback(g.be->user, s->handle, x, y, n, h, rows, n * bpp);',
  '    const u8* tb_cached=tb_color_readback_rows(s,x,y,n,h,bpp);\n    if(!tb_cached) {\n    g.be->submit_and_wait(g.be->user, RSX_BE_FLUSH_GUEST_REFERENCE);\n    g.be->readback(g.be->user, s->handle, x, y, n, h, rows, n * bpp);\n    }'),
 ('void rsx_draw_engine_shutdown(void)\n{', 'void rsx_draw_engine_shutdown(void)\n{\n    tb_remap_reset();\n    tb_color_readback_reset();'),
 ('static int eng_zdepth_to_guest(u32 slot)\n{', 'static int eng_zdepth_to_guest(u32 slot)\n{\n    TB_DEPTH_COST("depth-to-guest",(uint64_t)g.zdepths[slot].used_w*g.zdepths[slot].used_h*(g.zdepths[slot].zfmt==1?2:4),g.frames);'),
 ('void rsx_draw_engine_guest_read(u32 location, u32 offset, u32 pitch, u32 w, u32 h)\n{', '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/depth_guest_read.inc')+'"\nvoid rsx_draw_engine_guest_read(u32 location, u32 offset, u32 pitch, u32 w, u32 h)\n{\n    if(tb_depth_guest_read(location,offset,pitch,w,h))return;'),
 ('static u32 eng_zdepth_as_color(u32 slot, const rsx_dsp_texture* t)\n{',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/depth_path_trace.inc')+'"\nstatic u32 eng_zdepth_as_color(u32 slot, const rsx_dsp_texture* t)\n{\n    TB_DEPTH_COST("depth-as-color",(uint64_t)t->width*t->height*(g.zdepths[slot].zfmt==1?2:4),g.frames);\n    tb_depth_trace(slot,t);'),
 ('    s->w = want_w; s->h = want_h; s->fmt = want_fmt; s->aa_grid = aa_grid;',
  '    s->w = want_w; s->h = want_h; s->fmt = want_fmt; s->aa_grid = aa_grid;\n    if(getenv("TB_GAMEPLAY_TIMING")) fprintf(stderr,"[gameplay-surface] %ux%u fmt=%u aa_grid=0x%X\\n",want_w,want_h,(unsigned)want_fmt,aa_grid);'),
 ('static void eng_textures_touch(u32 location, u32 offset, u32 bytes)\n{\n    for (u32 i = 0; i < g.n_textures; i++) {\n        eng_texture* e = &g.textures[i];\n        if (e->location == location && e->offset >= offset && e->offset - offset < bytes) {\n            e->last_hash_frame = g.frames - 1u;\n            e->last_full_frame = g.frames - ENG_TEXHASH_FULL_EVERY;   /* hash it all */\n            e->rewritten = 1;\n        }\n    }\n}',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/rsx_texture_coherence.inc')+'"'),
 ('    const eng_surface* s = &g.surfaces[slot];\n    const u32 bpp = eng_transfer_bpp(s->fmt);\n    /* The transfer counts 32-bit pixels',
  '    const eng_surface* s = &g.surfaces[slot];\n    /* A retained target can overlap an allocation now owned by guest textures.\n     * Only GPU-produced bytes may supersede the authoritative guest copy. */\n    if (!s->guest_dirty) return;\n    const u32 bpp = eng_transfer_bpp(s->fmt);\n    /* The transfer counts 32-bit pixels'),
 ('    if (!g.ready || !g.be->color_target_write || !pitch || !w || !h) return;',
  '    if (!g.ready || !pitch || !w || !h) return;\n    const u64 tb_bytes=(u64)(h-1)*pitch+(u64)w*4;\n    if (tb_bytes<=0xFFFFFFFFu) tb_rsx_memory_written(location,offset,(u32)tb_bytes);\n    if (!g.be->color_target_write) return;'),
 ('    g.be->color_target_write(g.be->user, s->handle, x, y, w, h, rows, w * 4u);',
  '    g.be->color_target_write(g.be->user, s->handle, x, y, w, h, rows, w * 4u);\n    g.surfaces[slot].color_serial=++g.write_serial;\n    g.surfaces[slot].guest_dirty=0;'),
 ('static u32 eng_present_surface(u32 buffer_id)',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/rsx_scanout.inc')+'"\n#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/rsx_trace.inc')+'"\n\nstatic u32 eng_present_surface(u32 buffer_id)'),
 ('                return i;\n    }\n    return eng_current_surface();',
  '                return i;\n        const char* enabled=getenv("GCM_SCANOUT_SURFACES");\n        if (!enabled || atoi(enabled)) return tb_scanout_surface(d);\n    }\n    return eng_current_surface();'),
 ('    pd_present(target);', '    tb_scanout_sample(buffer_id,target,g.surfaces[target].offset);\n    tb_frame_order(buffer_id,g.surfaces[target].offset,g.surfaces[target].color_serial,g.frames);\n    pd_present(target);'),
 ('void rsx_draw_engine_note_flip(u32 buffer_id)\n{\n    g.last_flip_buffer = buffer_id & 7u;\n}',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/page_census_arm.inc')+'"\nvoid rsx_draw_engine_note_flip(u32 buffer_id)\n{\n    g.last_flip_buffer = buffer_id & 7u;\n    tb_fps_guest_flip();\n    tb_trace_boundary();\n    tb_page_census_arm();\n}'),
 ('    rsx_dispatch_method(&g.rsx, m, arg);', '    tb_trace_method(0,m,arg);\n    rsx_dispatch_method(&g.rsx, m, arg);'),
 ('            g.be->texture_upload(g.be->user, handle, f, m, lv[m].w, lv[m].h,',
  '            if (!f && !m) tb_rsx_texture_capture(location,offset,fmt,w,h,pitch,face,tl->face_bytes,g.tex_staging,tl->dst_row_bytes,tl->rows);\n            g.be->texture_upload(g.be->user, handle, f, m, lv[m].w, lv[m].h,')],
 'libs/video/cellGcmSys.c':[
 ('    if (waiting) s_flip_tick_seq = s_flip_req_seq;',
  '''    if (waiting) {
        s_flip_tick_seq = s_flip_req_seq;
        if (PS3_FT_ON()) { const uint64_t t = ps3_ft_now();
            ps3_ft_span(TB_FT_FLIP_TICK, 0, s_flip_tick_seq, s_fifo_flips_reached, t, t); }
    }'''),
 ('                       ps3_ft_span(PS3_FT_FLIP_REQ, 0, bufferId, (uint32_t)in_fifo, t, t); }',
  '''                       ps3_ft_span(PS3_FT_FLIP_REQ, 0, bufferId, (uint32_t)in_fifo, t, t);
                       ps3_ft_span(TB_FT_FLIP_SEQUENCE, 0, s_flip_req_seq, bufferId, t, t); }'''),
 ('                               ps3_ft_span(PS3_FT_FLIP_FIFO, 0, w & 7u, 0, t, t); }',
  '''                               ps3_ft_span(PS3_FT_FLIP_FIFO, 0, w & 7u, 0, t, t);
                               ps3_ft_span(TB_FT_FLIP_EXECUTED, 0, s_flip_req_seq, w & 7u, t, t); }'''),
 ('        g_ps3_guest_caller(s_vblank_handler_opd, (uint64_t)s_vblank_count,\n                           0, 0, 0, 0, 0, 0, 0);',
  '''        const uint64_t tb_start = PS3_FT_ON() ? ps3_ft_now() : 0;
        const u32 tb_count = s_vblank_count;
        g_ps3_guest_caller(s_vblank_handler_opd, (uint64_t)s_vblank_count,
                           0, 0, 0, 0, 0, 0, 0);
        if (tb_start) ps3_ft_span(TB_FT_GCM_CALLBACK, 0, tb_count, 1, tb_start, ps3_ft_now());'''),
 ('            g_ps3_guest_caller(s_flip_handler_opd, 1, 0, 0, 0, 0, 0, 0, 0);',
  '''            const uint64_t tb_start = PS3_FT_ON() ? ps3_ft_now() : 0;
            const u32 tb_seq = s_flip_tick_seq;
            g_ps3_guest_caller(s_flip_handler_opd, 1, 0, 0, 0, 0, 0, 0, 0);
            if (tb_start) ps3_ft_span(TB_FT_GCM_CALLBACK, 0, tb_seq, 2, tb_start, ps3_ft_now());'''),
 ('    extern u32 g_rsx_last_reference;\n    /* #466:',
  '    extern u32 g_rsx_last_reference;\n    if ((m==0x0050u || m==0x0104u || m==0x1D70u || m==0x1D74u || m==0x1800u) && rsx_draw_engine_enabled()) rsx_draw_engine_flush();\n    /* #466:'),
 ('                        atomic_thread_fence(memory_order_release);\n                        vm_write32(la, v);',
  '                        tb_publication_flush();\n                        atomic_thread_fence(memory_order_release);\n                        vm_write32(la, v);'),
 ('    if (!gcm_ctx_room(ctx, 8)) return 0;',
  '    if (s_seg_size && ctx==s_gcm_context_ea) {\n        if (!gcm_ctx_room(ctx,8)) return 0;\n    } else if ((u64)vm_read32(ctx+8)+8u>vm_read32(ctx+4)) return 0;\n    /* A flip needs eight actual bytes, not the recycle heuristic\'s 4 KiB reserve. */'),
 ('static void gcm_set_current_display_buffer(u32 bufferId)\n{',
  'static void gcm_set_current_display_buffer(u32 bufferId)\n{\n    tb_frame_event(1,bufferId,0,0,0);'),
 ('static s32 gcm_flip_request(u32 bufferId, int in_fifo)\n{',
  'static s32 gcm_flip_request(u32 bufferId, int in_fifo)\n{\n    tb_frame_event(0,bufferId,s_fifo_getoff,vm_read32(GCM_CONTROL_GUEST_ADDR),(u32)in_fifo);'),
 ('    rsx_draw_engine_guest_wrote(loc, s_gcm2d.dst_offset + y0 * dst_pitch + x0 * 4u, dst_pitch,',
  '    const u32 tb_offset=s_gcm2d.dst_offset+y0*dst_pitch+x0*4u;\n    for(u32 tb_i=0;tb_i<CELL_GCM_MAX_DISPLAY_BUFFER_NUM;++tb_i) {\n        const CellGcmDisplayInfo* tb_d=&s_display_buffers[tb_i];\n        if(s_display_buffer_set[tb_i] && loc==RSX_LOCATION_LOCAL && tb_offset>=tb_d->offset &&\n           (u64)tb_offset<(u64)tb_d->offset+(u64)tb_d->pitch*tb_d->height)\n            tb_frame_event(2,tb_i,tb_offset,x1-x0,y1-y0);\n    }\n    rsx_draw_engine_guest_wrote(loc, s_gcm2d.dst_offset + y0 * dst_pitch + x0 * 4u, dst_pitch,'),
 ('    const int wdiag = gcm_word_diag();',
  '    const int wdiag = gcm_word_diag();\n    int tb_packet_wait=0;'),
 ('            u32 subch  = (w >> 13) & 7;',
  '            u32 subch  = (w >> 13) & 7;\n            /* PUT can publish a method in pieces. Never consume its unpublished tail. */\n            if (s_fifo_getoff<put && (u64)s_fifo_getoff+4u+(u64)count*4u>put) {\n                static unsigned tb_partial_logs;\n                if (PS3_LOG_FIRST(tb_partial_logs,4)) fprintf(stderr,"[cellGcmSys] waiting for method tail: GET=%08X PUT=%08X words=%u\\n",s_fifo_getoff,put,count);\n                tb_packet_wait=1;\n                break;\n            }'),
 ('      if (s_sema_blocked_pass || s_park_pass || s_report_hold_pass) {',
  '      if (s_sema_blocked_pass || s_park_pass || s_report_hold_pass || tb_packet_wait) {'),
 ('        if (!strcmp(why, "flip") && s_fifo_getoff != put) head_consumed = 0;',
  '        if ((!strcmp(why, "flip") && s_fifo_getoff != put) || tb_packet_wait) head_consumed = 0;'),
 ('    if (s_gcm_ctx_out_ea && !(s_seg_size && vm_read32(s_gcm_ctx_out_ea) == s_gcm_context_ea)) {',
  '''    /* Tank Battles owns and rotates this context through command-buffer
     * segments in func_0026F148. A transient current > end does not mean its
     * callback declined recycling. Rewinding it from the walker races the
     * writer and can discard a queued flip and its completion semaphore.
     * Only the runtime's own callback permits runtime context recycling. */
    const u32 tb_recycle_ctx=s_gcm_ctx_out_ea ? vm_read32(s_gcm_ctx_out_ea) : 0;
    const u32 tb_recycle_cb=tb_recycle_ctx ? vm_read32(tb_recycle_ctx+12) : 0;
    if (tb_recycle_cb && vm_read32(tb_recycle_cb)==GCM_FIFO_CALLBACK_SENTINEL_EA &&
        !(s_seg_size && tb_recycle_ctx==s_gcm_context_ea)) {'''),
 ('                  if (eng) rsx_draw_engine_method((subch << 13) | m, vm_read32(dea)); }',
  '                  const u32 tb_full=(subch<<13)|m;\n                  if (eng && (subch==0 || (subch==1 && !s1_2d) ||\n                      tb_full==0xE920u || tb_full==0xE924u || tb_full==0xE944u ||\n                      tb_full==0xEB00u || tb_full==0xEB04u))\n                      rsx_draw_engine_method(tb_full,vm_read32(dea)); } /* Keep 2D state out of NV4097. */'),
 ('          } }\n        { static int _n = 0; static int cap = -1;',
  '          } }\n        tb_rsx_memory_written(RSX_LOCATION_LOCAL,s_nv309e.offset,out_w*out_h*4u);\n        { static int _n = 0; static int cap = -1;'),
 ('    if (v < 0) v = getenv("GCM_FLIPCB_ONTICK") ? 1 : 0;',
  '    if (v < 0) { const char* e=getenv("GCM_FLIPCB_ONTICK"); v=e ? atoi(e)!=0 : 1; } /* One callback at completion. */'),
 ('    if (v < 0) { const char* e = getenv("GCM_HANDLER_THREAD"); v = (e && *e && *e != \'0\') ? 1 : 0; }',
  '    if (v < 0) { const char* e = getenv("GCM_HANDLER_THREAD"); v = e ? (*e && *e != \'0\') : 1; } /* Deliver while the PPU waits. */'),
 ('static void gcm_2d_method(u32 subch, u32 method, u32 data)\n{',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/rsx_memory_copy.inc')+'"\n\nstatic void gcm_2d_method(u32 subch, u32 method, u32 data)\n{\n    tb_rsx_transfer_trace(subch,method,data);\n    if (subch == 1) { tb_m2mf_method(method, data); return; }'),
 ('s1_2d = e ? atoi(e) : 0;', 's1_2d = e ? atoi(e) : 1; /* Tank Battles: default NV0039 binding. */'),
 ('                u32 m = (type == 0) ? method + i * 4 : method;\n                /* GCM_SET_USER_COMMAND',
  '                u32 m = (type == 0) ? method + i * 4 : method;\n                if (subch == 1 && s1_2d) { gcm_2d_method(subch, m, vm_read32(dea)); continue; }\n                /* GCM_SET_USER_COMMAND')],
 'libs/video/rsx_vulkan_backend.c':[
 ('    if (!vk_env_on("PS3RECOMP_VK_WINDOW")) return;\n    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {',
  '    if (!vk_env_on("PS3RECOMP_VK_WINDOW")) return;\n#ifdef __linux__\n    if (getenv("WAYLAND_DISPLAY")) SDL_SetHint(SDL_HINT_VIDEODRIVER, "wayland,x11");\n#endif\n#ifdef __APPLE__\n    tb_apple_vulkan_prepare_sdk(); /* SDL must load the same Vulkan loader as this backend. */\n#endif\n    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {'),
 ('    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,',
  '#ifdef __APPLE__\n    VK_LOG("macOS Vulkan loader: %s\\n", tb_vk_loader_path);\n#endif\n    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,'),
 ('    VkResult ir = pvkCreateInstance(&ci, NULL, &s_vk.instance);\n    if (ir != VK_SUCCESS && s_vk.windowed) {',
  '#ifdef __APPLE__\n    const char* tb_inst_names[32];\n    tb_vk_apple_instance(pvkGetInstanceProcAddr, &ci, tb_inst_names, 32);\n#endif\n    VkResult ir = pvkCreateInstance(&ci, NULL, &s_vk.instance);\n    if (ir != VK_SUCCESS && s_vk.windowed) {'),
 ('        ci.ppEnabledExtensionNames = NULL;\n        ir = pvkCreateInstance(&ci, NULL, &s_vk.instance);',
  '        ci.ppEnabledExtensionNames = NULL;\n#ifdef __APPLE__\n        tb_vk_apple_instance(pvkGetInstanceProcAddr, &ci, tb_inst_names, 32);\n#endif\n        ir = pvkCreateInstance(&ci, NULL, &s_vk.instance);'),
 ('    if (ir != VK_SUCCESS) { VK_LOG("vkCreateInstance failed (VkResult %d)\\n", (int)ir); return -1; }',
  '    if (ir != VK_SUCCESS) { VK_LOG("vkCreateInstance failed (VkResult %d)\\n", (int)ir);\n#ifdef __APPLE__\n        if (ir == VK_ERROR_INCOMPATIBLE_DRIVER) VK_LOG("the loader found no MoltenVK driver; install molten-vk, bundle MoltenVK_icd.json, or set VK_DRIVER_FILES\\n");\n#endif\n        return -1; }'),
 ('    float prio = 1.0f;\n    VkDeviceQueueCreateInfo qci',
  '#ifdef __APPLE__\n    tb_vk_apple_audit(pvkGetInstanceProcAddr, s_vk.instance, s_vk.phys);\n#endif\n    float prio = 1.0f;\n    VkDeviceQueueCreateInfo qci'),
 ('    static const char* dev_exts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };',
  '    const char* dev_exts[2];\n    u32 dev_ext_n = 0;\n    if (s_vk.windowed) dev_exts[dev_ext_n++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;\n#ifdef __APPLE__\n    /* A portability device must enable the subset extension it advertises. */\n    if (vk_has_device_extension(s_vk.phys, "VK_KHR_portability_subset")) dev_exts[dev_ext_n++] = "VK_KHR_portability_subset";\n#endif'),
 ('                               .enabledExtensionCount = s_vk.windowed ? 1u : 0u,\n                               .ppEnabledExtensionNames = s_vk.windowed ? dev_exts : NULL,',
  '                               .enabledExtensionCount = dev_ext_n,\n                               .ppEnabledExtensionNames = dev_ext_n ? dev_exts : NULL,'),
 ('    Uint32 flags = SDL_WINDOW_VULKAN | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;',
  '    Uint32 flags = SDL_WINDOW_VULKAN | SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;'),
 ('static void vk_present_window(void)',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/vulkan_fxaa.inc')+'"\nstatic void vk_present_window(void)'),
 ('    pvkCmdBlitImage(cb, s_vk.color.img, VK_IMAGE_LAYOUT_GENERAL,',
  '    const VkImage window_source = tb_fxaa_window_source(cb);\n    pvkCmdBlitImage(cb, window_source, VK_IMAGE_LAYOUT_GENERAL,'),
 ('VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) return -1;',
  'VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) return -1;'),
 ('X(vkCmdSetStencilReference) X(vkCmdSetDepthBounds)',
  'X(vkCmdSetStencilReference) X(vkCmdSetDepthBounds) X(vkCmdSetDepthBias)'),
 ('    float        depth_bounds[2];     /* min, max for the next draw */',
  '    float        depth_bounds[2];     /* min, max for the next draw */\n    float        depth_bias, depth_slope;'),
 ('static VkPipeline vk_eng_variant(vk_eng_pipe* P, u32 topo_idx)',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/vulkan_depth_bias.inc')+'"\nstatic VkPipeline vk_eng_variant(vk_eng_pipe* P, u32 topo_idx)'),
 ('        .lineWidth = 1.0f };\n    VkPipelineMultisampleStateCreateInfo ms = {\n        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,\n        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };\n    VkStencilOpState front',
  '        .depthBiasEnable = VK_TRUE,\n        .lineWidth = 1.0f };\n    VkPipelineMultisampleStateCreateInfo ms = {\n        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,\n        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };\n    VkStencilOpState front'),
 ('    VkDynamicState dyn[4] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,\n                              VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_DEPTH_BOUNDS };',
  '    VkDynamicState dyn[5] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,\n                              VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_DEPTH_BIAS,\n                              VK_DYNAMIC_STATE_DEPTH_BOUNDS };'),
 ('        .dynamicStateCount = s_vk.depth_bounds_ok ? 4u : 3u, .pDynamicStates = dyn };',
  '        .dynamicStateCount = s_vk.depth_bounds_ok ? 5u : 4u, .pDynamicStates = dyn };'),
 ('    pvkCmdSetStencilReference(s_vk.cmd, VK_STENCIL_FACE_FRONT_AND_BACK, s_e2.stencil_ref & 0xFFu);',
  '    pvkCmdSetStencilReference(s_vk.cmd, VK_STENCIL_FACE_FRONT_AND_BACK, s_e2.stencil_ref & 0xFFu);\n    pvkCmdSetDepthBias(s_vk.cmd, s_e2.depth_bias, 0.0f, s_e2.depth_slope);'),
 ('    .set_depth_bounds     = vk_eng_set_depth_bounds,',
  '    .set_depth_bounds     = vk_eng_set_depth_bounds,\n    .set_depth_bias       = tb_vk_set_depth_bias,'),
 ('X(vkCreateGraphicsPipelines) X(vkDestroyPipeline)', 'X(vkCreateGraphicsPipelines) X(vkCreateComputePipelines) X(vkCmdDispatch) X(vkDestroyPipeline)'),
 ('static void vk_eng_shutdown(void* user)\n{', 'static void tb_depth16_shutdown(void);\nstatic void vk_eng_shutdown(void* user)\n{\n    tb_depth16_shutdown();'),
 ('/* ---- E2: pipelines and draws', '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/vulkan_depth16.inc')+'"\n/* ---- E2: pipelines and draws'),
 ('    .depth_readback       = vk_eng_depth_readback,', '    .depth_readback       = vk_eng_depth_readback,\n    .depth_as_color       = tb_vk_depth16,'),
 ('    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle)',
  '    X(vkCreateQueryPool) X(vkDestroyQueryPool) X(vkGetQueryPoolResults) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle)'),
 ('static int vk_begin(void)',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/gpu_timing.inc')+'"\n\nstatic int vk_begin(void)'),
 ('    /* A present\'s copy may still be reading the surface this frame is about',
  '    tb_gpu_begin();\n    /* A present\'s copy may still be reading the surface this frame is about'),
 ('    VK_CHECK(pvkEndCommandBuffer(s_vk.cmd), "vkEndCommandBuffer");',
  '    tb_gpu_end();\n    VK_CHECK(pvkEndCommandBuffer(s_vk.cmd), "vkEndCommandBuffer");'),
 ('    VK_CHECK(pvkWaitForFences(s_vk.device, 1, &s_vk.fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");',
  '    VK_CHECK(pvkWaitForFences(s_vk.device, 1, &s_vk.fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");\n    tb_gpu_result();'),
 ('        pvkDestroyDevice(s_vk.device, NULL);',
  '        tb_gpu_shutdown();\n        pvkDestroyDevice(s_vk.device, NULL);'),
 ('    (void)user;\n    if (!s_vk.device) return;\n    if (s_eb_pending) vk_eng_flush();',
  '    const uint64_t tb_guest_serial=tb_fps_guest_serial();\n    (void)user;\n    if (!s_vk.device) return;\n    if (s_eb_pending) vk_eng_flush();'),
 ('        vk_present_record_end(cb);',
  '        if(o) tb_completed_guest_serial=tb_guest_serial;\n        vk_present_record_end(cb);'),
 ('static void vk_window_drop(const char* why)',
  '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/fps_vulkan.inc')+'"\n\nstatic void vk_window_drop(const char* why)'),
 ('    pvkGetPhysicalDeviceFormatProperties(s_vk.phys, fmt.format, &fp);',
  '    tb_fps_swap_format=fmt.format;\n    pvkGetPhysicalDeviceFormatProperties(s_vk.phys, fmt.format, &fp);'),
 ('    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;\n    b.dstAccessMask = 0;',
  '    tb_fps_window_overlay(cb,s_vk.sc_images[idx]);\n    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;\n    b.dstAccessMask = 0;'),
 ('        vk_destroy_buffer(&s_vk.readback);',
  '        tb_fxaa_shutdown();\n        vk_destroy_buffer(&tb_fps_buffer);\n        vk_destroy_buffer(&s_vk.readback);'),
 ('    s_vk.presented++;', '    s_vk.presented++;\n    tb_frame_history(px,s_vk.width,s_vk.height,s_vk.presented);'),
 ('    vk_eng_pipe* P = &s_epipe[s_e2.pipeline - 1];\n    if (!P->used || stride != P->stride) return;',
  '    vk_eng_pipe* P = &s_epipe[s_e2.pipeline - 1];\n    if (!P->used || stride != P->stride) return;\n    { static unsigned n; static const char* dir=(const char*)-1; if (dir == (const char*)-1) dir=getenv("TB_RSX_TEXTURE_CAPTURE"); static int ready; if (dir && s_e2.tex[0] && s_eobj[s_e2.tex[0]].w == 1920 && s_eobj[s_e2.tex[0]].h == 1080) ready=1; if (dir && ready && n < 96) { char path[4096]; snprintf(path,sizeof(path),"%s/draw-%03u.bin",dir,n); FILE* f=fopen(path,"wb"); if(f){fwrite(vertices,stride,vertex_count,f);fclose(f);} snprintf(path,sizeof(path),"%s/draws.txt",dir); f=fopen(path,"a"); if(f){ fprintf(f,"%u pipe=%u vertices=%u stride=%u index=%u texture=%u mask=%x viewport=%f,%f,%f,%f scissor=%u,%u,%u,%u\\n",n,s_e2.pipeline,vertex_count,stride,index_count,s_e2.tex[0],s_e2.tex_mask,s_e2.vp[0],s_e2.vp[1],s_e2.vp[2],s_e2.vp[3],s_e2.sc[0],s_e2.sc[1],s_e2.sc[2],s_e2.sc[3]);fclose(f);} ++n; } }'),
 ('int rsx_vulkan_backend_pump_messages(void)\n{', '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/friends_input.inc')+'"\nint rsx_vulkan_backend_pump_messages(void)\n{\n    tb_vulkan_event(7,0,0,0);\n    tb_friends_sdl_sync_text();'),
 ('    while (SDL_PollEvent(&e)) {', '    while (SDL_PollEvent(&e)) {\n#ifdef __APPLE__\n        /* Mac keyboards have no physical F-keys by default: Cmd+2/3/4 act as F2/F3/F4 (friends, FPS, FXAA) and Cmd+F as F11 (fullscreen). */\n        if ((e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) && (e.key.keysym.mod & KMOD_GUI)) {\n            SDL_Keycode tb_to = e.key.keysym.sym==SDLK_2 ? SDLK_F2 : e.key.keysym.sym==SDLK_3 ? SDLK_F3 : e.key.keysym.sym==SDLK_4 ? SDLK_F4 : e.key.keysym.sym==SDLK_f ? SDLK_F11 : 0;\n            if (tb_to) { e.key.keysym.sym = tb_to; e.key.keysym.scancode = SDL_GetScancodeFromKey(tb_to); e.key.keysym.mod &= ~KMOD_GUI; }\n        }\n#endif\n        if (tb_friends_sdl_event(&e)) continue;\n        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym==SDLK_F3) tb_fps_toggle();\n        if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym==SDLK_F4 && !(e.key.keysym.mod & (KMOD_ALT | KMOD_CTRL | KMOD_GUI))) {\n            const int enabled = !tb_settings_antialiasing();\n            tb_settings_note_antialiasing(enabled);\n            tb_antialiasing_toast(enabled);\n            VK_LOG("antialiasing %s (F4)\\n", enabled ? "FXAA" : "off");\n        }\n        if (e.type == SDL_KEYDOWN && !e.key.repeat) tb_keyboard_down((uint32_t)e.key.keysym.scancode);\n        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) (void)tb_keyboard_take();\n        if (e.type == SDL_WINDOWEVENT) tb_vulkan_event(8,e.window.event,e.window.windowID,0);'),
 ('    return quit ? -1 : 0;', '    tb_friends_sdl_finish();\n    return quit ? -1 : 0;'),
 ('    return pvkCreateShaderModule(s_vk.device, &ci, NULL, out) == VK_SUCCESS ? 0 : -1;',
  '    int result = pvkCreateShaderModule(s_vk.device, &ci, NULL, out) == VK_SUCCESS ? 0 : -1;\n    if (!result) tb_vulkan_event(1,stage,words,0);\n    return result;'),
 ('    return P->variant[topo_idx];', '    if (P->variant[topo_idx]) tb_vulkan_event(4,topo_idx,P->stride,P->rt_count);\n    return P->variant[topo_idx];'),
 ('    if (!batched) { vk_submit_and_wait(); return; }', '    tb_vulkan_event(2,vertex_count,index_count,topology);\n    if (!batched) { vk_submit_and_wait(); return; }'),
 ('    r = vk_queue_present(&pi);', '    r = vk_queue_present(&pi);\n    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) { tb_fps_present(); tb_gameplay_event(1,tb_completed_guest_serial); tb_vulkan_event(3,s_vk.presented,s_vk.sc_extent.width,s_vk.sc_extent.height); }\n    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) tb_render_frame();'),
 ('    vk_eng_upload_rows(o->im.img, face, mip, w, h, tight, rows, src, row_bytes);', '    vk_eng_upload_rows(o->im.img, face, mip, w, h, tight, rows, src, row_bytes);\n    tb_vulkan_event(5,texture,w,h);'),
 ('        if (o) {\n            vk_barrier_image_on(cb, o->im.img,', '        if (o) {\n            tb_vulkan_event(6,surface,o->w,o->h);\n            vk_barrier_image_on(cb, o->im.img,'),
 ('    VK_LOG("offscreen target %ux%u ready, depth format %d (%s)\\n",',
  '    tb_vulkan_event(0,s_g.on,s_vk.eng_active,s_vk.windowed && s_vk.swapchain);\n    if (vk_env_on("PS3RECOMP_VK_WINDOW") && (!s_vk.window || !s_vk.swapchain)) return -1;\n    if (vk_env_on("PS3RECOMP_VK_GUEST_PROGRAMS") && (!s_g.on || !s_vk.eng_active)) return -1;\n    VK_LOG("offscreen target %ux%u ready, depth format %d (%s)\\n",')],
 'runtime/ppu/ppu_hle.cpp':[( '    g_last_hle_nid = nid;', '    tb_resource_hle(nid);\n    g_last_hle_nid = nid;'),( '        ps3_msf("hle:unresolved:0x%08X", nid);','        tb_execution_event(2,nid,0,(uint32_t)ctx->lr);\n        ps3_msf("hle:unresolved:0x%08X", nid);')],
 'runtime/ppu/ppu_loader.cpp':[
 ('    g_active_ctx = ctx;\n    /* BCTRL_RING','    tb_execution_event(0,(uint32_t)ctx->ctr,0,(uint32_t)ctx->lr);\n    g_active_ctx = ctx;\n    /* BCTRL_RING'),
 ('    /* Garbage virtual-call guard:', '    tb_execution_event(1,(uint32_t)ctx->ctr,0,(uint32_t)ctx->lr);\n    /* Garbage virtual-call guard:'),
 ('    if (addr == 0) {\n        /* Say so.', '    if (addr == 0) {\n        tb_execution_event(1,0,0,(uint32_t)ctx->lr);\n        /* Say so.'),
 ('        if (s_depth > 4000) {','        if (s_depth > 4000) {\n            tb_execution_event(1,addr,0,(uint32_t)ctx->lr);'),
 ('        if (fn2) {','        if (fn2) {\n            tb_execution_event(7,addr,0,toc_reg);')],
 'runtime/spu/spu_channels.c':[
 ('    if (!fn) {\n        uint32_t p0 = ctx->pc & SPU_LS_MASK;', '    if (!fn) {\n        tb_execution_event(4,ctx->pc,ctx->image_id,ctx->resident_ovl);\n        uint32_t p0 = ctx->pc & SPU_LS_MASK;'),
 ('void spu_indirect_branch(spu_context* ctx)\n{','void spu_indirect_branch(spu_context* ctx)\n{\n    tb_execution_event(5,ctx->pc,ctx->image_id,ctx->resident_ovl);')],
 'runtime/spu/spu_interp.c':[( 'uint32_t spu_interp_run_until(spu_context* ctx, uint32_t start_lsa, uint32_t stop_lsa) {','uint32_t spu_interp_run_until(spu_context* ctx, uint32_t start_lsa, uint32_t stop_lsa) {\n    tb_execution_event(3,start_lsa,ctx->image_id,ctx->resident_ovl);')],
 'runtime/spu/spu_dispatch_mt.c':[( 'void spu_indirect_branch_mt(spu_context* ctx)\n{','void spu_indirect_branch_mt(spu_context* ctx)\n{\n    tb_execution_event(5,ctx->pc,ctx->image_id,ctx->resident_ovl);')],
 'runtime/spu/spu_raw.c':[( '    int halted = spu_run_with_halt(s->entry, c);','    tb_execution_event(6,c->pc,c->image_id,c->resident_ovl);\n    int halted = spu_run_with_halt(s->entry, c);')],
}
# Profile scopes are opt-in, inclusive CPU wall time, and preserve every early return.
# Function signatures are matched in the original pinned source, not generated code.
PROFILE_FUNCTIONS = {
 'libs/video/rsx_vulkan_backend.c': {
  'vk_eng_draw': 0, 'vk_submit_and_wait': 1, 'vk_eng_translate': 2,
  'vk_eng_pipeline_create': 3, 'vk_eng_variant': 4, 'vk_eng_texture_upload': 5,
  'vk_eng_present': 6, 'vk_present_window': 7, 'vk_present_complete_locked': 8,
  'vk_dump_ppm': 9,
 },
}
def main():
 parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--sdk',required=True);parser.add_argument('--output',required=True);args=parser.parse_args()
 root=Path(args.sdk).resolve();out=Path(args.output);out.mkdir(parents=True,exist_ok=True);records=[]
 for relative,edits in EDITS.items():
  original=root/relative;text=original.read_text();digest=hashlib.sha256(original.read_bytes()).hexdigest()
  if relative in ('runtime/syscalls/sys_semaphore.c','libs/video/cellGcmSys.c'):
   text='#include "'+str(Path(__file__).resolve().parent.parent/'frame_budget.h')+'"\n#include "ps3emu/ps3_ftrace.h"\n'+text
  for function,kind in PROFILE_FUNCTIONS.get(relative,{}).items():
   pattern = r'(^static [^;{]*?\b'+function+r'\([^;{]*?\)\n\{)'
   text,n = re.subn(pattern, lambda m: m[0]+'\n    TB_RENDER_SCOPE('+str(kind)+');', text, flags=re.M)
   if n != 1: raise SystemExit('SDK profile anchor mismatch: '+function)
  for before,after in edits:
   if text.count(before)!=1:raise SystemExit('SDK anchor mismatch: '+relative)
   text=text.replace(before,after,1)
  if relative=='libs/network/sceNpTrophy.c':
   for function in ('sceNpTrophyRegisterContext','sceNpTrophyGetRequiredDiskSpace',
                    'sceNpTrophyGetGameInfo','sceNpTrophyGetTrophyInfo','sceNpTrophyUnlockTrophy',
                    'sceNpTrophyGetTrophyUnlockState','sceNpTrophyGetGameProgress'):
    pattern=r'(^s32 '+function+r'\([^;{]*\)\n\{[\s\S]*?return SCE_NP_TROPHY_ERROR_INVALID_CONTEXT;)'
    text,n=re.subn(pattern,lambda m:m[0]+'\n    const s32 tb_handle_error=tb_trophy_handle_error(handle);\n    if (tb_handle_error) return tb_handle_error;',text,count=1,flags=re.M)
    if n!=1:raise SystemExit('Trophy handle validation anchor mismatch: '+function)
  if relative=='libs/video/rsx_vulkan_backend.c':
   from submission_overlay import instrument
   text=instrument(text)
   settings_edits=[
    ('static void vk_window_open(const char* title)', '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/player_settings_hooks.inc')+'"\nstatic void vk_window_open(const char* title)'),
    ('    s_vk.window = SDL_CreateWindow(title && title[0] ? title : "ps3recomp",', '    int tb_width=(int)s_vk.width, tb_height=(int)s_vk.height;\n    tb_window_initial_size(&tb_width,&tb_height);\n    s_vk.window = SDL_CreateWindow(title && title[0] ? title : "ps3recomp",'),
    ('                                   (int)s_vk.width, (int)s_vk.height, flags);', '                                   tb_width, tb_height, flags);'),
    ('    if (vk_env_on("PS3RECOMP_FULLSCREEN") || vk_env_on("PS3RECOMP_VK_FULLSCREEN")) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;',
     '    if (getenv("PS3RECOMP_FULLSCREEN") ? vk_env_on("PS3RECOMP_FULLSCREEN") : vk_env_on("PS3RECOMP_VK_FULLSCREEN")) flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;'),
    ('            if (SDL_SetWindowFullscreen(s_vk.window, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP) == 0)\n                SDL_ShowCursor(full ? SDL_ENABLE : SDL_DISABLE);',
     '            (void)full;\n            tb_window_toggle_fullscreen(s_vk.window);'),
    ('                    e.window.event == SDL_WINDOWEVENT_MAXIMIZED)) {\n            s_vk_resized = 1;',
     '                    e.window.event == SDL_WINDOWEVENT_MAXIMIZED || e.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED)) {\n            tb_window_changed();\n            s_vk_resized = 1;'),
    ('    return quit ? -1 : 0;\n}', '    tb_window_save_size(s_vk.window);\n    return quit ? -1 : 0;\n}')]
   for before,after in settings_edits:
    if text.count(before)!=1:raise SystemExit('Player settings anchor mismatch')
    text=text.replace(before,after,1)
  if relative=='runtime/ppu/ppu_hle.cpp':
   # The SDK table also stores each port override under a private NID.
   before='#define HLE_CTX_CAP 256'
   if text.count(before)!=1:raise SystemExit('HLE context capacity anchor mismatch')
   text=text.replace(before,'#define HLE_CTX_CAP 512',1)
   for name in ('ps3_hle_call','ps3_hle_register','ps3_hle_register_ctx','ps3_hle_register_fast'):
    pattern=r'(extern "C" void )'+name+r'(\()'
    text,count=re.subn(pattern,lambda m:m[1]+'tb_sdk_'+name+m[2],text)
    if count!=1:raise SystemExit('Portable HLE boundary anchor mismatch: '+name)
  if relative=='libs/video/rsx_vulkan_backend.c':
   text=text.replace('#ifndef _WIN32\n','/* Vulkan backend is compiled on Linux and Windows. */\n',1)
   text=text.replace('#endif /* !_WIN32 */','')
   text=text.replace('#include <dlfcn.h>\n#include <pthread.h>','#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/vulkan_host.h')+'"',1)
  if relative=='libs/audio/cellAudio.c':
   before='''    return SDL_GetQueuedAudioSize(s_sdl_audio_dev) / (2 * sizeof(float)) <
           CELL_AUDIO_BLOCK_SAMPLES * 4 ? CELL_AUDIO_BLOCK_SAMPLES : 0;'''
   after='''    /* A device may consume partial guest blocks. Reserve room for the
     * entire next block, so submission cannot exceed the four-block bound. */
    return SDL_GetQueuedAudioSize(s_sdl_audio_dev) / (2 * sizeof(float)) <=
           CELL_AUDIO_BLOCK_SAMPLES * 3 ? CELL_AUDIO_BLOCK_SAMPLES : 0;'''
   if text.count(before)!=1:raise SystemExit('Audio queue capacity anchor mismatch')
   text=text.replace(before,after,1)
   begin=text.index('#ifdef _WIN32\nstatic unsigned long long g_audio_underruns;')
   end=text.index('\nstatic int audio_start_mix_thread',begin)
   text=text[:begin]+'#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/audio_clock.inc')+'"\n'+text[end:]
   text='#define PS3RECOMP_AUDIO_USE_SDL2 1\n'+text
  if relative=='libs/input/cellPad.c':
   before='    return (unsigned long long)GetTickCount64();'
   if text.count(before)!=1:raise SystemExit('Pad monotonic-clock anchor mismatch')
   text=text.replace(before,'    return tb_host_now()/1000000ull;',1)
   text='#define PS3RECOMP_PAD_USE_SDL2 1\n#include "'+str(Path(__file__).resolve().parent.parent/'host_services.h')+'"\n'+text
   # Windows can report a neutral HIDAPI pad while XInput carries real input.
   # Compile both backends, preferring connected XInput slots at runtime.
   def pad_replace(before, after):
    if text.count(before) != 1:raise SystemExit('Windows pad backend anchor mismatch: '+before[:80])
    return text.replace(before, after, 1)
   text=pad_replace('  #define PAD_BACKEND_SDL2  1\n  #define PAD_BACKEND_XINPUT 0\n#elif defined(_WIN32)', '  #define PAD_BACKEND_SDL2  1\n#ifdef _WIN32\n  #define PAD_BACKEND_XINPUT 1\n#else\n  #define PAD_BACKEND_XINPUT 0\n#endif\n#elif defined(_WIN32)')
   text=pad_replace('#if PAD_BACKEND_XINPUT\nstatic int pad_host_window_focused', '#if PAD_BACKEND_XINPUT && !PAD_BACKEND_SDL2\nstatic int pad_host_window_focused')
   text=pad_replace('static void pad_init_backend(void)\n{\n    /* XInput needs', 'static void pad_xinput_init(void)\n{\n    /* XInput needs')
   text=pad_replace('static void pad_shutdown_backend(void)\n{\n    /* XInput needs', 'static void pad_xinput_shutdown(void)\n{\n    /* XInput needs')
   text=pad_replace('static int s_xi_tried;', 'static int s_xi_tried;\nstatic int tb_use_xinput;')
   text=pad_replace('            s_host_state[i].connected = 0;\n            continue;', '            pad_host_release(&s_host_state[i]);\n            continue;')
   text=pad_replace('    /* PS button prompts refer to physical positions, including Nintendo-mode pads. */', '#if PAD_BACKEND_XINPUT\n    pad_xinput_init();\n#endif\n    /* PS button prompts refer to physical positions, including Nintendo-mode pads. */')
   text=pad_replace('    for (int i = 0; i < PAD_MAX_HOST_PORTS; i++) pad_sdl_close(i, 0);', '#if PAD_BACKEND_XINPUT\n    pad_xinput_shutdown();\n#endif\n    for (int i = 0; i < PAD_MAX_HOST_PORTS; i++) pad_sdl_close(i, 0);')
   text=pad_replace('#if PAD_BACKEND_XINPUT\n    pad_poll_xinput();\n#elif PAD_BACKEND_SDL2\n    pad_poll_sdl2();\n#endif', '#if PAD_BACKEND_XINPUT\n    const char* backend = getenv("TB_PAD_BACKEND");\n    const int force_sdl = backend && !strcmp(backend, "sdl");\n    const int force_xinput = backend && !strcmp(backend, "xinput");\n    tb_use_xinput = 0;\n    if (!force_sdl) {\n        pad_poll_xinput();\n        for (int i = 0; i < PAD_MAX_HOST_PORTS; ++i)\n            tb_use_xinput |= s_host_state[i].connected;\n        tb_use_xinput |= force_xinput;\n    }\n    if (!tb_use_xinput) pad_poll_sdl2();\n    else for (int i = 0; i < PAD_MAX_HOST_PORTS; ++i)\n        tb_input_sample(0, (uint32_t)i, s_host_state[i].buttons);\n#elif PAD_BACKEND_SDL2\n    pad_poll_sdl2();\n#endif')
   text=pad_replace('    if (s_host_state[port_no].connected) {\n        XINPUT_VIBRATION vib;', '    if (tb_use_xinput && s_host_state[port_no].connected) {\n        XINPUT_VIBRATION vib;')
   text=pad_replace('    pad_sdl_rumble_send((int)port_no);', '#if PAD_BACKEND_XINPUT\n    if (!tb_use_xinput)\n#endif\n    pad_sdl_rumble_send((int)port_no);')
  if relative=='libs/filesystem/edat.c':
   text='#ifdef _WIN32\n#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/cache_windows.inc')+'"\n#endif\n'+text
  def include(match):
   path=original.parent/match[1]
   return '#include "'+str(path.resolve())+'"' if path.is_file() else match[0]
  text=re.sub(r'#include "([^"\n]+)"',include,text)
  text='#include "'+str(Path(__file__).resolve().parent.parent/'execution_policy_api.h')+'"\n'+text
  if relative in ('libs/video/rsx_vulkan_backend.c','libs/input/cellPad.c','libs/audio/cellAudio.c'):
   # Insert after SDL declarations and before the first lifecycle call.
   replacements={'SDL_InitSubSystem':'tb_sdl_init_subsystem','SDL_WasInit':'tb_sdl_was_init','SDL_QuitSubSystem':'tb_sdl_quit_subsystem'}
   boundaries=list(re.finditer(r'^(?:static )?(?:int|void) (?:vk_window_drop|audio_backend_init|pad_init_backend)\(',text,re.M))
   first=(boundaries[-1] if relative.endswith('cellPad.c') else boundaries[0]) if boundaries else None
   if not first:raise SystemExit('SDL lifecycle include boundary missing: '+relative)
   text=text[:first.start()]+'#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/sdl_lifecycle.h')+'"\n'+text[first.start():]
   for before,after in replacements.items():
    text=re.sub(r'\b'+before+r'\(',after+'(',text)
   function={'libs/input/cellPad.c':'pad_init_backend','libs/audio/cellAudio.c':'audio_backend_init','libs/video/rsx_vulkan_backend.c':'vk_window_open'}[relative]
   # SDL hint/device setup shares global bookkeeping too. Guard the complete
   # initialization body, with recursive calls into the lifecycle wrappers.
   pattern=r'(^static (?:int|void) '+function+r'\([^;{]*\)\n\{)'
   matches=list(re.finditer(pattern,text,re.M))
   match=matches[-1] if relative.endswith('cellPad.c') else matches[0]
   failure='return -1' if relative.endswith('cellAudio.c') else 'return'
   text=text[:match.end()]+'\n    TB_SDL_LIFECYCLE_GATE('+failure+');'+text[match.end():]

  if relative in ('libs/video/rsx_vulkan_backend.c','libs/input/cellPad.c'):
   functions=['rsx_vulkan_backend_pump_messages'] if relative.endswith('rsx_vulkan_backend.c') else ['pad_poll_sdl2','pad_sdl_hotplug','pad_sdl_close']
   include='#include \"'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/sdl_event_gate.h')+'\"\n'
   for function in functions:
    pattern=r'(^'+('int ' if function.startswith('rsx_') else 'static void ')+function+r'\([^;{]*\)\n\{)'
    text,count=re.subn(pattern,lambda m:include+m[0]+'\n    TB_SDL_EVENT_GATE();',text,flags=re.M)
    if count!=1:raise SystemExit('SDL event gate anchor mismatch: '+function)
  if relative=='libs/video/rsx_vulkan_backend.c':
   anchor='int rsx_vulkan_backend_pump_messages(void)\n{'
   text=text.replace(anchor,'#include \"'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/lifecycle_stats.inc')+'\"\n'+anchor+'\n    tb_lifecycle_stats();')
   for anchor in ('X(vkCreateFence) X(vkDestroyFence)','static int vk_submit_and_wait(void)\n{','pvkWaitForFences(s_vk.device, 1, &s_vk.fence, VK_TRUE, UINT64_MAX)'):
    if text.count(anchor)!=1:raise SystemExit('Fence poll anchor mismatch: '+anchor)
   text=text.replace('X(vkCreateFence) X(vkDestroyFence)', 'X(vkGetFenceStatus) X(vkCreateFence) X(vkDestroyFence)')
   text=text.replace('static int vk_submit_and_wait(void)\n{','#include \"'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/vulkan_fence_poll.inc')+'\"\nstatic int vk_submit_and_wait(void)\n{')
   text=text.replace('pvkWaitForFences(s_vk.device, 1, &s_vk.fence, VK_TRUE, UINT64_MAX)', 'tb_fence_wait(s_vk.fence)')
   # Window present mode: MAILBOX when available (vulkan_present_mode.inc).
   for anchor in ('X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR)','        .presentMode = VK_PRESENT_MODE_FIFO_KHR,   /* the one mode every driver has */','static int vk_create_swapchain(void)\n{'):
    if text.count(anchor)!=1:raise SystemExit('Present mode anchor mismatch: '+anchor)
   text=text.replace('X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR)','X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR)')
   text=text.replace('        .presentMode = VK_PRESENT_MODE_FIFO_KHR,   /* the one mode every driver has */','        .presentMode = tb_present_mode(),')
   text=text.replace('static int vk_create_swapchain(void)\n{','#include \"'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/vulkan_present_mode.inc')+'\"\nstatic int vk_create_swapchain(void)\n{')
   # Asynchronous draw-batch slots (vulkan_async_batches.inc).
   async_inc=str(Path(__file__).resolve().parent.parent/'sdk_overrides/vulkan_async_batches.inc')
   for before,after in [
    ('static void vk_destroy_image(vk_image* im)\n{\n    if (s_eb_pending) vk_eng_flush();',
     'static int tb_async_inflight(void);\nstatic int tb_async_active(void);\nstatic int tb_async_record(void);\nstatic int tb_async_flush(void);\nstatic void tb_async_init(void);\nstatic void tb_eng_complete(void);\nstatic void tb_ring_window(VkDeviceSize cap, VkDeviceSize* lo, VkDeviceSize* hi);\nstatic int tb_defer_image(vk_image* im);\nstatic void vk_destroy_image(vk_image* im)\n{\n    if (tb_defer_image(im)) return;\n    if (im->img || im->view) { if (s_eb_pending || tb_async_inflight()) { tb_wait_label="complete:destroy-image"; tb_eng_complete(); } }'),
    ('static void vk_destroy_buffer(vk_buffer* b)\n{\n    if (s_eb_pending) vk_eng_flush();',
     'static void vk_destroy_buffer(vk_buffer* b)\n{\n    if (b->buf || b->mem) { if (s_eb_pending || tb_async_inflight()) { tb_wait_label="complete:destroy-buffer"; tb_eng_complete(); } }'),
    ('static void vk_eng_drop_framebuffers(void)\n{\n    if (s_eb_pending) vk_eng_flush();',
     'static void vk_eng_drop_framebuffers(void)\n{\n    if (s_eb_pending || tb_async_inflight()) { tb_wait_label="complete:drop-framebuffers"; tb_eng_complete(); }'),
    ('    (void)user;\n    if (s_eb_pending) vk_eng_flush();\n    if (!pipeline || pipeline > VK_ENG_MAX_PIPE',
     '    (void)user;\n    if (s_eb_pending || tb_async_inflight()) { tb_wait_label="complete:pipeline-release"; tb_eng_complete(); }\n    if (!pipeline || pipeline > VK_ENG_MAX_PIPE'),
    ('static void vk_eb_release(void)\n{\n    if (s_eb_pending) vk_eng_flush();',
     'static void vk_eb_release(void)\n{\n    tb_wait_label="complete:release"; tb_eng_complete();'),
    ('    (void)user; (void)reason;      /* every other submission has already completed */\n    if (s_eb_pending) vk_eng_flush();',
     '    (void)user; (void)reason;      /* synchronous: every submission has completed on return */\n    tb_wait_label="complete:engine-submit"; tb_eng_complete();'),
    ('    s_eb_pending = 0;               /* first: the submit below must not re-enter */\n    vk_submit_and_wait();',
     '    s_eb_pending = 0;               /* first: the submit below must not re-enter */\n    if (tb_async_flush()) return;\n    vk_submit_and_wait();'),
    ('static VkDeviceSize vk_eb_take(VkDeviceSize* head, VkDeviceSize cap, VkDeviceSize bytes, VkDeviceSize align)\n{\n    const VkDeviceSize at = (*head + align - 1u) / align * align;\n    if (at + bytes > cap) return (VkDeviceSize)-1;',
     '#include "'+async_inc+'"\n#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/vulkan_surface_blit.inc')+'"\nstatic VkDeviceSize vk_eb_take(VkDeviceSize* head, VkDeviceSize cap, VkDeviceSize bytes, VkDeviceSize align)\n{\n    VkDeviceSize lo, hi;\n    tb_ring_window(cap, &lo, &hi);\n    const VkDeviceSize from = *head < lo ? lo : *head;\n    const VkDeviceSize at = (from + align - 1u) / align * align;\n    if (at + bytes > hi) return (VkDeviceSize)-1;'),
    ('    s_eb.on = 1;\n    return 1;','    s_eb.on = 1;\n    tb_async_init();\n    return 1;'),
    ('    if (!vk_eb_active()) return -2;','    if (!vk_eb_active() && !tb_async_record()) return -2;'),
    ('    VK_CHECK(pvkBeginCommandBuffer(s_vk.cmd, &bi), "vkBeginCommandBuffer");\n',
     '    VK_CHECK(pvkBeginCommandBuffer(s_vk.cmd, &bi), "vkBeginCommandBuffer");\n    /* Asynchronous batches: begin after everything submitted, so this\n     * command buffer\'s fence also means every earlier batch finished. */\n    if (tb_async_active()) vk_cmd_after_everything(s_vk.cmd);\n'),
   ]:
    if text.count(before)!=1:raise SystemExit('Async batch anchor mismatch: '+before[:80])
    text=text.replace(before,after)
   # Per-frame work counters and GPU timestamps for the frame-budget timeline
   # (vulkan_frame_counters.inc, vulkan_gpu_frame_timing.inc).
   overrides_dir=Path(__file__).resolve().parent.parent/'sdk_overrides'
   for before,after in [
    ('VK_WSI_DEVICE_FNS(VK_DECLARE)\n','VK_WSI_DEVICE_FNS(VK_DECLARE)\n#include "'+str(overrides_dir/'vulkan_frame_counters.inc')+'"\n'),
    ('static int vk_begin(void)\n{','#include "'+str(overrides_dir/'vulkan_gpu_frame_timing.inc')+'"\nstatic int vk_begin(void)\n{'),
    ('        tb_gpu_shutdown();\n','        tb_gpu_shutdown();\n        tb_ts_shutdown();\n        tb_defer_flush_all();\n'),
    ('static int vk_submit_and_wait(void)\n{','static int vk_submit_and_wait(void)\n{\n    tb_frame_budget_count(TB_FC_SYNC_SUBMIT_WAIT, 1);'),
   ]:
    if text.count(before)!=1:raise SystemExit('Frame counter anchor mismatch: '+before[:60])
    text=text.replace(before,after)
   # Clears join the open batch too when submission is asynchronous.
   if text.count('    const int batched = vk_eb_active();\n')!=2:raise SystemExit('Async clear anchor mismatch')
   text=text.replace('    const int batched = vk_eb_active();\n','    const int batched = vk_eb_active() || tb_async_record();\n')
   header=Path(__file__).resolve().parent.parent/'sdk_overrides/depth_cost_trace.h'
   # Unique generated call-site labels preserve separate monotonic counters.
   definitions=list(re.finditer(r'^static [^;{]*?\b(\w+)\([^;{]*?\)\n\{',text,re.M))
   def wait_site(match):
    owner=next((d[1] for d in reversed(definitions) if d.start()<match.start()),'unknown')
    line=text[:match.start()].count('\n')+1
    fn=match[1];label=('wait:' if fn=='vk_submit_and_wait' else 'flush:')+owner+':'+str(line)
    return 'TB_WAIT_SITE("'+label+'",'+fn+')'
   text=re.sub(r'\b(vk_submit_and_wait|vk_eng_flush)\(\)',wait_site,text)
   anchor='static void vk_eng_submit_and_wait(void* user, u32 reason)\n{'
   consumer='\n#if defined(__linux__)\n    static tb_depth_cost_totals totals[4];\n    static const char* names[]={"consumer:vertex-ring","consumer:guest-reference","consumer:shutdown","consumer:unknown"};\n    unsigned slot=reason<3?reason:3;\n    tb_depth_cost_scope consumer_scope __attribute__((cleanup(tb_depth_cost_end))) =\n        {&totals[slot],names[slot],tb_depth_cost_enabled()?tb_depth_cost_now():0,0,0};\n#endif\n'
   if text.count(anchor)!=1:raise SystemExit('Consumer scope anchor mismatch')
   text=text.replace(anchor,anchor+consumer)
   macro='#if defined(__linux__)\n#define TB_WAIT_SITE(label,fn) ({ TB_DEPTH_COST(label,0,0); tb_wait_label=label; fn(); })\n#else\n#define TB_WAIT_SITE(label,fn) (tb_wait_label=label, fn())\n#endif\n'
   text='#include "'+str(header)+'"\n#include "'+str(Path(__file__).resolve().parent.parent/'frame_budget.h')+'"\n'+macro+text
  if relative=='libs/video/cellGcmSys.c':
   gpu_inc=str(Path(__file__).resolve().parent.parent/'sdk_overrides/nv3089_gpu.inc')
   for before,after in [('static void nv3089_blit(void)\n{','#include "'+gpu_inc+'"\nstatic void nv3089_blit(void)\n{'),
                        ('    /* Only the 32-bit colour formats are handled; anything else would need a\n','    if (tb_nv3089_gpu(in_pitch, dst_pitch, out_x, out_y, out_w, out_h)) return;\n    /* Only the 32-bit colour formats are handled; anything else would need a\n')]:
    if text.count(before)!=1:raise SystemExit('NV3089 GPU anchor mismatch: '+before[:60])
    text=text.replace(before,after)
   anchor='if ((m==0x0050u || m==0x0104u || m==0x1D70u || m==0x1D74u || m==0x1800u) && rsx_draw_engine_enabled()) rsx_draw_engine_flush();'
   cases=''.join('case '+method+'u: { TB_DEPTH_COST("fifo:'+method+'",0,0); tb_publication_flush_at('+method+'u); break; }' for method in ['0x0050','0x0104','0x1D70','0x1D74','0x1800'])
   if text.count(anchor)!=1:raise SystemExit('FIFO wait anchor mismatch')
   text=text.replace(anchor,'if(rsx_draw_engine_enabled())switch(m){'+cases+'default:break;}')
   text='#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/gcm_label_publication.inc')+'"\n'+text
  if relative=='libs/video/rsx_vulkan_backend.c':
   scale_header = Path(__file__).resolve().parent.parent/'sdk_overrides/render_scale.h'
   present_image = scale_header.with_name('vulkan_present_image.inc')
   install_scale = [
    ('s_g.ps_off + (RSX_FP_MAX_INLINE_CONSTANTS + 1u) * 16u,',
     's_g.ps_off + (RSX_FP_MAX_INLINE_CONSTANTS + 3u) * 16u, /* alpha, optional depth bounds, scale XY */'),
    ('static vk_rect vk_window_fit(void)', '#include "'+str(present_image)+'"\n\nstatic vk_rect vk_window_fit(void)'),
    ('''    if (!s_vk.width || !s_vk.height) return r;
    if ((u64)dw * s_vk.height > (u64)dh * s_vk.width) {
        r.w = (u32)(((u64)dh * s_vk.width + s_vk.height / 2) / s_vk.height);
        r.x = (dw - r.w) / 2;
    } else {
        r.h = (u32)(((u64)dw * s_vk.height + s_vk.width / 2) / s_vk.width);''',
     '''    const VkExtent2D extent = tb_present_extent();
    if (!extent.width || !extent.height) return r;
    if ((u64)dw * extent.height > (u64)dh * extent.width) {
        r.w = (u32)(((u64)dh * extent.width + extent.height / 2) / extent.height);
        r.x = (dw - r.w) / 2;
    } else {
        r.h = (u32)(((u64)dw * extent.height + extent.width / 2) / extent.width);'''),
    ('''    vk_barrier_image_on(cb, s_vk.color.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
    VkImageMemoryBarrier b = {''',
     '''    const VkExtent2D extent = tb_present_extent();
    vk_barrier_image_on(cb, tb_present_image()->img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
    VkImageMemoryBarrier b = {'''),
    ('        /* The bars. The clear and the blit write disjoint pixels, so they need no barrier between them. */',
     '        /* The clear writes the whole swapchain image, including the blit area. */'),
    ('''                              &b.subresourceRange);
    }
    VkImageBlit blit''', '''                              &b.subresourceRange);
        VkImageMemoryBarrier after_clear = b;
        after_clear.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        after_clear.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              0, 0, NULL, 0, NULL, 1, &after_clear);
    }
    VkImageBlit blit'''),
    ('''        .srcOffsets = { { 0, 0, 0 }, { (int32_t)s_vk.width, (int32_t)s_vk.height, 1 } },
        .dstSubresource''',
     '''        .srcOffsets = { { 0, 0, 0 }, { (int32_t)extent.width, (int32_t)extent.height, 1 } },
        .dstSubresource'''),
    ('    fprintf(f, "P6\\n%u %u\\n255\\n", s_vk.width, s_vk.height);\n    for (size_t i = 0; i < (size_t)s_vk.width * s_vk.height; i++)',
     '''    const VkExtent2D extent = tb_present_extent();
    fprintf(f, "P6\\n%u %u\\n255\\n", extent.width, extent.height);
    for (size_t i = 0; i < (size_t)extent.width * extent.height; i++)'''),
    ('''    vk_invalidate(&s_vk.readback);
    const unsigned char* px = (const unsigned char*)s_vk.readback.ptr;
    size_t c = ((size_t)(s_vk.height / 2) * s_vk.width + s_vk.width / 2) * 4;''',
     '''    s_vk.presented++;
    tb_present_captured = tb_present_captured && tb_present_capture_pixels(1);
    if (tb_present_captured) {
    const VkExtent2D extent = tb_present_extent();
    vk_buffer* const readback = tb_present_readback();
    vk_invalidate(readback);
    const unsigned char* px = readback->ptr;
    const size_t c = ((size_t)(extent.height / 2) * extent.width + extent.width / 2) * 4;'''),
    ('    tb_frame_history(px,s_vk.width,s_vk.height,s_vk.presented);',
     '    tb_frame_history(px, extent.width, extent.height, s_vk.presented);'),
    ('    vk_present_window();\n}', '    }\n    vk_present_window();\n}'),
    ('    s_vk.last_center = ((u32)px[c] << 16) | ((u32)px[c + 1] << 8) | (u32)px[c + 2];\n    s_vk.presented++;',
     '    s_vk.last_center = ((u32)px[c] << 16) | ((u32)px[c + 1] << 8) | (u32)px[c + 2];'),
    ('''static void vk_present_record_end(VkCommandBuffer cb)
{
    vk_barrier_image_on(cb, s_vk.color.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
    VkBufferImageCopy region = {
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
        .imageExtent = { s_vk.width, s_vk.height, 1 },
    };
    pvkCmdCopyImageToBuffer(cb, s_vk.color.img, VK_IMAGE_LAYOUT_GENERAL,
                            s_vk.readback.buf, 1, &region);
    VkBufferMemoryBarrier host = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = s_vk.readback.buf, .offset = 0, .size = VK_WHOLE_SIZE,
    };
    pvkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          0, 0, NULL, 1, &host, 0, NULL);
''',
     'static void vk_present_record_end(VkCommandBuffer cb)\n{\n    tb_present_captured = tb_present_full_capture();\n'),
    ('u32 rsx_vulkan_backend_presented_center(void)\n{\n    return s_vk.presented ? (0xFF000000u | s_vk.last_center) : 0u;\n}',
     '''u32 rsx_vulkan_backend_presented_center(void)
{
    if (!s_vk.device) return 0;
    pthread_mutex_lock(&s_vk.present_mu);
    vk_present_complete_locked();
    const u32 pixel = tb_present_probe_center();
    pthread_mutex_unlock(&s_vk.present_mu);
    return pixel;
}'''),
    ('    if (s_vk.eng_active) return rsx_draw_engine_readback_center();\n    return s_vk.presented ? (0xFF000000u | s_vk.last_center) : 0u;',
     '    if (s_vk.eng_active) return rsx_draw_engine_readback_center();\n    return rsx_vulkan_backend_presented_center();'),
    ('    if (vk_create_host_buffer(&s_vk.readback, (VkDeviceSize)s_vk.width * s_vk.height * 4u,',
     '    if (tb_present_full_capture() && vk_create_host_buffer(&s_vk.readback, (VkDeviceSize)s_vk.width * s_vk.height * 4u,'),
    ('    if (cb) vk_present_record_end(cb);',
     '    if (cb) { tb_present_scaled.active = 0; vk_present_record_end(cb); }'),
    ('static void vk_eng_present(void* user, u32 surface)',
     'static void vk_eng_present_source(void* user, u32 surface, u32 scaled)'),
    ('''    if (cb) {
        if (o) {
            tb_vulkan_event(6,surface,o->w,o->h);
            vk_barrier_image_on(cb, o->im.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
            vk_barrier_image_on(cb, s_vk.color.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);''',
     '''    if (cb) {
        const vk_eng_obj* hi = vk_eng_get(scaled, VK_ENG_COLOR);
        const vk_eng_obj* chosen = hi ? hi : o;
        tb_present_scaled.active = chosen && (hi || s_vk.eng_active) && tb_present_prepare_scaled(chosen->w, chosen->h);
        const unsigned tb_effective_percent = tb_present_scaled.active && hi ? hi->scale_percent : 100;
        if (hi && tb_present_scaled.active) o = &s_eobj[scaled];
        if (s_vk.eng_active && tb_present_scaled.active) tb_present_retire_base();
        if (!tb_present_image()->img) {
            VK_LOG("presentation allocation failed; skipping frame\\n");
            pvkEndCommandBuffer(cb);
            pthread_mutex_unlock(&s_vk.present_mu);
            return;
        }
        if (o) {
            tb_vk_scale_measure_present(tb_effective_percent, o->w, o->h);
            const VkExtent2D extent = tb_present_extent();
            const VkImage output = tb_present_image()->img;
            tb_frame_budget_count(TB_FC_PRESENT_COPY_BYTES, extent.width * extent.height * 4u);
            tb_vulkan_event(6,surface,o->w,o->h);
            vk_barrier_image_on(cb, o->im.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL);
            const int first = tb_present_scaled.active && !tb_present_scaled.written;
            vk_barrier_image_on(cb, output, VK_IMAGE_ASPECT_COLOR_BIT,
                                first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL);
            if (tb_present_scaled.active) tb_present_scaled.written = 1;'''),
    ('''                .dstOffsets = { { 0, 0, 0 }, { (int32_t)s_vk.width, (int32_t)s_vk.height, 1 } },
            };
            pvkCmdBlitImage(cb, o->im.img, VK_IMAGE_LAYOUT_GENERAL,
                            s_vk.color.img, VK_IMAGE_LAYOUT_GENERAL, 1, &blit,
                            (o->w == s_vk.width && o->h == s_vk.height) ? VK_FILTER_NEAREST
                                                                        : VK_FILTER_LINEAR);''',
     '''                .dstOffsets = { { 0, 0, 0 }, { (int32_t)extent.width, (int32_t)extent.height, 1 } },
            };
            if (o->w == extent.width && o->h == extent.height) {
                const VkImageCopy copy = {
                    .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .extent = {extent.width, extent.height, 1},
                };
                pvkCmdCopyImage(cb, o->im.img, VK_IMAGE_LAYOUT_GENERAL, output, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
            } else {
                pvkCmdBlitImage(cb, o->im.img, VK_IMAGE_LAYOUT_GENERAL, output, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_LINEAR);
            }'''),
    ('/* Pixels a 2D transfer put into guest memory', '''static void vk_eng_present(void* user, u32 surface)
{
    if (!tb_vk_scale_native(surface)) return;
    vk_eng_present_source(user, surface, 0);
}

int tb_vk_scale_present(u32 native, u32 scaled)
{
    if (!s_vk.device) return 0;
    const vk_eng_obj* image=vk_eng_get(scaled,VK_ENG_COLOR);
    if (!image) return 0;
    pthread_mutex_lock(&s_vk.present_mu);
    vk_present_complete_locked();
    const int ready=tb_present_prepare_scaled(image->w,image->h);
    pthread_mutex_unlock(&s_vk.present_mu);
    if (!ready) return 0;
    vk_eng_present_source(NULL, native, scaled);
    return 1;
}

/* Pixels a 2D transfer put into guest memory'''),
    ('        tb_fxaa_shutdown();\n        vk_destroy_buffer(&tb_fps_buffer);',
     '        tb_fxaa_shutdown();\n        tb_present_image_shutdown();\n        vk_destroy_buffer(&tb_fps_buffer);'),
    ('X(vkCmdPipelineBarrier) X(vkCmdClearColorImage) X(vkCmdClearDepthStencilImage)',
     'X(vkCmdPipelineBarrier) X(vkCmdClearColorImage) X(vkCmdClearDepthStencilImage) X(vkCmdClearAttachments)'),
    ('X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFormatProperties)',
     'X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFormatProperties) X(vkGetPhysicalDeviceImageFormatProperties)'),
    ('typedef struct vk_eng_obj {', '#include "'+str(scale_header)+'"\ntypedef struct vk_eng_obj {\n    tb_scale_size guest_size;\n    u32 scale_percent; /* zero for native images */'),
    ('    o->surface = surface; o->remap = remap; o->rsx_fmt = rsx_format;',
     '    o->surface = surface; o->remap = remap; o->rsx_fmt = rsx_format;\n    o->guest_size = t->guest_size; o->scale_percent = t->scale_percent;'),
    ('    o->kind = VK_ENG_COLOR; o->snapshot = 1;\n    o->fmt = t->fmt;',
     '    o->kind = VK_ENG_COLOR; o->snapshot = 1;\n    o->guest_size = t->guest_size; o->scale_percent = t->scale_percent;\n    o->fmt = t->fmt;'),
    ('static int vk_eng_init(void* user, u32 width, u32 height)', 'static void tb_vk_scale_reset(void);\nstatic int vk_eng_init(void* user, u32 width, u32 height)'),
    ('static void vk_eng_snapshot_recycle(vk_eng_obj* o);',
     'static int tb_scale_native_storage(u32 native);\nstatic void vk_eng_snapshot_recycle(vk_eng_obj* o);'),
    ('    memset(s_eobj, 0, sizeof s_eobj);', '    tb_vk_scale_reset();\n    memset(s_eobj, 0, sizeof s_eobj);'),
    ('    if (s_eobj[handle].kind == VK_ENG_COLOR)\n        for',
     '    tb_vk_scale_releasing(handle);\n    if (s_eobj[handle].kind == VK_ENG_COLOR)\n        for'),
    ('    vk_eng_obj* o = vk_eng_get(surface, VK_ENG_COLOR);\n    if (!o || !out',
     '    if (!tb_vk_scale_native(surface)) return;\n    vk_eng_obj* o = vk_eng_get(surface, VK_ENG_COLOR);\n    if (!o || !out'),
    ('    const vk_eng_obj* t = vk_eng_get(surface, VK_ENG_COLOR);',
     '    surface = tb_vk_scale_sample(surface);\n    const vk_eng_obj* t = vk_eng_get(surface, VK_ENG_COLOR);'),
    ('    vk_eng_obj* t = vk_eng_get(surface, VK_ENG_COLOR);',
     '    surface = tb_vk_scale_sample(surface);\n    vk_eng_obj* t = vk_eng_get(surface, VK_ENG_COLOR);'),
    ('static VkImageView vk_eng_sample_view(u32 handle, int want_cube)\n{',
     '''static VkImageView vk_eng_sample_view(u32 handle, int want_cube)
{
    if (handle && handle<VK_ENG_MAX_OBJ && s_eobj[handle].kind==VK_ENG_VIEW) {
        const vk_eng_obj* view=&s_eobj[handle];
        if (tb_vk_scale_sample(view->surface)!=view->surface)
            handle=vk_eng_surface_view(NULL,view->surface,view->remap,view->rsx_fmt);
    } else handle=tb_vk_scale_sample(handle);'''),
    ('    vk_eng_obj* z = vk_eng_get(depth, VK_ENG_DEPTH);\n    if (!z || !out',
     '    if (!tb_vk_scale_native(depth)) return -1;\n    vk_eng_obj* z = vk_eng_get(depth, VK_ENG_DEPTH);\n    if (!z || !out'),
    ('static u32 vk_eng_depth_snapshot(void* user, u32 depth, u32 w, u32 h)\n{',
     'static u32 vk_eng_depth_snapshot(void* user, u32 depth, u32 w, u32 h)\n{\n    if (!tb_vk_scale_native(depth)) return 0;'),
    ('    vk_eng_obj* o = vk_eng_get(surface, VK_ENG_COLOR);\n    if (!o) return;\n    const int batched',
     '    tb_vk_scale_native_mutation(surface,"Native color clear");\n    vk_eng_obj* o = vk_eng_get(surface, VK_ENG_COLOR);\n    if (!o) return;\n    const int batched'),
    ('    vk_eng_obj* o = vk_eng_get(depth, VK_ENG_DEPTH);\n    VkImageAspectFlags aspect',
     '    tb_vk_scale_native_mutation(depth,"Native depth/stencil clear");\n    vk_eng_obj* o = vk_eng_get(depth, VK_ENG_DEPTH);\n    VkImageAspectFlags aspect'),
    ('    vk_eng_upload_region(o->im.img, 0, 0, x, y, w, h, (size_t)w * o->bpp, h, rows, row_bytes);',
     '''    if (!tb_scale_native_storage(surface)) abort();
    vk_eng_upload_region(o->im.img, 0, 0, x, y, w, h, (size_t)w * o->bpp, h, rows, row_bytes);
    if (!tb_vk_scale_uploaded(surface,(tb_scale_rect){x,y,w,h}))
        vk_eng_upload_region(o->im.img, 0, 0, x, y, w, h, (size_t)w * o->bpp, h, rows, row_bytes);'''),
    ('    vk_eng2_shutdown(user);', '    tb_vk_scale_reset();\n    vk_eng2_shutdown(user);'),
    ('static VkImageView vk_eng_scratch_depth(u32 w, u32 h)',
     '#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/vulkan_render_scale.inc')+'"\nstatic VkImageView vk_eng_scratch_depth(u32 w, u32 h)'),
    ('u32 key[RSX_BE_MAX_COLOR_TARGETS + 1]; VkFramebuffer fb;',
     'u32 key[RSX_BE_MAX_COLOR_TARGETS + 1], width, height; VkRenderPass pass; VkImageView depth; VkFramebuffer fb;'),
    ('    u32 key[RSX_BE_MAX_COLOR_TARGETS + 1] = { 0 };', '''    const vk_eng_obj* depth = vk_eng_get(dkey, VK_ENG_DEPTH);
    const unsigned scale = depth ? depth->scale_percent : 0;
    if (scale && (depth->w != w || depth->h != h || depth->im.view != dview)) return VK_NULL_HANDLE;
    for (u32 i = 0; i < n; ++i) {
        const vk_eng_obj* color = vk_eng_get(rt[i], VK_ENG_COLOR);
        if (!color || color->scale_percent != scale) return VK_NULL_HANDLE;
        if (scale && (color->w != w || color->h != h ||
            color->guest_size.width != depth->guest_size.width ||
            color->guest_size.height != depth->guest_size.height)) return VK_NULL_HANDLE;
    }
    u32 key[RSX_BE_MAX_COLOR_TARGETS + 1] = { 0 };'''),
    ('        if (!memcmp(s_e2.fb[i].key, key, sizeof key)) return s_e2.fb[i].fb;',
     '        if (s_e2.fb[i].width == w && s_e2.fb[i].height == h && s_e2.fb[i].pass == rp &&\n            s_e2.fb[i].depth == dview && !memcmp(s_e2.fb[i].key, key, sizeof key)) return s_e2.fb[i].fb;'),
    ('    s_e2.fb[s_e2.fb_count++].fb = fb;',
     '    s_e2.fb[s_e2.fb_count].width = w;\n    s_e2.fb[s_e2.fb_count].height = h;\n    s_e2.fb[s_e2.fb_count].pass = rp;\n    s_e2.fb[s_e2.fb_count].depth = dview;\n    s_e2.fb[s_e2.fb_count++].fb = fb;'),
    ('    const u32 w = rt0->w, h = rt0->h;', '''    const u32 w = rt0->w, h = rt0->h;
    float tb_scaled_vp[4] = {0}, tb_scaled_slope = s_e2.depth_slope;
    VkRect2D tb_scaled_sc = {{0, 0}, {w, h}};
    if (rt0->scale_percent) {
        const tb_scale_extent extent = tb_vk_scale_extent(rt0);
        if (!extent.guest.width || !extent.guest.height || !extent.host.width || !extent.host.height) {
            tb_frame_budget_count(TB_FC_SCALE_SKIP_GEOMETRY, 1);
            tb_vk_scale_skip_frame();
            return;
        }
        const float whole[] = {0, 0, (float)extent.guest.width, (float)extent.guest.height};
        const float* guest_vp = s_e2.have_vp && s_e2.vp[2] > 0 && s_e2.vp[3] > 0 ? s_e2.vp : whole;
        if (s_e2.have_sc) tb_scaled_sc = tb_vk_scale_scissor(rt0, s_e2.sc);
        if (!tb_scaled_sc.extent.width || !tb_scaled_sc.extent.height) {
            tb_frame_budget_count(TB_FC_SCALE_EMPTY_DRAW, 1);
            if (s_eng_bound.rt[0] == tb_scaled.active_color) tb_scaled.rasterized = 1;
            return; /* before descriptors, batch reservations or render passes */
        }
        if (!tb_scale_viewport_map(extent, guest_vp, tb_scaled_vp) ||
            !tb_scale_viewport_fits(tb_scaled_vp, tb_scaled.viewport_limit, tb_scaled.viewport_min, tb_scaled.viewport_max) ||
            !tb_scale_depth_slope(extent, s_e2.depth_slope, &tb_scaled_slope)) {
            tb_frame_budget_count(TB_FC_SCALE_SKIP_GEOMETRY, 1);
            tb_vk_scale_skip_frame();
            return;
        }
    }'''),
    ('    /* Targets: every member of a set is target A\'s size (engine contract). */',
     '''    for (u32 i=0;i<s_eng_bound.nrt;++i)
        tb_vk_scale_native_mutation(s_eng_bound.rt[i],"Native raster attachment");
    tb_vk_scale_native_mutation(s_eng_bound.depth,"Native raster depth attachment");
    /* Targets: every member of a set is target A's size (engine contract). */'''),
    ('''    VkRect2D sc = { { 0, 0 }, { w, h } };
    if (s_e2.have_sc) {                       /* clamped: Vulkan rejects negative or over-size */
        u32 x0 = s_e2.sc[0] < w ? s_e2.sc[0] : w, y0 = s_e2.sc[1] < h ? s_e2.sc[1] : h;
        u32 x1 = s_e2.sc[0] + s_e2.sc[2], y1 = s_e2.sc[1] + s_e2.sc[3];
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        sc.offset.x = (int32_t)x0; sc.offset.y = (int32_t)y0;
        sc.extent.width = x1 > x0 ? x1 - x0 : 0; sc.extent.height = y1 > y0 ? y1 - y0 : 0;
    }''',
     '''    if (rt0->scale_percent) {
        vp.x = tb_scaled_vp[0]; vp.y = tb_scaled_vp[1];
        vp.width = tb_scaled_vp[2]; vp.height = tb_scaled_vp[3];
    }
    VkRect2D sc = { { 0, 0 }, { w, h } };
    if (rt0->scale_percent) sc = tb_scaled_sc;
    else if (s_e2.have_sc) sc = tb_vk_scale_scissor(rt0, s_e2.sc);'''),
    ('.depth_bias=s_e2.depth_bias,.depth_slope=s_e2.depth_slope,',
     '''.depth_bias=s_e2.depth_bias,
        .depth_slope=rt0->scale_percent
            ? tb_scaled_slope : s_e2.depth_slope,'''),
    ('    tb_group_emit(&draw);', '    tb_group_emit(&draw);\n'
     '    if (rt0->scale_percent && s_eng_bound.rt[0] == tb_scaled.active_color) {\n'
     '        tb_scaled.rasterized = 1;\n'
     '        if (P->rs.color_mask) tb_vk_scale_wrote(s_eng_bound.rt[0]);\n'
     '        if ((P->rs.depth_test && P->rs.depth_write) || P->rs.stencil_enable) tb_vk_scale_wrote(s_eng_bound.depth);\n'
     '    }'),
   ]
   for before,after in install_scale:
    if text.count(before)!=1:raise SystemExit('Vulkan render-scale anchor mismatch: '+before)
    text=text.replace(before,after,1)
  if relative=='libs/video/rsx_draw_engine.c':
   scale_path = Path(__file__).resolve().parent.parent/'sdk_overrides/rsx_render_scale.inc'
   scale_raster = scale_path.with_name('rsx_scale_raster.inc')
   install_scale = [
    ('} eng_surface;', '    u32 scale_generation;\n} eng_surface;'),
    ('} eng_zdepth;', '    u32 scale_generation;\n} eng_zdepth;'),
    ('static u32 eng_surface_get(u32 location', '#include "'+str(scale_path)+'"\nstatic u32 eng_surface_get(u32 location'),
    ('    s->handle = handle;\n    s->color_serial', '    s->handle = handle;\n    s->scale_generation = ++tb_scale_scene.generation;\n    s->color_serial'),
    ('    z->handle = handle;', '    z->handle = handle;\n    z->scale_generation = ++tb_scale_scene.generation;'),
    ('        if (fi > 0 && rsx_fp_apply_unnorm_scale', '        if (fi > 0 && wpos_scaled && tb_scale_non_native(tb_scale_scene.percent) &&\n            tb_scale_wpos(s_ps_hlsl, sizeof s_ps_hlsl) < 0) fi = -1;\n        if (fi > 0 && rsx_fp_apply_unnorm_scale'),
    ('        if (wpos_scaled) key = eng_fnv1a(wpos_grid, sizeof wpos_grid, key);', '''        if (wpos_scaled) {
            key = eng_fnv1a(wpos_grid, sizeof wpos_grid, key);
            if (tb_scale_non_native(tb_scale_scene.percent)) key = eng_fnv1a("scale-xy", 8, key);
        }'''),
    ('    const u32 fp_bytes = (nslots + (s_dbz.unit ? 2u : 1u)) * 16u;',
     '''    const u32 tb_scale_slot = nslots + (s_dbz.unit ? 2u : 1u);
    const u32 fp_bytes = (tb_scale_slot + (tb_scale_non_native(tb_scale_scene.percent) ? 1u : 0u)) * 16u;'''),
    ('static void sink_end(void* user', '#include "'+str(scale_raster)+'"\n\nstatic void sink_end(void* user'),
    ('void rsx_draw_engine_guest_wrote(u32 location',
     '#include "'+str(scale_path.with_name('rsx_scale_guest_write.inc'))+'"\nvoid rsx_draw_engine_guest_wrote(u32 location'),
    ('    if (!g.be->color_target_write) return;',
     '    if (tb_scale_depth_guest_write(location,offset,pitch,w,h)) return;\n    if (!g.be->color_target_write) return;'),
    ('    const u32 uploaded = indexed', '''    tb_scale_note_draw(&sf, target, zslot);
    tb_scale_binding selected;
    const int scaled_draw = tb_scale_draw_binding(target, zslot, n_targets, &rs, tex_mask, vtex_mask, &selected);
    if (scaled_draw) {
        float* scale = (float*)(g.fp_cb + tb_scale_slot * 16u);
        scale[0] = selected.guest_per_host_x;
        scale[1] = selected.guest_per_host_y;
        g.be->bind_ps_constants(g.be->user, g.fp_cb, fp_bytes);
        g.be->bind_targets(g.be->user, &selected.color, 1, selected.depth);
    }
    const u32 uploaded = indexed'''),
    ('    /* Counted only when the draw ran', '''    if (scaled_draw) {
        float* scale = (float*)(g.fp_cb + tb_scale_slot * 16u);
        scale[0] = scale[1] = 0;
        g.be->bind_ps_constants(g.be->user, g.fp_cb, fp_bytes);
        g.be->bind_targets(g.be->user, handles, n_targets, depth_handle);
    }
    if (tb_frame_budget_on()) {
        tb_frame_budget_count(TB_FC_LOGICAL_DRAW, 1);
        if (sf.color_target == CELL_GCM_SURFACE_TARGET_NONE)
            tb_frame_budget_count(TB_FC_LOGICAL_DEPTH_ONLY, 1);
        if (zslot != ENG_INVALID && tb_scale_scene_pair(&sf,
                tb_scale_color_id(&g.surfaces[target]), tb_scale_depth_id(&g.zdepths[zslot]))) {
            tb_frame_budget_count(TB_FC_LOGICAL_SCENE_CANDIDATE, 1);
            static u32 tb_extent_frame = ~0u;
            if (tb_extent_frame != g.frames) {
                tb_extent_frame = g.frames;
                tb_frame_budget_mark(TB_FT_SCALE_SCENE, g.surfaces[target].w, g.surfaces[target].h);
            }
        }
    }
    /* Counted only when the draw ran'''),
    ('    rsx_dsp_get_surface(&g.rsx, &sf);\n    if (mask & (RSX_CLEAR_COLOR_R',
     '    rsx_dsp_get_surface(&g.rsx, &sf);\n    if (tb_scale_clear_route(&sf, targets, n_targets, mask)) return;\n    if (mask & (RSX_CLEAR_COLOR_R'),
    ('''            } else
                g.be->clear_color(g.be->user, s->handle, rgba);
            wrote = 1;''', '''            } else {
                g.be->clear_color(g.be->user, s->handle, rgba);
                rc[0] = rc[1] = 0;
                rc[2] = s->w;
                rc[3] = s->h;
            }
            tb_scale_clear_scanout(s, (tb_scale_rect){rc[0], rc[1], rc[2], rc[3]});
            wrote = 1;'''),
    ('    tb_scanout_sample(buffer_id,target,g.surfaces[target].offset);', '''    if (tb_scale_present(buffer_id, target)) {
        if (tb_trace.methods) {
            char path[4096];
            snprintf(path, sizeof path, "%s/%s-%03u-scaled.ppm", tb_trace.dir, tb_trace.label, tb_trace.frame);
            tb_vk_scale_capture(tb_scale_scene.proven[buffer_id].route.color, path);
        }
        tb_vk_scale_skip_frame();
    }
    tb_scanout_sample(buffer_id,target,g.surfaces[target].offset);'''),
    ('    g.be->present(g.be->user, g.surfaces[target].handle);', '    tb_scanout_present(buffer_id, target);'),
    ('    g.ready = 1;', '    memset(&tb_scale_scene, 0, sizeof tb_scale_scene);\n    tb_scale_scene.percent = tb_vk_scale_requested();\n    g.ready = 1;'),
    ('        /* A vertex unit has no crossbar, so its remap is the identity. */',
     '''        if (tb_scale_non_native(tb_scale_scene.percent)) {
            for (u32 i=0;i<g.n_surfaces;++i)
                if (g.surfaces[i].handle && g.surfaces[i].location==vt.location && g.surfaces[i].offset==vt.offset) {
                    if (tb_vk_scale_sample(g.surfaces[i].handle)!=g.surfaces[i].handle)
                        tb_vk_scale_fallback("vertex color observer");
                    eng_surface_to_guest(i);
                }
            for (u32 i=0;i<g.n_zdepths;++i)
                if (g.zdepths[i].handle && g.zdepths[i].location==vt.location && g.zdepths[i].offset==vt.offset) {
                    if (tb_vk_scale_sample(g.zdepths[i].handle)!=g.zdepths[i].handle)
                        tb_vk_scale_fallback("vertex depth observer");
                    eng_zdepth_to_guest(i);
                }
        }
        /* A vertex unit has no crossbar, so its remap is the identity. */'''),
   ]
   for before,after in install_scale:
    if text.count(before)!=1:raise SystemExit('RSX render-scale anchor mismatch: '+before)
    text=text.replace(before,after,1)
   start = text.index('void rsx_draw_engine_guest_wrote(')
   end = text.index('\nstatic u32 eng_current_surface(', start)
   write = text[start:end]
   anchor = '    if (!g.be->color_target_write) return;'
   if write.count(anchor) != 1: raise SystemExit('Scaled upload anchor mismatch')
   entry, body = write.split(anchor, 1)
   body = body.replace('return;', 'goto notify_scale;')
   body = body.replace('    x /= 4u;', '    const int aligned = x % 4u == 0;\n    x /= 4u;')
   anchor = '    g.surfaces[slot].guest_dirty=0;'
   if body.count(anchor) != 1: raise SystemExit('Scaled upload dirty-state anchor mismatch')
   body = body.replace(anchor, '''    if (!x && !y && w == s->w && h == s->h) g.surfaces[slot].guest_dirty = 0;
    if (aligned) update = (tb_scale_update){s->handle, tb_scale_color_id(s), {x, y, w, h}};
notify_scale:
    tb_scale_native_write(location, offset, pitch, width, height, &update);''')
   text = text[:start] + entry + '''    const u32 width = w, height = h;
    tb_scale_update update = {0};
    if (!g.be->color_target_write) goto notify_scale;''' + body + text[end:]
  if relative=='libs/video/rsx_draw_engine.c':
   text='#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/depth_cost_trace.h')+'"\n'+text
   for function,label in [('eng_vertex_layout','vertex-layout'),('dc_fetch','vertex-fetch'),('eng_pipeline_get','engine-pipeline'),('sink_bind_textures','texture-binding')]:
    pattern=r'(^static [^;{]*?\b'+function+r'\([^;{]*?\)\n\{)'
    text,n=re.subn(pattern,lambda m:m[0]+'\n    TB_DEPTH_COST("'+label+'",0,g.frames);',text,flags=re.M)
    if n!=1:raise SystemExit('Draw cost anchor mismatch: '+function)
   anchor0='#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/page_census_arm.inc')+'"\n'
   if text.count(anchor0)!=1:raise SystemExit('GPU blit engine anchor mismatch')
   text=text.replace(anchor0,anchor0+'#include "'+str(Path(__file__).resolve().parent.parent/'sdk_overrides/gpu_blit_engine.inc')+'"\n')
   anchor='    if(tb_depth_guest_read(location,offset,pitch,w,h))return;'
   text=text.replace(anchor,'    TB_DEPTH_COST("surface-guest-read",(uint64_t)w*h*4,g.frames);\n'+anchor)
   # Frame-budget work counters at the texture and guest-readback entry points.
   text='#include "'+str(Path(__file__).resolve().parent.parent/'frame_budget.h')+'"\n'+text
   # Issued color materialization reads; not guest-read requests or successful-byte claims.
   depth_done='    z->guest_dirty = 0;\n    eng_textures_touch(z->location, z->offset, z->pitch * h);'
   if text.count(depth_done)!=1:raise SystemExit('Depth materialization counter anchor mismatch')
   text=text.replace(depth_done,depth_done+'\n    tb_frame_budget_count(TB_FC_DEPTH_MATERIALIZE, 1);\n    tb_frame_budget_count(TB_FC_DEPTH_MATERIALIZE_BYTES, w*h*bpp);')
   text=text.replace(depth_done,depth_done+'\n    tb_frame_budget_mark(TB_FT_DEPTH_STORE, (z->location<<31)|z->offset, w*h*bpp);')
   color_end='        else                     memcpy(dst, src + skip, bytes);\n    }\n}'
   if text.count(color_end)!=1:raise SystemExit('Color guest-store counter anchor mismatch')
   text=text.replace(color_end,color_end[:-1]+'''    tb_frame_budget_count(TB_FC_COLOR_MATERIALIZE, 1);
    tb_frame_budget_count(TB_FC_COLOR_MATERIALIZE_BYTES, bytes*h);
    tb_frame_budget_mark(TB_FT_COLOR_STORE, (s->location<<31)|s->offset, bytes*h);
}''')
   alias_done='        z->conv_serial = z->depth_serial;'
   if text.count(alias_done)!=1:raise SystemExit('Depth alias counter anchor mismatch')
   text=text.replace(alias_done,alias_done+'\n        tb_frame_budget_mark(TB_FT_DEPTH_ALIAS, (z->location<<31)|z->offset, t->width*t->height*(z16?2u:4u));')
   for readback,amount in [
    ('    g.be->readback(g.be->user, s->handle, x, y, n, h, rows, n * bpp);', 'n*h*bpp'),
    ('        g.be->readback(g.be->user, s->handle, 0, 0, s->w, s->h, raw, s->w * bpp);', 's->w*s->h*bpp'),
   ]:
    if text.count(readback)!=1:raise SystemExit('Materialization counter anchor mismatch')
    text=text.replace(readback,readback+'\n    tb_frame_budget_count(TB_FC_COLOR_READBACK, 1);\n    tb_frame_budget_count(TB_FC_COLOR_READBACK_BYTES, '+amount+');')
   for signature,count in [
    (r'static u64 eng_texture_content_hash\(u32 location, u32 offset, u32 span,','TB_FC_TEXTURE_HASH_BYTES, span'),
    (r'static u64 eng_texture_sparse_hash\(u32 location, u32 offset, u32 span,','TB_FC_SPARSE_HASH_BYTES, span'),
    (r'static u32 eng_texture_upload\(u32 location, u32 offset, u32 fmt, u32 w, u32 h,','TB_FC_TEXTURE_UPLOAD_TEXELS, w*h'),
    (r'void rsx_draw_engine_guest_read\(u32 location, u32 offset, u32 pitch, u32 w, u32 h\)','TB_FC_GUEST_COLOR_READ_BYTES, w*h*4'),
    (r'static int eng_zdepth_to_guest\(u32 slot\)','TB_FC_GUEST_DEPTH_READ, 1'),
   ]:
    text,n=re.subn('(^'+signature+r'[^{]*\{)',lambda m:m[0]+'\n    tb_frame_budget_count('+count+');',text,count=1,flags=re.M)
    if n!=1:raise SystemExit('Frame counter draw-engine anchor mismatch: '+signature)
  if relative=='runtime/ppu/ppu_loader.cpp':
   if text.count('    ps3_stdio_init();')!=1:raise SystemExit('SDK stdio init anchor mismatch')
   text=text.replace('    ps3_stdio_init();','#if TB_DEVELOPER_DIAGNOSTICS\n    ps3_stdio_init();\n#endif')
  # Optional SDK selectors use the same production policy as port code.
  text=re.sub(r'(?<![\w])(?:std::)?getenv\(', 'tb_runtime_getenv(', text)
  text='#include "'+str(Path(__file__).resolve().parent.parent/'diagnostics_policy.h')+'"\n'+text
  target=out/relative;target.parent.mkdir(parents=True,exist_ok=True)
  if not target.exists() or target.read_text()!=text:target.write_text(text)
  record=dict(source=relative,sha256=digest,output_sha256=hashlib.sha256(text.encode()).hexdigest())
  overrides={'libs/system/cellRtc.c':'rtc_epoch.inc','libs/video/rsx_vulkan_backend.c':['render_scale.h','vulkan_render_scale.inc','vulkan_scale_owner.inc','vulkan_present_image.inc','fps_vulkan.inc','lifecycle_stats.inc','gpu_timing.inc','vulkan_draw_group.inc','vulkan_depth16.inc','vulkan_depth_bias.inc','vulkan_fxaa.inc','vulkan_fence_poll.inc','vulkan_present_mode.inc','vulkan_async_batches.inc','vulkan_surface_blit.inc','vulkan_frame_counters.inc','vulkan_gpu_frame_timing.inc'],'libs/audio/cellAudio.c':'audio_clock.inc','libs/video/cellGcmSys.c':['rsx_memory_copy.inc','gcm_label_publication.inc','nv3089_gpu.inc'],'libs/filesystem/edat.c':'edat_cache.inc','libs/video/rsx_draw_engine.c':['render_scale.h','render_scale_shader.h','rsx_render_scale.inc','rsx_scale_raster.inc','rsx_scale_guest_write.inc','rsx_scanout.inc','rsx_texture_coherence.inc','rsx_trace.inc','depth_path_trace.inc','depth_guest_read.inc','page_census_arm.inc','gpu_blit_engine.inc']}
  if relative in overrides:
   names=overrides[relative] if isinstance(overrides[relative],list) else [overrides[relative]]
   record['port_inputs']={name:hashlib.sha256((Path(__file__).resolve().parent.parent/'sdk_overrides'/name).read_bytes()).hexdigest() for name in names}
  if relative=='libs/video/rsx_vulkan_backend.c':
   record['port_inputs']['player_settings_hooks.inc']=hashlib.sha256((Path(__file__).resolve().parent.parent/'sdk_overrides/player_settings_hooks.inc').read_bytes()).hexdigest()
   for name in ('fxaa.comp','fxaa_spirv.inc','depth16.comp','depth16_spirv.inc','nv3089_gather.comp','nv3089_gather_spirv.inc','nv3089_gather_image.comp','nv3089_gather_image_spirv.inc'):
    record['port_inputs']['shaders/'+name]=hashlib.sha256((Path(__file__).resolve().parent.parent/'shaders'/name).read_bytes()).hexdigest()
  if relative in ('libs/video/rsx_vulkan_backend.c','libs/video/rsx_draw_engine.c','libs/video/cellGcmSys.c'):
   record.setdefault('port_inputs',{})['depth_cost_trace.h']=hashlib.sha256((Path(__file__).resolve().parent.parent/'sdk_overrides/depth_cost_trace.h').read_bytes()).hexdigest()
  if relative=='libs/video/rsx_draw_engine.c':
   record['port_inputs']['color_readback_cache.inc']=hashlib.sha256((Path(__file__).resolve().parent.parent/'sdk_overrides/color_readback_cache.inc').read_bytes()).hexdigest()
   record['port_inputs']['index_remap_cache.inc']=hashlib.sha256((Path(__file__).resolve().parent.parent/'sdk_overrides/index_remap_cache.inc').read_bytes()).hexdigest()
  if relative in ('libs/video/rsx_vulkan_backend.c','libs/input/cellPad.c','libs/audio/cellAudio.c'):
   record.setdefault('port_inputs',{})['sdl_lifecycle.h']=hashlib.sha256((Path(__file__).resolve().parent.parent/'sdk_overrides/sdl_lifecycle.h').read_bytes()).hexdigest()
  if relative in ('libs/video/rsx_vulkan_backend.c','libs/input/cellPad.c'):
   record.setdefault('port_inputs',{})['sdl_event_gate.h']=hashlib.sha256((Path(__file__).resolve().parent.parent/'sdk_overrides/sdl_event_gate.h').read_bytes()).hexdigest()
  records.append(record)
 (out/'manifest.json').write_text(json.dumps(records,indent=2)+'\n')
if __name__=='__main__':main()
