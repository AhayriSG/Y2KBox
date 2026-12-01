#include <windows.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>

#define IOCTL_SCSI_PASS_THROUGH_DIRECT 0x0004D014u
#define SCSI_IOCTL_DATA_IN 1

typedef struct {
    USHORT Length;
    UCHAR  ScsiStatus;
    UCHAR  PathId;
    UCHAR  TargetId;
    UCHAR  Lun;
    UCHAR  CdbLength;
    UCHAR  SenseInfoLength;
    UCHAR  DataIn;
    ULONG  DataTransferLength;
    ULONG  TimeOutValue;
    PVOID  DataBuffer;
    ULONG  SenseInfoOffset;
    UCHAR  Cdb[16];
} SPTD;

typedef struct {
    SPTD  spt;
    ULONG filler;
    UCHAR sense[32];
} SPTD_BUF;

static unsigned int crc32_buf(const unsigned char *b, unsigned int len) {
    unsigned int c = 0xffffffffu, i, j;
    for (i = 0; i < len; i++) {
        c ^= b[i];
        for (j = 0; j < 8; j++)
            c = (c >> 1) ^ (0xedb88320u & (unsigned int)(-(int)(c & 1u)));
    }
    return ~c;
}

static int send_cdb(HANDLE h, const unsigned char *cdb, int cdb_len,
                    unsigned char *data, unsigned int data_len,
                    SPTD_BUF *sb, DWORD *err_out) {
    DWORD br = 0;
    BOOL ok;
    memset(sb, 0, sizeof(*sb));
    memset(data, 0xAA, data_len);
    sb->spt.Length = sizeof(SPTD);
    sb->spt.CdbLength = (UCHAR)cdb_len;
    sb->spt.SenseInfoLength = sizeof(sb->sense);
    sb->spt.DataIn = SCSI_IOCTL_DATA_IN;
    sb->spt.DataTransferLength = data_len;
    sb->spt.TimeOutValue = 10;
    sb->spt.DataBuffer = data;
    sb->spt.SenseInfoOffset = (ULONG)offsetof(SPTD_BUF, sense);
    memcpy(sb->spt.Cdb, cdb, (size_t)cdb_len);
    ok = DeviceIoControl(h, IOCTL_SCSI_PASS_THROUGH_DIRECT,
                         sb, sizeof(*sb), sb, sizeof(*sb), &br, NULL);
    *err_out = ok ? 0 : GetLastError();
    return ok ? 1 : 0;
}

static void run_one(HANDLE h, const char *label, const unsigned char *cdb,
                    unsigned int len, unsigned int dump) {
    unsigned char *data = (unsigned char *)malloc(len);
    SPTD_BUF sb;
    DWORD err = 0;
    int ok = send_cdb(h, cdb, 12, data, len, &sb, &err);
    unsigned int xf = sb.spt.DataTransferLength;
    unsigned int i, nz = 0, show = dump;
    if (xf > len) xf = len;
    for (i = 0; i < xf; i++) if (data[i] != 0) nz++;
    printf("  %-10s ok=%d err=%lu st=%02X sk=%02X/%02X/%02X info=%02X%02X%02X%02X xf=%u nz=%u crc=%08X\n",
           label, ok, (unsigned long)err, sb.spt.ScsiStatus,
           sb.sense[2] & 0x0f, sb.sense[12], sb.sense[13],
           sb.sense[3], sb.sense[4], sb.sense[5], sb.sense[6],
           xf, nz, xf ? crc32_buf(data, xf) : 0u);
    if (show > xf) show = xf;
    if (show > 0) {
        printf("    ");
        for (i = 0; i < show; i++) printf("%02X%s", data[i], (i + 1 < show) ? " " : "");
        printf("\n");
    }
    free(data);
}

static void test_drive(const char *drv) {
    char path[32];
    HANDLE h;
    unsigned char sec[2352];
    unsigned char *all;
    SPTD_BUF sb;
    DWORD err = 0;
    int lba, errs = 0;

    static const unsigned char c_inq[12]   = {0x12,0,0,0,0x38,0,0,0,0,0,0,0};
    static const unsigned char c_cap[12]   = {0x25,0,0,0,0,0,0,0,0,0,0,0};
    static const unsigned char c_toc0[12]  = {0x43,2,0,0,0,0,0,3,0x24,0,0,0};
    static const unsigned char c_toc2[12]  = {0x43,2,0,0,0,0,0,4,0x45,0x80,0,0};
    static const unsigned char c_ms2a[12]  = {0x5a,8,0x2a,0,0,0,0,0,0x32,0,0,0};
    static const unsigned char c_dinf[12]  = {0x51,0,0,0,0,0,0,0,0x22,0,0,0};
    static const unsigned char c_be16[12]  = {0xbe,0,0,0,0,16,0,0,1,0xf8,0,0};
    static const unsigned char c_be398[12] = {0xbe,0,0,0,1,0x8e,0,0,1,0xf8,0,0};
    static const unsigned char c_be826[12] = {0xbe,0,0,0,3,0x3a,0,0,1,0xf8,0,0};
    static const unsigned char c_b9_10[12] = {0xb9,0,0,0,1,2,0,1,3,0x10,0,0};
    static const unsigned char c_b9_f8[12] = {0xb9,0,0,0,1,2,0,1,3,0xf8,0,0};
    static const unsigned char c_r10m[12]  = {0x28,0,0xff,0xff,0xff,0xb7,0,0,1,0,0,0};
    static const unsigned char c_r500[12]  = {0x28,0,0,0,1,0xf4,0,0,1,0,0,0};

    snprintf(path, sizeof(path), "\\\\.\\%s", drv);
    printf("=== %s ===\n", drv);
    h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("  Open failed: %lu\n", (unsigned long)GetLastError());
        return;
    }
    run_one(h, "INQ",      c_inq,   0x38, 36);
    run_one(h, "CAP",      c_cap,   8,    8);
    run_one(h, "TOC0",     c_toc0,  0x324, 32);
    run_one(h, "TOC2",     c_toc2,  0x445, 64);
    run_one(h, "MS2A",     c_ms2a,  0x32, 48);
    run_one(h, "DINF",     c_dinf,  0x22, 34);
    run_one(h, "BE16",     c_be16,  2352, 24);
    run_one(h, "BE398",    c_be398, 2352, 24);
    run_one(h, "BE826",   c_be826, 2352, 24);
    run_one(h, "B9-73_10", c_b9_10, 2048, 24);
    run_one(h, "B9-73_F8", c_b9_f8, 2352, 24);
    run_one(h, "R10-73",   c_r10m,  2048, 24);
    run_one(h, "R10_500",  c_r500,  2048, 0);

    all = (unsigned char *)calloc(394, 2352);
    for (lba = 398; lba <= 791; lba++) {
        unsigned char cdb[12] = {0xbe,0,(unsigned char)(lba>>24),(unsigned char)(lba>>16),
                                 (unsigned char)(lba>>8),(unsigned char)lba,0,0,1,0xf8,0,0};
        if (!send_cdb(h, cdb, 12, sec, 2352, &sb, &err) ||
            sb.spt.ScsiStatus != 0 || sb.spt.DataTransferLength != 2352) {
            errs++;
        } else {
            memcpy(all + (size_t)(lba - 398) * 2352, sec, 2352);
        }
    }
    printf("  BE398..791 errs=%d crc=%08X\n", errs, crc32_buf(all, 394u * 2352u));
    free(all);
    CloseHandle(h);
}

int main(int argc, char **argv) {
    int i;
    for (i = 1; i < argc; i++) test_drive(argv[i]);
    return 0;
}
