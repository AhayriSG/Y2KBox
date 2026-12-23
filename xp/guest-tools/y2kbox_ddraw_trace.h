/*
 * Opt-in DirectDraw 1-7 API tracer and frame-telemetry hook layer for
 * y2kbox_gpu.dll.
 *
 * Completely dormant (zero vtable patches, zero I/O) unless either
 * C:\y2kbox_d3d9_trace.txt exists (diagnostic file tracing) or
 * y2kbox_d3d_perf_enabled() is active (VMPort TELEM reporting).
 */
#ifndef Y2KBOX_DDRAW_TRACE_H
#define Y2KBOX_DDRAW_TRACE_H

#include "y2kbox_gpu_patch.h"

unsigned y2kbox_ddraw_iid_to_ver(const GUID *iid);
const char *y2kbox_ddraw_iid_name(const GUID *iid);
void y2kbox_ddraw_trace_attach(void *dd_obj, unsigned dd_ver);

#endif /* Y2KBOX_DDRAW_TRACE_H */
