#pragma once
/* Profiling and captures require an explicit developer build configuration. */
#ifndef TB_DEVELOPER_DIAGNOSTICS
#define TB_DEVELOPER_DIAGNOSTICS 0
#endif
#if TB_DEVELOPER_DIAGNOSTICS != 0 && TB_DEVELOPER_DIAGNOSTICS != 1
#error TB_DEVELOPER_DIAGNOSTICS must be 0 or 1
#endif
#include <stdlib.h>
#include <string.h>

/* Environment selectors for optional captures or diagnostic comparisons only.
 * Gameplay state, authentication, strict execution and display preferences are
 * deliberately absent. Keep runtime and consumer compilation on one policy. */
static inline int tb_diagnostic_environment(const char* name)
{
    static const char* const prefixes[] = {
        "TB_FLAME_GPU_CAPTURE", "TB_DIAGNOSTIC_FLAMETHROWER", "TB_CAMPAIGN_TRACE", "TB_FRAME_BUDGET", "TB_FRAME_HISTORY", "TB_FRAME_ORDER_TRACE",
        "TB_GAMEPLAY_TIMING", "TB_HLE_INVENTORY", "TB_IMPORT_PROBE",
        "TB_OFFLINE_TRACE", "TB_TRACE_NID", "TB_DIAGNOSTIC_TRIGGER", "TB_RENDER_PROFILE", "TB_GPU_TIMING", "TB_PACING_", "TB_RESOURCE_TRACE",
        "TB_INPUT_TRACE", "TB_RSX_TRACE", "TB_RSX_TEXTURE_CAPTURE",
        "TB_TEXTURE_DECODE_PROFILE", "TB_DEPTH_PATH_TRACE", "TB_LIFECYCLE_STATS",
        "PS3_TPROF", "PS3_MILESTONE_", "PPU_RETWATCH", "PS3_VERBOSE", "PS3_STDIO_", "PS3_FTRACE", "PS3_HLE_TRACE", "PS3_HLE_ARGS", "PS3_HLE_TOP",
        "HLE_BT_", "SPURS_TRACE", "SPU_TRACE", "AUDIO_RATE", "AUDIO_PEAK"
    };
    static const char* const comparisons[] = {
        "TB_VK_ASYNC", "TB_VK_SUBMIT_MODE", "TB_VK_FENCE_POLL", "TB_VK_PRESENT_MODE",
        "TB_PRESENT_THREAD", "TB_PRESENT_ON_VBLANK", "TB_VBLANK_HZ",
        "TB_RAW_SPU_IDLE", "TB_ONLINE_PACING", "TB_TEXTURE_DECODE_MODE",
        "TB_DRAW_REMAP_VERIFY", "TB_FRAME_GPU_TIMESTAMPS", "TB_DEPTH_GPU",
        "TB_GPU_RESOLVE", "TB_COLOR_READBACK_CACHE", "TB_DRAW_REMAP_CACHE"
    };
    /* SDK selectors outside copied translation units are stripped at startup too. */
    static const char* const sdk_families[]={"PS3", "PS1_", "RSX_", "SPU_", "SPURS_", "LD_", "VP_", "YDKJ_"};
    for(size_t i=0;i<sizeof sdk_families/sizeof sdk_families[0];++i)
        if(!strncmp(name,sdk_families[i],strlen(sdk_families[i])) &&
           (strstr(name,"TRACE") || strstr(name,"DUMP") || strstr(name,"DEBUG") ||
            strstr(name,"_LOG") || strstr(name,"_PROFILE"))) return 1;
    static const char* const extra[]={"CELLMARK_DUMP", "FLOW_PSSGTRACE", "FP_DUMP", "GCM2D_TRACE", "GCM_CIRCLE_DUMP", "PPU_STACKINFO_LOG", "RTT_DUMP", "SCREENCOPY_DUMP", "SYNC_QTRACE", "SYNC_TRACE", "VDEC_TRACE"};
    for(size_t i=0;i<sizeof extra/sizeof extra[0];++i)
        if(!strncmp(name,extra[i],strlen(extra[i]))) return 1;
    for (size_t i = 0; i < sizeof prefixes / sizeof prefixes[0]; ++i)
        if (!strncmp(name, prefixes[i], strlen(prefixes[i]))) return 1;
    for (size_t i = 0; i < sizeof comparisons / sizeof comparisons[0]; ++i)
        if (!strcmp(name, comparisons[i])) return 1;
    return 0;
}
static inline char* tb_runtime_getenv(const char* name)
{
#if !TB_DEVELOPER_DIAGNOSTICS
    if (tb_diagnostic_environment(name)) return NULL;
#endif
    return getenv(name);
}
