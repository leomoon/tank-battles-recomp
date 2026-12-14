#pragma once
#include "diagnostics_policy.h"
#include <stdint.h>
#if TB_DEVELOPER_DIAGNOSTICS
extern "C" void tb_campaign_trace(void*, unsigned, unsigned);
// Bind only an authoritative session/attempt supplied by the session owner.
// Zero clears the binding. This interface does not negotiate a session.
extern "C" void tb_campaign_trace_bind(uint64_t, uint32_t);
extern "C" void tb_campaign_trace_flush(unsigned);
#define TB_CAMPAIGN_TRACE(ctx,kind,object) tb_campaign_trace(ctx,kind,object)
#define TB_CAMPAIGN_TRACE_BIND(session,attempt) tb_campaign_trace_bind(session,attempt)
#define TB_CAMPAIGN_TRACE_FLUSH(reason) tb_campaign_trace_flush(reason)
#else
#define TB_CAMPAIGN_TRACE(ctx,kind,object) ((void)0)
#define TB_CAMPAIGN_TRACE_BIND(session,attempt) ((void)0)
#define TB_CAMPAIGN_TRACE_FLUSH(reason) ((void)0)
#endif
