#include <windows.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>

#define IOCTL_CDROM_READ_TOC           0x00024000u
#define IOCTL_CDROM_RAW_READ           0x0002403Eu
#define IOCTL_CDROM_READ_TOC_EX        0x00024054u
#define IOCTL_SCSI_GET_ADDRESS         0x00041018u
#define IOCTL_SCSI_PASS_THROUGH        0x0004D004u
#define IOCTL_SCSI_PASS_THROUGH_DIRECT 0x0004D014u
#define IOCTL_STORAGE_QUERY_PROPERTY   0x002D1400u
#define SCSI_IOCTL_DATA_IN             1

typedef struct {
    USHORT Length; UCHAR ScsiStatus, PathId, TargetId, Lun, CdbLength, SenseInfoLength, DataIn;
    ULONG DataTransferLength, TimeOutValue;
    PVOID DataBuffer;
    ULONG SenseInfoOffset;
    UCHAR Cdb[16];
} SPTD;
typedef struct { SPTD spt; ULONG filler; UCHAR sense[32]; } SPTD_BUF;

typedef struct {
    USHORT Length; UCHAR ScsiStatus, PathId, TargetId, Lun, CdbLength, SenseInfoLength, DataIn;
    ULONG DataTransferLength, TimeOutValue;
    ULONG_PTR DataBufferOffset;
    ULONG SenseInfoOffset;
    UCHAR Cdb[16];
} SPT;
typedef struct { SPT spt; ULONG filler; UCHAR sense[32]; UCHAR data[4096]; } SPT_BUF;

typedef struct { ULONG PropertyId; ULONG QueryType; UCHAR AdditionalParameters[1]; } SPQ;
typedef struct { UCHAR Format, Reserved1, SessionTrack, Reserved2; } TOC_EX;
typedef struct { LARGE_INTEGER DiskOffset; ULONG SectorCount; ULONG TrackMode; } RAW_READ_INFO;

static unsigned int crc32_buf(const unsigned char *b, unsigned int len) {
    unsigned int c = 0xffffffffu, i, j;
    for (i = 0; i < len; i++) {
        c ^= b[i];
        for (j = 0; j < 8; j++) c = (c >> 1) ^ (0xedb88320u & (unsigned int)(-(int)(c & 1u)));
    }
    return ~c;
}

static void dump_hex(const unsigned char *b, unsigned int n, unsigned int maxn) {
    unsigned int i;
    if (n > maxn) n = maxn;
    if (!n) return;
    printf("    ");
    for (i = 0; i < n; i++) printf("%02X%s", b[i], (i + 1 < n) ? " " : "");
    printf("\n");
}

static void run_spt(HANDLE h, const char *lbl, const unsigned char *cdb, unsigned int len, unsigned int show) {
    SPT_BUF *sb = (SPT_BUF *)calloc(1, sizeof(SPT_BUF));
    DWORD br = 0, err = 0;
    BOOL ok;
    unsigned int xf;
    memset(sb->data, 0xAA, len);
    sb->spt.Length = sizeof(SPT);
    sb->spt.CdbLength = 12;
    sb->spt.SenseInfoLength = sizeof(sb->sense);
    sb->spt.DataIn = SCSI_IOCTL_DATA_IN;
    sb->spt.DataTransferLength = len;
    sb->spt.TimeOutValue = 10;
    sb->spt.DataBufferOffset = offsetof(SPT_BUF, data);
    sb->spt.SenseInfoOffset = offsetof(SPT_BUF, sense);
    memcpy(sb->spt.Cdb, cdb, 12);
    ok = DeviceIoControl(h, IOCTL_SCSI_PASS_THROUGH, sb, sizeof(SPT_BUF), sb, sizeof(SPT_BUF), &br, NULL);
    err = ok ? 0 : GetLastError();
    xf = sb->spt.DataTransferLength; if (xf > len) xf = len;
    printf("  SPT %-10s ok=%d err=%lu st=%02X sk=%02X/%02X/%02X xf=%u crc=%08X\n",
           lbl, ok ? 1 : 0, (unsigned long)err, sb->spt.ScsiStatus,
           sb->sense[2] & 0x0f, sb->sense[12], sb->sense[13], xf, xf ? crc32_buf(sb->data, xf) : 0u);
    dump_hex(sb->data, xf, show);
    free(sb);
}

static int send_sptd(HANDLE h, const unsigned char *cdb, unsigned char *data, unsigned int len, SPTD_BUF *sb, DWORD *err) {
    DWORD br = 0; BOOL ok;
    memset(sb, 0, sizeof(*sb)); memset(data, 0xAA, len);
    sb->spt.Length = sizeof(SPTD); sb->spt.CdbLength = 12;
    sb->spt.SenseInfoLength = sizeof(sb->sense); sb->spt.DataIn = SCSI_IOCTL_DATA_IN;
    sb->spt.DataTransferLength = len; sb->spt.TimeOutValue = 10;
    sb->spt.DataBuffer = data; sb->spt.SenseInfoOffset = offsetof(SPTD_BUF, sense);
    memcpy(sb->spt.Cdb, cdb, 12);
    ok = DeviceIoControl(h, IOCTL_SCSI_PASS_THROUGH_DIRECT, sb, sizeof(*sb), sb, sizeof(*sb), &br, NULL);
    *err = ok ? 0 : GetLastError();
    return ok ? 1 : 0;
}

static void run_sptd(HANDLE h, const char *lbl, const unsigned char *cdb, unsigned int len, unsigned int show) {
    unsigned char *buf = (unsigned char *)malloc(len);
    SPTD_BUF sb; DWORD err = 0;
    int ok = send_sptd(h, cdb, buf, len, &sb, &err);
    unsigned int xf = sb.spt.DataTransferLength; if (xf > len) xf = len;
    printf("  DIR %-10s ok=%d err=%lu st=%02X sk=%02X/%02X/%02X info=%02X%02X%02X%02X xf=%u crc=%08X\n",
           lbl, ok, (unsigned long)err, sb.spt.ScsiStatus,
           sb.sense[2] & 0x0f, sb.sense[12], sb.sense[13],
           sb.sense[3], sb.sense[4], sb.sense[5], sb.sense[6], xf, xf ? crc32_buf(buf, xf) : 0u);
    dump_hex(buf, xf, show);
    free(buf);
}

static void test_drive(const char *drv) {
    char path[32], dos[256], vol[128] = "", fs[64] = "";
    DWORD ser = 0, mcl = 0, flags = 0, br = 0;
    HANDLE h;
    unsigned char buf[4096];
    static const unsigned char c_inq[12]   = {0x12,0,0,0,0x38,0,0,0,0,0,0,0};
    static const unsigned char c_toc0[12]  = {0x43,2,0,0,0,0,0,3,0x24,0,0,0};
    static const unsigned char c_toc2[12]  = {0x43,2,0,0,0,0,0,4,0x45,0x80,0,0};
    static const unsigned char c_ms2a[12]  = {0x5a,8,0x2a,0,0,0,0,0,0x32,0,0,0};
    static const unsigned char c_b9[12]    = {0xb9,0,0,0,1,2,0,1,3,0x10,0,0};
    static const unsigned char c_r801[12]  = {0x28,0,0,0,3,0x21,0,0,1,0,0,0};
    static const unsigned char c_r388[12]  = {0x28,0,0,0,1,0x84,0,0,1,0,0,0};
    static const unsigned char c_r826[12]  = {0x28,0,0,0,3,0x3a,0,0,1,0,0,0};
    static const unsigned char c_be6181[12]= {0xbe,0,0,0,0x18,0x25,0,0,1,0xf8,0,0};
    static const unsigned char c_be945[12] = {0xbe,0,0,0,3,0xb1,0,0,1,0xf8,0,0};
    static const unsigned char c_be826_10[12]={0xbe,0,0,0,3,0x3a,0,0,1,0x10,0,0};

    printf("=== %s ===\n", drv);
    if (QueryDosDeviceA(drv, dos, sizeof(dos))) printf("  DOS: %s\n", dos);
    snprintf(path, sizeof(path), "%s\\", drv);
    if (GetVolumeInformationA(path, vol, sizeof(vol), &ser, &mcl, &flags, fs, sizeof(fs)))
        printf("  VOL: name='%s' ser=%08lX fs='%s' flags=%08lX\n", vol, (unsigned long)ser, fs, (unsigned long)flags);

    snprintf(path, sizeof(path), "\\\\.\\%s", drv);
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { printf("  Open failed: %lu\n", (unsigned long)GetLastError()); return; }

    /* SCSI address */
    memset(buf, 0, 16);
    if (DeviceIoControl(h, IOCTL_SCSI_GET_ADDRESS, NULL, 0, buf, 8, &br, NULL)) {
        printf("  SCSI_ADDR br=%lu: ", (unsigned long)br); dump_hex(buf, br, 8);
    } else printf("  SCSI_ADDR err=%lu\n", (unsigned long)GetLastError());

    /* Storage properties 0 & 1 */
    for (int pid = 0; pid <= 1; pid++) {
        SPQ q = { (ULONG)pid, 0, {0} };
        memset(buf, 0, 512);
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), buf, 512, &br, NULL)) {
            printf("  PROP(%d) br=%lu crc=%08X\n", pid, (unsigned long)br, crc32_buf(buf, br));
            dump_hex(buf, br, 64);
        } else printf("  PROP(%d) err=%lu\n", pid, (unsigned long)GetLastError());
    }

    /* CDROM TOC & TOC_EX */
    memset(buf, 0xAA, 1024);
    if (DeviceIoControl(h, IOCTL_CDROM_READ_TOC, NULL, 0, buf, 804, &br, NULL)) {
        printf("  CD_TOC br=%lu crc=%08X\n", (unsigned long)br, crc32_buf(buf, br));
        dump_hex(buf, br, 24);
    } else printf("  CD_TOC err=%lu\n", (unsigned long)GetLastError());

    for (int fmt = 0; fmt <= 2; fmt += 2) {
        TOC_EX tx = { (UCHAR)(fmt | 0x80), 0, 0, 0 }; /* MSF=1 */
        memset(buf, 0xAA, 1024);
        if (DeviceIoControl(h, IOCTL_CDROM_READ_TOC_EX, &tx, sizeof(tx), buf, 1024, &br, NULL)) {
            printf("  CD_TOC_EX(%d) br=%lu crc=%08X\n", fmt, (unsigned long)br, crc32_buf(buf, br));
            dump_hex(buf, br, 48);
        } else printf("  CD_TOC_EX(%d) err=%lu\n", fmt, (unsigned long)GetLastError());
    }

    /* Non-direct SPT */
    run_spt(h, "INQ56",  c_inq,    0x38, 40);
    run_spt(h, "TOC0",   c_toc0,   0x324, 24);
    run_spt(h, "TOC2",   c_toc2,   0x445, 52);
    run_spt(h, "MS2A",   c_ms2a,   0x32, 36);
    run_spt(h, "B9-73",  c_b9,     2048, 16);

    /* Phase A & extra SPTD checks */
    run_sptd(h, "R10_388",  c_r388,     2048, 16);
    run_sptd(h, "R10_801",  c_r801,     2048, 16);
    run_sptd(h, "BE6181",   c_be6181,   2352, 24);
    run_sptd(h, "BE945",    c_be945,    2352, 24);
    run_sptd(h, "BE826_10", c_be826_10, 2048, 0);
    run_sptd(h, "R10_826",  c_r826,     2048, 0);

    /* Phase A timing (20x R10 801 + BE 6181) */
    {
        LARGE_INTEGER f, t0, t1;
        SPTD_BUF sb; DWORD err = 0; int k;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        for (k = 0; k < 20; k++) {
            send_sptd(h, c_r801, buf, 2048, &sb, &err);
            send_sptd(h, c_be6181, buf, 2352, &sb, &err);
        }
        QueryPerformanceCounter(&t1);
        printf("  TIMING_20x: %.2f ms\n", (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart);
    }

    CloseHandle(h);
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) test_drive(argv[i]);
    return 0;
}