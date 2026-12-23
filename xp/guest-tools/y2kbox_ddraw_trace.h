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
int y2kbox_ddraw_trace_is_active(void);
void y2kbox_ddraw_trace_attach(void *dd_obj, unsigned dd_ver);
void y2kbox_ddraw_trace_try_hook_mci_fns(void *mci_cmd_fn, void *mci_str_fn);
void y2kbox_ddraw_trace_try_hook_winmm(HMODULE winmm_mod);
void y2kbox_ddraw_trace_record_module_a(const char *tag, void *mod_base,
                                        const char *name_hint);
void y2kbox_ddraw_trace_record_module_w(const char *tag, void *mod_base,
                                        const WCHAR *name_hint,
                                        size_t name_chars);

#endif /* Y2KBOX_DDRAW_TRACE_H */
