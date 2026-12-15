/*
 * Ring-3 VMPort GuestRPC client for Y2KBox Windows XP Guest Tools.
 *
 * Queries the host-selected GPU compatibility profile over VMware's RPCI
 * channel (port 0x5658, matches hw/i386/vmport.c), guarded by a Vectored
 * Exception Handler so non-VMware/non-Y2KBox environments fall back cleanly.
 */

#include "y2kbox_gpu_common.h"

#define Y2KBOX_VMPORT_MAGIC               0x564D5868u
#define Y2KBOX_VMPORT_PORT                0x5658u
#define Y2KBOX_VMPORT_CMD_MESSAGE         30u
#define Y2KBOX_VMPORT_RPCI_PROTOCOL       0x49435052u
#define Y2KBOX_VMPORT_RPCI_COOKIE_FLAG    0x80000000u

#define Y2KBOX_RPCI_OPEN                  0u
#define Y2KBOX_RPCI_SENDSIZE              1u
#define Y2KBOX_RPCI_SENDPAYLOAD           2u
#define Y2KBOX_RPCI_RECVSIZE              3u
#define Y2KBOX_RPCI_RECVPAYLOAD           4u
#define Y2KBOX_RPCI_RECVSTATUS            5u
#define Y2KBOX_RPCI_CLOSE                 6u
#define Y2KBOX_RPCI_MAX_COMMAND           320u

#define Y2KBOX_RPCI_SUCCESS               0x0001u
#define Y2KBOX_RPCI_DORECV                0x0002u

typedef struct {
    DWORD eax;
    DWORD ebx;
    DWORD ecx;
    DWORD edx;
    DWORD esi;
    DWORD edi;
} Y2KBoxVmportRegs;

typedef struct {
    DWORD channel_id;
    DWORD cookie_lo;
    DWORD cookie_hi;
} Y2KBoxRpciChannel;

static volatile LONG g_y2kbox_vmport_faulted = 0;
static volatile LONG g_y2kbox_rpci_lock = 0;

static LONG WINAPI y2kbox_vmport_veh(EXCEPTION_POINTERS *ep)
{
    if (ep && ep->ExceptionRecord &&
        ep->ExceptionRecord->ExceptionCode == EXCEPTION_PRIV_INSTRUCTION) {
        const unsigned char *ip =
            (const unsigned char *)(uintptr_t)ep->ContextRecord->Eip;
        if (ip && *ip == 0xEDu) { /* in eax, dx */
            g_y2kbox_vmport_faulted = 1;
            ep->ContextRecord->Eip += 1;
            ep->ContextRecord->Eax = 0;
            ep->ContextRecord->Ecx = 0;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static __attribute__((noinline)) int y2kbox_vmport_call(Y2KBoxVmportRegs *r)
{
    PVOID veh = AddVectoredExceptionHandler(1, y2kbox_vmport_veh);
    DWORD dummy_eax;
    g_y2kbox_vmport_faulted = 0;

    __asm__ __volatile__ (
        "pushl %%ebp\n\t"
        "pushl %%ebx\n\t"
        "pushl %%esi\n\t"
        "pushl %%edi\n\t"
        "movl  %%eax, %%ebp\n\t"
        "movl   0(%%ebp), %%eax\n\t"
        "movl   4(%%ebp), %%ebx\n\t"
        "movl   8(%%ebp), %%ecx\n\t"
        "movl  12(%%ebp), %%edx\n\t"
        "movl  16(%%ebp), %%esi\n\t"
        "movl  20(%%ebp), %%edi\n\t"
        "in    %%dx, %%eax\n\t"
        "movl  %%eax,  0(%%ebp)\n\t"
        "movl  %%ebx,  4(%%ebp)\n\t"
        "movl  %%ecx,  8(%%ebp)\n\t"
        "movl  %%edx, 12(%%ebp)\n\t"
        "movl  %%esi, 16(%%ebp)\n\t"
        "movl  %%edi, 20(%%ebp)\n\t"
        "popl  %%edi\n\t"
        "popl  %%esi\n\t"
        "popl  %%ebx\n\t"
        "popl  %%ebp\n\t"
        : "=a"(dummy_eax)
        : "0"(r)
        : "ecx", "edx", "memory"
    );
    (void)dummy_eax;

    if (veh) {
        RemoveVectoredExceptionHandler(veh);
    }
    return !g_y2kbox_vmport_faulted;
}

static int y2kbox_rpci_step(const Y2KBoxRpciChannel *ch, DWORD subcmd,
                            DWORD arg_ebx, DWORD required_flags,
                            DWORD *out_ebx)
{
    Y2KBoxVmportRegs r;
    r.eax = Y2KBOX_VMPORT_MAGIC;
    r.ebx = arg_ebx;
    r.ecx = (subcmd << 16) | Y2KBOX_VMPORT_CMD_MESSAGE;
    r.edx = (ch->channel_id << 16) | Y2KBOX_VMPORT_PORT;
    r.esi = ch->cookie_hi;
    r.edi = ch->cookie_lo;
    if (!y2kbox_vmport_call(&r)) {
        return 0;
    }
    if (out_ebx) {
        *out_ebx = r.ebx;
    }
    return ((r.ecx >> 16) & required_flags) == required_flags;
}

int y2kbox_vmport_rpci(const char *cmd, char *out_buf, size_t out_cap)
{
    Y2KBoxVmportRegs r;
    Y2KBoxRpciChannel ch;
    DWORD cmd_len;
    DWORD reply_len = 0;
    DWORD pos;
    int ok = 0;

    if (!cmd || !out_buf || out_cap < 2) {
        return 0;
    }
    /* The fault flag and vectored exception handler are process-wide. */
    while (InterlockedCompareExchange(&g_y2kbox_rpci_lock, 1, 0) != 0) {
        Sleep(0);
    }
    out_buf[0] = '\0';

    /* 1. Open RPCI channel */
    memset(&r, 0, sizeof(r));
    r.eax = Y2KBOX_VMPORT_MAGIC;
    r.ebx = Y2KBOX_VMPORT_RPCI_PROTOCOL | Y2KBOX_VMPORT_RPCI_COOKIE_FLAG;
    r.ecx = (Y2KBOX_RPCI_OPEN << 16) | Y2KBOX_VMPORT_CMD_MESSAGE;
    r.edx = Y2KBOX_VMPORT_PORT;
    if (!y2kbox_vmport_call(&r) || (((r.ecx >> 16) & Y2KBOX_RPCI_SUCCESS) == 0)) {
        goto out;
    }

    ch.channel_id = (r.edx >> 16) & 0xFFFFu;
    ch.cookie_lo = r.edi & 0xFFFFu;
    ch.cookie_hi = r.esi & 0xFFFFu;

    /* 2. Send request size */
    cmd_len = (DWORD)y2kbox_strnlen(cmd, Y2KBOX_RPCI_MAX_COMMAND);
    if (!y2kbox_rpci_step(&ch, Y2KBOX_RPCI_SENDSIZE, cmd_len,
                          Y2KBOX_RPCI_SUCCESS, NULL)) {
        goto close_chan;
    }

    /* 3. Send request payload (4 bytes per call) */
    for (pos = 0; pos < cmd_len; pos += 4) {
        DWORD chunk = 0;
        DWORD i;
        for (i = 0; i < 4 && (pos + i) < cmd_len; i++) {
            chunk |= ((DWORD)(unsigned char)cmd[pos + i]) << (i * 8);
        }
        if (!y2kbox_rpci_step(&ch, Y2KBOX_RPCI_SENDPAYLOAD, chunk,
                              Y2KBOX_RPCI_SUCCESS, NULL)) {
            goto close_chan;
        }
    }

    /* 4. Receive reply size */
    if (!y2kbox_rpci_step(&ch, Y2KBOX_RPCI_RECVSIZE, 0,
                          Y2KBOX_RPCI_SUCCESS | Y2KBOX_RPCI_DORECV, &reply_len)) {
        goto close_chan;
    }

    /* 5. Receive reply payload (4 bytes per call) */
    for (pos = 0; pos < reply_len; pos += 4) {
        DWORD word = 0;
        DWORD i;
        if (!y2kbox_rpci_step(&ch, Y2KBOX_RPCI_RECVPAYLOAD, Y2KBOX_RPCI_SUCCESS,
                              Y2KBOX_RPCI_SUCCESS, &word)) {
            goto close_chan;
        }
        for (i = 0; i < 4 && (pos + i) < reply_len; i++) {
            if ((pos + i) + 1 < out_cap) {
                out_buf[pos + i] = (char)((word >> (i * 8)) & 0xFFu);
            }
        }
    }
    out_buf[(reply_len < out_cap - 1) ? reply_len : (out_cap - 1)] = '\0';

    /* 6. Acknowledge reply */
    y2kbox_rpci_step(&ch, Y2KBOX_RPCI_RECVSTATUS, Y2KBOX_RPCI_SUCCESS, 0, NULL);
    ok = 1;

close_chan:
    y2kbox_rpci_step(&ch, Y2KBOX_RPCI_CLOSE, 0, 0, NULL);
out:
    InterlockedExchange(&g_y2kbox_rpci_lock, 0);
    return ok;
}

int y2kbox_query_host_gpu_profile(Y2KBoxGpuProfileId *out_id)
{
    char reply[128];
    if (!out_id) {
        return 0;
    }
    if (!y2kbox_vmport_rpci("info-get guestinfo.y2kbox.gpu_identity",
                            reply, sizeof(reply))) {
        return 0;
    }
    if (reply[0] == '1' && reply[1] == ' ') {
        *out_id = y2kbox_parse_profile_key(reply + 2);
        return 1;
    }
    return 0;
}
