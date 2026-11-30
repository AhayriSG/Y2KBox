/*
 * QEMU IDE ATAPI CD-ROM Full BIN/CUE Disc Image Support
 *
 * Implements full CDRWIN/MMC CUE-sheet parsing (all 13 commands, all track
 * modes, all flags including PRE/DCP/4CH/SCMS, BINARY/MOTOROLA/WAVE/AIFF
 * backing files, single/split BINs including cross-file INDEX 00/01 pregaps,
 * sub-indices 00..99, virtual PREGAP/POSTGAP) and ATAPI sector/TOC/subchannel
 * generation.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/ide/cdrom-cue.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#endif

/* 16 MiB cap prevents attempting to parse a misnamed binary image as a CUE */
#define CDROM_CUE_MAX_TEXT_SIZE (16 * 1024 * 1024)
#define CDROM_CUE_MAX_CHUNKS    1024

static void cue_lba_to_msf(uint8_t *buf, int32_t lba)
{
    int64_t total_i = (int64_t)lba + CDROM_PREGAP_SECTORS;
    uint32_t total = total_i < 0 ? 0u : (uint32_t)total_i;
    uint32_t mins = (total / CDROM_FRAMES_PER_SEC) / 60;
    buf[0] = (uint8_t)(mins > 255 ? 255 : mins);
    buf[1] = (uint8_t)((total / CDROM_FRAMES_PER_SEC) % 60);
    buf[2] = (uint8_t)(total % CDROM_FRAMES_PER_SEC);
}

static inline bool cue_is_track1_pregap(const CdromCueImage *img, int32_t lba)
{
    return img && img->nb_tracks > 0 &&
           lba >= -CDROM_PREGAP_SECTORS && lba < 0;
}

static void cue_frames_to_msf(uint8_t *buf, uint32_t frames)
{
    uint32_t mins = (frames / CDROM_FRAMES_PER_SEC) / 60;
    buf[0] = (uint8_t)(mins > 255 ? 255 : mins);
    buf[1] = (uint8_t)((frames / CDROM_FRAMES_PER_SEC) % 60);
    buf[2] = (uint8_t)(frames % CDROM_FRAMES_PER_SEC);
}

bool cdrom_cue_filename_is_cue(const char *filename)
{
    size_t len;

    if (!filename) {
        return false;
    }
    len = strlen(filename);
    return len >= 4 && g_ascii_strcasecmp(filename + len - 4, ".cue") == 0;
}

bool cdrom_cue_track_is_audio(CdromTrackMode mode)
{
    return mode == CDROM_TRACK_AUDIO || mode == CDROM_TRACK_CDG;
}

uint8_t cdrom_cue_track_data_mode(CdromTrackMode mode)
{
    switch (mode) {
    case CDROM_TRACK_AUDIO:
    case CDROM_TRACK_CDG:
        return 0x00;
    case CDROM_TRACK_MODE1_2048:
    case CDROM_TRACK_MODE1_2352:
        return 0x01;
    case CDROM_TRACK_MODE2_2048:
    case CDROM_TRACK_MODE2_2324:
    case CDROM_TRACK_MODE2_2336:
    case CDROM_TRACK_MODE2_2352:
    case CDROM_TRACK_CDI_2336:
    case CDROM_TRACK_CDI_2352:
        return 0x02;
    }
    return 0x01;
}

/* --------------------------------------------------------------------------
 * Cross-platform positioned file I/O (Linux/POSIX pread, Win32 ReadFile)
 * -------------------------------------------------------------------------- */

static void cue_file_init_empty(CdromCueFile *f)
{
    memset(f, 0, sizeof(*f));
#ifdef _WIN32
    f->handle = INVALID_HANDLE_VALUE;
#else
    f->fd = -1;
#endif
}

static void cue_file_close(CdromCueFile *f)
{
#ifdef _WIN32
    if (f->handle && f->handle != INVALID_HANDLE_VALUE) {
        CloseHandle((HANDLE)f->handle);
        f->handle = INVALID_HANDLE_VALUE;
    }
#else
    if (f->fd >= 0) {
        close(f->fd);
        f->fd = -1;
    }
#endif
    g_free(f->path);
    f->path = NULL;
}

static bool cue_file_open(CdromCueFile *f, const char *path, Error **errp)
{
#ifdef _WIN32
    HANDLE h = INVALID_HANDLE_VALUE;
    LARGE_INTEGER li;
    gunichar2 *wpath = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);

    if (wpath) {
        h = CreateFileW((LPCWSTR)wpath, GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        g_free(wpath);
    } else {
        h = CreateFileA(path, GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (h == INVALID_HANDLE_VALUE) {
        error_setg(errp, "cdrom-cue: cannot open '%s' (Windows error %lu)",
                   path, (unsigned long)GetLastError());
        return false;
    }
    if (!GetFileSizeEx(h, &li) || li.QuadPart < 0) {
        error_setg(errp, "cdrom-cue: cannot get size of '%s' (Windows error %lu)",
                   path, (unsigned long)GetLastError());
        CloseHandle(h);
        return false;
    }
    f->handle = (void *)h;
    f->file_size = (int64_t)li.QuadPart;
#else
    struct stat st;
    int fd;

    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        error_setg_errno(errp, errno, "cdrom-cue: cannot open '%s'", path);
        return false;
    }
    if (fstat(fd, &st) < 0) {
        error_setg_errno(errp, errno, "cdrom-cue: cannot stat '%s'", path);
        close(fd);
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        error_setg(errp, "cdrom-cue: '%s' is not a regular file", path);
        close(fd);
        return false;
    }
    f->fd = fd;
    f->file_size = (int64_t)st.st_size;
#endif
    f->data_offset = 0;
    f->data_size = f->file_size;
    return true;
}

static int cue_file_pread(const CdromCueFile *f, uint8_t *buf, size_t count,
                          int64_t offset)
{
    size_t done = 0;

    if (offset < 0) {
        return -EINVAL;
    }

    while (done < count) {
        int64_t pos = offset + (int64_t)done;
#ifdef _WIN32
        OVERLAPPED ov;
        DWORD to_read = (DWORD)MIN(count - done, (size_t)0x7fffffffU);
        DWORD nread = 0;

        memset(&ov, 0, sizeof(ov));
        ov.Offset = (DWORD)((uint64_t)pos & 0xffffffffULL);
        ov.OffsetHigh = (DWORD)((uint64_t)pos >> 32);

        if (!ReadFile((HANDLE)f->handle, buf + done, to_read, &nread, &ov)) {
            if (GetLastError() == ERROR_HANDLE_EOF) {
                memset(buf + done, 0, count - done);
                return 0;
            }
            return -EIO;
        }
        if (nread == 0) {
            memset(buf + done, 0, count - done);
            return 0;
        }
        done += nread;
#else
        ssize_t r = pread(f->fd, buf + done, count - done, (off_t)pos);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -errno;
        }
        if (r == 0) {
            memset(buf + done, 0, count - done);
            return 0;
        }
        done += (size_t)r;
#endif
    }
    return 0;
}

/* --------------------------------------------------------------------------
 * WAVE and AIFF container parsers (for FILE ... WAVE / AIFF)
 * -------------------------------------------------------------------------- */

static bool cue_parse_wave(CdromCueFile *f, Error **errp)
{
    uint8_t hdr[12];
    int64_t pos = 12;
    bool found_fmt = false;
    bool found_data = false;
    int chunks = 0;

    if (f->file_size < 44 || cue_file_pread(f, hdr, 12, 0) < 0) {
        error_setg(errp, "cdrom-cue: '%s' is too small to be a valid WAVE file",
                   f->path);
        return false;
    }
    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        error_setg(errp, "cdrom-cue: '%s' does not have a RIFF/WAVE header",
                   f->path);
        return false;
    }

    while (pos + 8 <= f->file_size && chunks++ < CDROM_CUE_MAX_CHUNKS) {
        uint8_t ch[8];
        uint32_t csize;
        int64_t next_pos;

        if (cue_file_pread(f, ch, 8, pos) < 0) {
            error_setg(errp, "cdrom-cue: I/O error reading WAVE '%s'", f->path);
            return false;
        }
        csize = ldl_le_p(ch + 4);
        pos += 8;

        if (memcmp(ch, "fmt ", 4) == 0) {
            uint8_t fmt[40];
            size_t to_read;
            uint16_t audio_fmt, channels, bits;
            uint32_t rate;

            if (csize < 16 || pos + 16 > f->file_size) {
                error_setg(errp, "cdrom-cue: truncated WAVE fmt chunk in '%s'",
                           f->path);
                return false;
            }
            to_read = MIN((size_t)csize, sizeof(fmt));
            if (cue_file_pread(f, fmt, to_read, pos) < 0) {
                error_setg(errp, "cdrom-cue: I/O error reading WAVE fmt in '%s'",
                           f->path);
                return false;
            }
            audio_fmt = lduw_le_p(fmt);
            channels = lduw_le_p(fmt + 2);
            rate = ldl_le_p(fmt + 4);
            bits = lduw_le_p(fmt + 14);
            if (audio_fmt == 0xfffe && to_read >= 40) {
                static const uint8_t pcm_guid[16] = {
                    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                    0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71
                };
                if (memcmp(fmt + 24, pcm_guid, 16) == 0) {
                    audio_fmt = 1;
                }
            }
            if (audio_fmt != 1 || channels != 2 || rate != 44100 || bits != 16) {
                error_setg(errp,
                           "cdrom-cue: WAVE '%s' must be 44100 Hz 16-bit stereo PCM "
                           "(got fmt=%u ch=%u rate=%u bits=%u)",
                           f->path, audio_fmt, channels, rate, bits);
                return false;
            }
            found_fmt = true;
        } else if (memcmp(ch, "data", 4) == 0) {
            int64_t avail = f->file_size - pos;
            f->data_offset = pos;
            f->data_size = MIN((int64_t)csize, avail);
            found_data = true;
            if (found_fmt) {
                break;
            }
        }

        next_pos = pos + (int64_t)csize + (csize & 1);
        if (next_pos <= pos || next_pos > f->file_size) {
            break;
        }
        pos = next_pos;
    }

    if (!found_fmt || !found_data) {
        error_setg(errp, "cdrom-cue: WAVE '%s' missing fmt or data chunk",
                   f->path);
        return false;
    }
    f->swap_audio_bytes = false;
    return true;
}

static uint32_t aiff_parse_ext80_u32(const uint8_t p[10])
{
    int exp = (((int)(p[0] & 0x7f) << 8) | p[1]) - 16383;
    uint64_t mant = ldq_be_p(p + 2);
    if ((p[0] & 0x80) || exp < 0 || exp > 31) {
        return 0;
    }
    return (uint32_t)(mant >> (63 - exp));
}

static bool cue_parse_aiff(CdromCueFile *f, Error **errp)
{
    uint8_t hdr[12];
    int64_t pos = 12;
    bool is_aifc;
    bool found_comm = false;
    bool found_ssnd = false;
    bool little_endian = false;
    int chunks = 0;

    if (f->file_size < 46 || cue_file_pread(f, hdr, 12, 0) < 0) {
        error_setg(errp, "cdrom-cue: '%s' is too small to be a valid AIFF file",
                   f->path);
        return false;
    }
    if (memcmp(hdr, "FORM", 4) != 0 ||
        (memcmp(hdr + 8, "AIFF", 4) != 0 && memcmp(hdr + 8, "AIFC", 4) != 0)) {
        error_setg(errp, "cdrom-cue: '%s' does not have a FORM/AIFF header",
                   f->path);
        return false;
    }
    is_aifc = memcmp(hdr + 8, "AIFC", 4) == 0;

    while (pos + 8 <= f->file_size && chunks++ < CDROM_CUE_MAX_CHUNKS) {
        uint8_t ch[8];
        uint32_t csize;
        int64_t next_pos;

        if (cue_file_pread(f, ch, 8, pos) < 0) {
            error_setg(errp, "cdrom-cue: I/O error reading AIFF '%s'", f->path);
            return false;
        }
        csize = ldl_be_p(ch + 4);
        pos += 8;

        if (memcmp(ch, "COMM", 4) == 0) {
            uint8_t comm[22];
            size_t need = is_aifc ? 22 : 18;
            uint16_t channels, bits;
            uint32_t rate;

            if (csize < need || pos + (int64_t)need > f->file_size) {
                error_setg(errp, "cdrom-cue: truncated AIFF COMM chunk in '%s'",
                           f->path);
                return false;
            }
            if (cue_file_pread(f, comm, need, pos) < 0) {
                error_setg(errp, "cdrom-cue: I/O error reading AIFF COMM in '%s'",
                           f->path);
                return false;
            }
            channels = lduw_be_p(comm);
            bits = lduw_be_p(comm + 6);
            rate = aiff_parse_ext80_u32(comm + 8);
            if (is_aifc) {
                if (memcmp(comm + 18, "NONE", 4) == 0) {
                    little_endian = false;
                } else if (memcmp(comm + 18, "sowt", 4) == 0) {
                    little_endian = true;
                } else {
                    error_setg(errp,
                               "cdrom-cue: unsupported compressed AIFC in '%s'",
                               f->path);
                    return false;
                }
            }
            if (channels != 2 || bits != 16 || rate != 44100) {
                error_setg(errp,
                           "cdrom-cue: AIFF '%s' must be 44100 Hz 16-bit stereo PCM "
                           "(got ch=%u rate=%u bits=%u)",
                           f->path, channels, rate, bits);
                return false;
            }
            found_comm = true;
        } else if (memcmp(ch, "SSND", 4) == 0) {
            uint8_t ssnd[8];
            uint32_t ssnd_off;
            int64_t pcm_start;
            int64_t chunk_pcm_len;

            if (csize < 8 || pos + 8 > f->file_size) {
                error_setg(errp, "cdrom-cue: truncated AIFF SSND chunk in '%s'",
                           f->path);
                return false;
            }
            if (cue_file_pread(f, ssnd, 8, pos) < 0) {
                error_setg(errp, "cdrom-cue: I/O error reading AIFF SSND in '%s'",
                           f->path);
                return false;
            }
            ssnd_off = ldl_be_p(ssnd);
            if ((int64_t)ssnd_off > (int64_t)csize - 8) {
                error_setg(errp, "cdrom-cue: invalid AIFF SSND offset in '%s'",
                           f->path);
                return false;
            }
            pcm_start = pos + 8 + (int64_t)ssnd_off;
            if (pcm_start > f->file_size) {
                error_setg(errp, "cdrom-cue: AIFF SSND offset past EOF in '%s'",
                           f->path);
                return false;
            }
            chunk_pcm_len = (int64_t)csize - 8 - (int64_t)ssnd_off;
            f->data_offset = pcm_start;
            f->data_size = MIN(chunk_pcm_len, f->file_size - pcm_start);
            found_ssnd = true;
            if (found_comm) {
                break;
            }
        }

        next_pos = pos + (int64_t)csize + (csize & 1);
        if (next_pos <= pos || next_pos > f->file_size) {
            break;
        }
        pos = next_pos;
    }

    if (!found_comm || !found_ssnd) {
        error_setg(errp, "cdrom-cue: AIFF '%s' missing COMM or SSND chunk",
                   f->path);
        return false;
    }
    f->swap_audio_bytes = !little_endian;
    return true;
}

/* --------------------------------------------------------------------------
 * CUE sheet lexical helpers and path resolution
 * -------------------------------------------------------------------------- */

static char *cue_next_token(char **pp, bool *unterminated)
{
    char *p = *pp;
    char *start;

    *unterminated = false;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p == '\0' || *p == '\r' || *p == '\n') {
        *pp = p;
        return NULL;
    }

    if (*p == '"') {
        p++;
        start = p;
        while (*p && *p != '"' && *p != '\r' && *p != '\n') {
            p++;
        }
        if (*p != '"') {
            *unterminated = true;
            *pp = p;
            return NULL;
        }
        *p++ = '\0';
        *pp = p;
        return start;
    }

    start = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        p++;
    }
    if (*p) {
        *p++ = '\0';
    }
    *pp = p;
    return start;
}

static bool cue_has_trailing_tokens(const char *p)
{
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return *p != '\0' && *p != '\r' && *p != '\n';
}

static char *cue_parse_text_arg(char **pp, bool *unterminated)
{
    char *p = *pp;
    char *end;

    *unterminated = false;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p == '\0' || *p == '\r' || *p == '\n') {
        *pp = p;
        return NULL;
    }
    if (*p == '"') {
        return cue_next_token(pp, unterminated);
    }
    end = p + strlen(p);
    while (end > p && (end[-1] == ' ' || end[-1] == '\t' ||
                       end[-1] == '\r' || end[-1] == '\n')) {
        *--end = '\0';
    }
    *pp = end;
    return *p ? p : NULL;
}

static bool cue_parse_uint_range(const char *s, unsigned int min_val,
                                 unsigned int max_val, unsigned int *out)
{
    unsigned int val = 0;
    const char *p = s;

    if (!s || !*s) {
        return false;
    }
    while (*p) {
        if (!g_ascii_isdigit(*p)) {
            return false;
        }
        val = val * 10 + (unsigned int)(*p - '0');
        if (val > max_val) {
            return false;
        }
        p++;
    }
    if (val < min_val) {
        return false;
    }
    *out = val;
    return true;
}

static bool cue_parse_msf(const char *s, uint32_t *frames_out)
{
    const char *c1, *c2;
    char m_buf[8], s_buf[8], f_buf[8];
    size_t m_len, s_len, f_len;
    unsigned int m, sec, f;

    if (!s) {
        return false;
    }
    c1 = strchr(s, ':');
    if (!c1) {
        return false;
    }
    c2 = strchr(c1 + 1, ':');
    if (!c2 || strchr(c2 + 1, ':') != NULL) {
        return false;
    }

    m_len = (size_t)(c1 - s);
    s_len = (size_t)(c2 - (c1 + 1));
    f_len = strlen(c2 + 1);
    if (m_len == 0 || m_len >= sizeof(m_buf) ||
        s_len == 0 || s_len >= sizeof(s_buf) ||
        f_len == 0 || f_len >= sizeof(f_buf)) {
        return false;
    }

    memcpy(m_buf, s, m_len);
    m_buf[m_len] = '\0';
    memcpy(s_buf, c1 + 1, s_len);
    s_buf[s_len] = '\0';
    memcpy(f_buf, c2 + 1, f_len);
    f_buf[f_len] = '\0';

    if (!cue_parse_uint_range(m_buf, 0, 999, &m) ||
        !cue_parse_uint_range(s_buf, 0, 59, &sec) ||
        !cue_parse_uint_range(f_buf, 0, 74, &f)) {
        return false;
    }

    *frames_out = (m * 60u + sec) * CDROM_FRAMES_PER_SEC + f;
    return true;
}

static bool cue_parse_track_mode(const char *mode_str, CdromTrackMode *mode_out,
                                 uint16_t *sector_size, uint16_t *data_offset,
                                 uint8_t *control_out)
{
    if (g_ascii_strcasecmp(mode_str, "AUDIO") == 0) {
        *mode_out = CDROM_TRACK_AUDIO;
        *sector_size = 2352;
        *data_offset = 0;
        *control_out = 0x10;
        return true;
    }
    if (g_ascii_strcasecmp(mode_str, "CDG") == 0) {
        *mode_out = CDROM_TRACK_CDG;
        *sector_size = 2448;
        *data_offset = 0;
        *control_out = 0x10;
        return true;
    }
    if (g_ascii_strcasecmp(mode_str, "MODE1/2048") == 0) {
        *mode_out = CDROM_TRACK_MODE1_2048;
        *sector_size = 2048;
        *data_offset = 0;
        *control_out = 0x14;
        return true;
    }
    if (g_ascii_strcasecmp(mode_str, "MODE1/2352") == 0) {
        *mode_out = CDROM_TRACK_MODE1_2352;
        *sector_size = 2352;
        *data_offset = 16;
        *control_out = 0x14;
        return true;
    }
    if (g_ascii_strcasecmp(mode_str, "MODE2/2048") == 0) {
        *mode_out = CDROM_TRACK_MODE2_2048;
        *sector_size = 2048;
        *data_offset = 0;
        *control_out = 0x14;
        return true;
    }
    if (g_ascii_strcasecmp(mode_str, "MODE2/2324") == 0) {
        *mode_out = CDROM_TRACK_MODE2_2324;
        *sector_size = 2324;
        *data_offset = 0;
        *control_out = 0x14;
        return true;
    }
    if (g_ascii_strcasecmp(mode_str, "MODE2/2336") == 0) {
        *mode_out = CDROM_TRACK_MODE2_2336;
        *sector_size = 2336;
        *data_offset = 8;
        *control_out = 0x14;
        return true;
    }
    if (g_ascii_strcasecmp(mode_str, "MODE2/2352") == 0) {
        *mode_out = CDROM_TRACK_MODE2_2352;
        *sector_size = 2352;
        *data_offset = 24;
        *control_out = 0x14;
        return true;
    }
    if (g_ascii_strcasecmp(mode_str, "CDI/2336") == 0) {
        *mode_out = CDROM_TRACK_CDI_2336;
        *sector_size = 2336;
        *data_offset = 8;
        *control_out = 0x14;
        return true;
    }
    if (g_ascii_strcasecmp(mode_str, "CDI/2352") == 0) {
        *mode_out = CDROM_TRACK_CDI_2352;
        *sector_size = 2352;
        *data_offset = 24;
        *control_out = 0x14;
        return true;
    }
    return false;
}

static const char *cue_cross_basename(const char *path)
{
    const char *p = path;
    const char *base = path;

    while (*p) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
        p++;
    }
    return base;
}

static char *cue_resolve_file_path(const char *cue_dir, const char *raw_name)
{
    g_autofree char *norm = NULL;
    const char *rel;
    const char *base;
    char *candidate;
    GDir *dir;

    if (!raw_name || !*raw_name) {
        return NULL;
    }

    norm = g_strdup(raw_name);
    for (char *p = norm; *p; p++) {
        if (*p == '\\' || *p == '/') {
            *p = G_DIR_SEPARATOR;
        }
    }

    /* 1. Direct absolute path if it exists */
    if (g_path_is_absolute(norm) &&
        g_file_test(norm, G_FILE_TEST_IS_REGULAR)) {
        return g_steal_pointer(&norm);
    }

    /* 2. Relative to the .cue directory */
    rel = norm;
    while (rel[0] == '.' && rel[1] == G_DIR_SEPARATOR) {
        rel += 2;
    }
    candidate = g_build_filename(cue_dir, rel, NULL);
    if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR)) {
        return candidate;
    }
    g_free(candidate);

    /* 3. Basename inside the .cue directory (handles Windows paths in CUE) */
    base = cue_cross_basename(raw_name);
    if (*base) {
        candidate = g_build_filename(cue_dir, base, NULL);
        if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR)) {
            return candidate;
        }
        g_free(candidate);

        /* 4. Case-insensitive scan of the .cue directory */
        dir = g_dir_open(cue_dir, 0, NULL);
        if (dir) {
            const char *entry;
            while ((entry = g_dir_read_name(dir)) != NULL) {
                if (g_ascii_strcasecmp(entry, base) == 0) {
                    candidate = g_build_filename(cue_dir, entry, NULL);
                    if (g_file_test(candidate, G_FILE_TEST_IS_REGULAR)) {
                        g_dir_close(dir);
                        return candidate;
                    }
                    g_free(candidate);
                }
            }
            g_dir_close(dir);
        }
    }

    return NULL;
}

/* --------------------------------------------------------------------------
 * Main CUE parser and extent layout builder
 * -------------------------------------------------------------------------- */

typedef struct FlatIndexRef {
    int track_idx;
    int index_pos;
} FlatIndexRef;

static bool cue_build_layout(CdromCueImage *img, const char *cue_path,
                             Error **errp)
{
    int i, j;
    int total_indices = 0;
    g_autofree FlatIndexRef *flat = NULL;
    g_autofree uint32_t *index_lengths = NULL;
    int flat_count = 0;
    GArray *extents = g_array_new(FALSE, TRUE, sizeof(CdromCueExtent));
    uint32_t cur_lba = 0;

    for (i = 0; i < img->nb_tracks; i++) {
        total_indices += img->tracks[i].nb_indices;
    }
    if (total_indices == 0) {
        error_setg(errp, "cdrom-cue: no track indices in '%s'", cue_path);
        g_array_free(extents, TRUE);
        return false;
    }

    flat = g_new0(FlatIndexRef, total_indices);
    index_lengths = g_new0(uint32_t, total_indices);

    for (i = 0; i < img->nb_tracks; i++) {
        for (j = 0; j < img->tracks[i].nb_indices; j++) {
            flat[flat_count].track_idx = i;
            flat[flat_count].index_pos = j;
            flat_count++;
        }
    }

    /* Pass 1: resolve per-index file byte offsets and sector lengths */
    for (i = 0; i < flat_count; i++) {
        CdromCueTrack *tr = &img->tracks[flat[i].track_idx];
        CdromCueIndex *idx = &tr->indices[flat[i].index_pos];
        const CdromCueFile *f = &img->files[idx->file_idx];
        int64_t byte_offset;
        uint32_t len;

        if (i > 0) {
            const CdromCueTrack *prev_tr = &img->tracks[flat[i - 1].track_idx];
            const CdromCueIndex *prev_idx = &prev_tr->indices[flat[i - 1].index_pos];
            if (prev_idx->file_idx == idx->file_idx) {
                if (idx->file_frame < prev_idx->file_frame) {
                    error_setg(errp,
                               "cdrom-cue: non-monotonic INDEX timestamp at track %02u "
                               "in '%s'", tr->number, cue_path);
                    g_array_free(extents, TRUE);
                    return false;
                }
                byte_offset = prev_idx->file_byte_offset +
                    (int64_t)(idx->file_frame - prev_idx->file_frame) *
                    prev_tr->sector_size;
            } else {
                byte_offset = (int64_t)idx->file_frame * tr->sector_size;
            }
        } else {
            byte_offset = (int64_t)idx->file_frame * tr->sector_size;
        }

        if (byte_offset < 0 || byte_offset > f->data_size) {
            error_setg(errp,
                       "cdrom-cue: track %02u INDEX %02u offset (%" PRId64 ") "
                       "exceeds backing file size (%" PRId64 ") in '%s'",
                       tr->number, idx->number, byte_offset, f->data_size,
                       cue_path);
            g_array_free(extents, TRUE);
            return false;
        }
        idx->file_byte_offset = byte_offset;

        if (i + 1 < flat_count) {
            const CdromCueTrack *next_tr = &img->tracks[flat[i + 1].track_idx];
            const CdromCueIndex *next_idx = &next_tr->indices[flat[i + 1].index_pos];
            if (next_idx->file_idx == idx->file_idx) {
                int64_t need_bytes;
                if (next_idx->file_frame < idx->file_frame) {
                    error_setg(errp,
                               "cdrom-cue: overlapping INDEX timestamps at track %02u "
                               "in '%s'", tr->number, cue_path);
                    g_array_free(extents, TRUE);
                    return false;
                }
                len = next_idx->file_frame - idx->file_frame;
                need_bytes = (int64_t)len * tr->sector_size;
                if (need_bytes > f->data_size - byte_offset) {
                    error_setg(errp,
                               "cdrom-cue: backing file truncated for track %02u "
                               "in '%s'", tr->number, cue_path);
                    g_array_free(extents, TRUE);
                    return false;
                }
            } else {
                len = (uint32_t)((f->data_size - byte_offset) / tr->sector_size);
            }
        } else {
            len = (uint32_t)((f->data_size - byte_offset) / tr->sector_size);
        }

        index_lengths[i] = len;
    }

    /* Pass 2: assign sequential disc LBAs and emit contiguous extents */
    flat_count = 0;
    for (i = 0; i < img->nb_tracks; i++) {
        CdromCueTrack *tr = &img->tracks[i];
        uint8_t last_idx_num = 1;

        tr->start_lba = cur_lba;

        if (tr->pregap_sectors > 0) {
            CdromCueExtent ext;
            if (cur_lba > UINT32_MAX - tr->pregap_sectors) {
                error_setg(errp, "cdrom-cue: disc sector count overflow in '%s'",
                           cue_path);
                g_array_free(extents, TRUE);
                return false;
            }
            memset(&ext, 0, sizeof(ext));
            ext.track_num = tr->number;
            ext.index_num = 0;
            ext.disc_lba = cur_lba;
            ext.length = tr->pregap_sectors;
            ext.file_idx = -1;
            ext.file_offset = 0;
            ext.sector_size = tr->sector_size;
            ext.data_offset = tr->data_offset;
            ext.mode = tr->mode;
            ext.is_pregap = true;
            g_array_append_val(extents, ext);
            cur_lba += tr->pregap_sectors;
        }

        for (j = 0; j < tr->nb_indices; j++) {
            CdromCueIndex *idx = &tr->indices[j];
            uint32_t len = index_lengths[flat_count++];

            idx->disc_lba = cur_lba;
            if (idx->number == 1) {
                tr->index1_lba = cur_lba;
            }
            last_idx_num = idx->number;

            if (len > 0) {
                CdromCueExtent ext;
                const CdromCueFile *f = &img->files[idx->file_idx];

                if (cur_lba > UINT32_MAX - len) {
                    error_setg(errp,
                               "cdrom-cue: disc sector count overflow in '%s'",
                               cue_path);
                    g_array_free(extents, TRUE);
                    return false;
                }
                memset(&ext, 0, sizeof(ext));
                ext.track_num = tr->number;
                ext.index_num = idx->number;
                ext.disc_lba = cur_lba;
                ext.length = len;
                ext.file_idx = idx->file_idx;
                ext.file_offset = f->data_offset + idx->file_byte_offset;
                ext.sector_size = tr->sector_size;
                ext.data_offset = tr->data_offset;
                ext.mode = tr->mode;
                ext.is_pregap = (idx->number == 0);
                g_array_append_val(extents, ext);
                cur_lba += len;
            }
        }

        if (tr->postgap_sectors > 0) {
            CdromCueExtent ext;
            if (cur_lba > UINT32_MAX - tr->postgap_sectors) {
                error_setg(errp, "cdrom-cue: disc sector count overflow in '%s'",
                           cue_path);
                g_array_free(extents, TRUE);
                return false;
            }
            memset(&ext, 0, sizeof(ext));
            ext.track_num = tr->number;
            ext.index_num = last_idx_num;
            ext.disc_lba = cur_lba;
            ext.length = tr->postgap_sectors;
            ext.file_idx = -1;
            ext.file_offset = 0;
            ext.sector_size = tr->sector_size;
            ext.data_offset = tr->data_offset;
            ext.mode = tr->mode;
            ext.is_postgap = true;
            g_array_append_val(extents, ext);
            cur_lba += tr->postgap_sectors;
        }

        tr->end_lba = cur_lba;
        if (tr->end_lba <= tr->start_lba) {
            error_setg(errp, "cdrom-cue: track %02u has zero length in '%s'",
                       tr->number, cue_path);
            g_array_free(extents, TRUE);
            return false;
        }
    }

    if (cur_lba == 0 || extents->len == 0) {
        error_setg(errp, "cdrom-cue: empty disc in '%s'", cue_path);
        g_array_free(extents, TRUE);
        return false;
    }

    img->total_sectors = cur_lba;
    img->nb_extents = (int)extents->len;
    img->extents = (CdromCueExtent *)g_array_free(extents, FALSE);
    return true;
}

static void cue_init_ecc_tables(void);

CdromCueImage *cdrom_cue_open(const char *cue_path, Error **errp)
{
    g_autofree char *contents = NULL;
    g_autofree char *cue_dir = NULL;
    gsize length = 0;
    GError *gerr = NULL;
    CdromCueImage *img;
    char *cursor;
    int line_no = 0;
    int cur_file_idx = -1;
    CdromCueTrack *cur_track = NULL;
    int i;

    if (!cue_path || !*cue_path) {
        error_setg(errp, "cdrom-cue: empty CUE path");
        return NULL;
    }

    if (!g_file_get_contents(cue_path, &contents, &length, &gerr)) {
        error_setg(errp, "cdrom-cue: failed to read '%s': %s",
                   cue_path, gerr ? gerr->message : "unknown error");
        g_clear_error(&gerr);
        return NULL;
    }
    if (length == 0) {
        error_setg(errp, "cdrom-cue: CUE file '%s' is empty", cue_path);
        return NULL;
    }
    if (length > CDROM_CUE_MAX_TEXT_SIZE) {
        error_setg(errp, "cdrom-cue: '%s' exceeds maximum CUE sheet size",
                   cue_path);
        return NULL;
    }
    if (memchr(contents, '\0', length) != NULL) {
        error_setg(errp, "cdrom-cue: '%s' contains NUL bytes (not a text CUE sheet)",
                   cue_path);
        return NULL;
    }

    cue_init_ecc_tables();
    img = g_new0(CdromCueImage, 1);
    for (i = 0; i < CDROM_MAX_FILES; i++) {
        cue_file_init_empty(&img->files[i]);
    }

    cue_dir = g_path_get_dirname(cue_path);
    cursor = contents;

    /* Strip UTF-8 BOM if present */
    if (length >= 3 &&
        (uint8_t)cursor[0] == 0xef &&
        (uint8_t)cursor[1] == 0xbb &&
        (uint8_t)cursor[2] == 0xbf) {
        cursor += 3;
    }

    while (*cursor) {
        char *line = cursor;
        char *p;
        char *kw;
        bool unterminated = false;

        line_no++;
        while (*cursor && *cursor != '\n' && *cursor != '\r') {
            cursor++;
        }
        if (*cursor == '\r') {
            *cursor++ = '\0';
            if (*cursor == '\n') {
                cursor++;
            }
        } else if (*cursor == '\n') {
            *cursor++ = '\0';
        }

        p = line;
        kw = cue_next_token(&p, &unterminated);
        if (unterminated) {
            error_setg(errp, "cdrom-cue: unterminated string at line %d of '%s'",
                       line_no, cue_path);
            goto fail;
        }
        if (!kw || *kw == '\0') {
            continue;
        }

        /* REM comments consume the entire remainder of the line */
        if (g_ascii_strcasecmp(kw, "REM") == 0) {
            continue;
        }

        if (g_ascii_strcasecmp(kw, "CATALOG") == 0) {
            char *mcn;
            size_t k;

            if (cur_track != NULL) {
                error_setg(errp, "cdrom-cue: CATALOG inside TRACK at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (img->has_catalog) {
                error_setg(errp, "cdrom-cue: duplicate CATALOG at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            mcn = cue_next_token(&p, &unterminated);
            if (unterminated || !mcn || cue_has_trailing_tokens(p) ||
                strlen(mcn) != 13) {
                error_setg(errp,
                           "cdrom-cue: CATALOG must be 13 digits at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            for (k = 0; k < 13; k++) {
                if (!g_ascii_isdigit(mcn[k])) {
                    error_setg(errp,
                               "cdrom-cue: CATALOG must be 13 digits at line %d of '%s'",
                               line_no, cue_path);
                    goto fail;
                }
            }
            memcpy(img->catalog, mcn, 14);
            img->has_catalog = true;
            continue;
        }

        if (g_ascii_strcasecmp(kw, "CDTEXTFILE") == 0) {
            char *path_arg;

            if (cur_track != NULL) {
                error_setg(errp,
                           "cdrom-cue: CDTEXTFILE inside TRACK at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (img->cdtextfile != NULL) {
                error_setg(errp,
                           "cdrom-cue: duplicate CDTEXTFILE at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            path_arg = cue_next_token(&p, &unterminated);
            if (unterminated || !path_arg || !*path_arg ||
                cue_has_trailing_tokens(p)) {
                error_setg(errp,
                           "cdrom-cue: malformed CDTEXTFILE at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            img->cdtextfile = g_strdup(path_arg);
            continue;
        }

        if (g_ascii_strcasecmp(kw, "TITLE") == 0 ||
            g_ascii_strcasecmp(kw, "PERFORMER") == 0 ||
            g_ascii_strcasecmp(kw, "SONGWRITER") == 0) {
            char *val = cue_parse_text_arg(&p, &unterminated);
            char **slot;

            if (unterminated || !val || cue_has_trailing_tokens(p)) {
                error_setg(errp, "cdrom-cue: malformed %s at line %d of '%s'",
                           kw, line_no, cue_path);
                goto fail;
            }
            if (g_ascii_strcasecmp(kw, "TITLE") == 0) {
                slot = cur_track ? &cur_track->title : &img->title;
            } else if (g_ascii_strcasecmp(kw, "PERFORMER") == 0) {
                slot = cur_track ? &cur_track->performer : &img->performer;
            } else {
                slot = cur_track ? &cur_track->songwriter : &img->songwriter;
            }
            g_free(*slot);
            *slot = g_strdup(val);
            continue;
        }

        if (g_ascii_strcasecmp(kw, "FILE") == 0) {
            char *fname = cue_next_token(&p, &unterminated);
            char *ftype;
            CdromCueFileType file_type;
            char *full_path;
            CdromCueFile *f;

            if (unterminated || !fname || !*fname) {
                error_setg(errp, "cdrom-cue: malformed FILE at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            ftype = cue_next_token(&p, &unterminated);
            if (unterminated || !ftype || cue_has_trailing_tokens(p)) {
                error_setg(errp, "cdrom-cue: malformed FILE at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }

            if (g_ascii_strcasecmp(ftype, "BINARY") == 0) {
                file_type = CDROM_CUE_FILE_BINARY;
            } else if (g_ascii_strcasecmp(ftype, "MOTOROLA") == 0) {
                file_type = CDROM_CUE_FILE_MOTOROLA;
            } else if (g_ascii_strcasecmp(ftype, "WAVE") == 0) {
                file_type = CDROM_CUE_FILE_WAVE;
            } else if (g_ascii_strcasecmp(ftype, "AIFF") == 0) {
                file_type = CDROM_CUE_FILE_AIFF;
            } else if (g_ascii_strcasecmp(ftype, "MP3") == 0) {
                error_setg(errp,
                           "cdrom-cue: FILE type 'MP3' is not supported at line %d "
                           "of '%s' (use BINARY, MOTOROLA, WAVE, or AIFF)",
                           line_no, cue_path);
                goto fail;
            } else {
                error_setg(errp,
                           "cdrom-cue: invalid FILE type '%s' at line %d of '%s'",
                           ftype, line_no, cue_path);
                goto fail;
            }

            if (img->nb_files >= CDROM_MAX_FILES) {
                error_setg(errp, "cdrom-cue: too many FILE entries in '%s'",
                           cue_path);
                goto fail;
            }

            full_path = cue_resolve_file_path(cue_dir, fname);
            if (!full_path) {
                error_setg(errp,
                           "cdrom-cue: referenced file '%s' not found for '%s'",
                           fname, cue_path);
                goto fail;
            }

            cur_file_idx = img->nb_files++;
            f = &img->files[cur_file_idx];
            f->path = full_path;
            f->type = file_type;
            f->swap_audio_bytes = (file_type == CDROM_CUE_FILE_MOTOROLA);

            if (!cue_file_open(f, full_path, errp)) {
                goto fail;
            }
            if (file_type == CDROM_CUE_FILE_WAVE && !cue_parse_wave(f, errp)) {
                goto fail;
            }
            if (file_type == CDROM_CUE_FILE_AIFF && !cue_parse_aiff(f, errp)) {
                goto fail;
            }

            /*
             * Preserve cur_track only across the Redump/EAC split-file pregap
             * pattern (TRACK N + INDEX 00 in previous FILE, followed by a new
             * FILE and INDEX 01 00:00:00). Otherwise clear cur_track.
             */
            if (!(cur_track && cur_track->nb_indices > 0 &&
                  !cur_track->has_index1)) {
                cur_track = NULL;
            }
            continue;
        }

        if (g_ascii_strcasecmp(kw, "TRACK") == 0) {
            char *num_str;
            char *mode_str;
            unsigned int num;
            CdromCueTrack *tr;

            if (cur_file_idx < 0) {
                error_setg(errp,
                           "cdrom-cue: TRACK before FILE at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (cur_track && !cur_track->has_index1) {
                error_setg(errp,
                           "cdrom-cue: track %02u missing INDEX 01 in '%s'",
                           cur_track->number, cue_path);
                goto fail;
            }
            num_str = cue_next_token(&p, &unterminated);
            if (unterminated || !num_str) {
                error_setg(errp, "cdrom-cue: malformed TRACK at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            mode_str = cue_next_token(&p, &unterminated);
            if (unterminated || !mode_str || cue_has_trailing_tokens(p)) {
                error_setg(errp, "cdrom-cue: malformed TRACK at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (!cue_parse_uint_range(num_str, 1, CDROM_MAX_TRACKS, &num)) {
                error_setg(errp,
                           "cdrom-cue: invalid TRACK number '%s' at line %d of '%s'",
                           num_str, line_no, cue_path);
                goto fail;
            }
            if (img->nb_tracks > 0 &&
                num != (unsigned int)img->tracks[img->nb_tracks - 1].number + 1u) {
                error_setg(errp,
                           "cdrom-cue: non-sequential TRACK %02u (expected %02u) "
                           "at line %d of '%s'",
                           num,
                           (unsigned int)img->tracks[img->nb_tracks - 1].number + 1u,
                           line_no, cue_path);
                goto fail;
            }
            if (img->nb_tracks >= CDROM_MAX_TRACKS) {
                error_setg(errp, "cdrom-cue: too many tracks in '%s'", cue_path);
                goto fail;
            }

            tr = &img->tracks[img->nb_tracks++];
            tr->number = (uint8_t)num;
            if (!cue_parse_track_mode(mode_str, &tr->mode, &tr->sector_size,
                                      &tr->data_offset, &tr->control)) {
                error_setg(errp,
                           "cdrom-cue: unsupported track mode '%s' at line %d of '%s'",
                           mode_str, line_no, cue_path);
                goto fail;
            }
            cur_track = tr;
            continue;
        }

        if (g_ascii_strcasecmp(kw, "FLAGS") == 0) {
            char *fl;
            int flag_count = 0;

            if (!cur_track) {
                error_setg(errp, "cdrom-cue: FLAGS outside TRACK at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (cur_track->has_flags) {
                error_setg(errp,
                           "cdrom-cue: duplicate FLAGS for track %02u at line %d of '%s'",
                           cur_track->number, line_no, cue_path);
                goto fail;
            }
            if (cur_track->nb_indices > 0 || cur_track->has_postgap) {
                error_setg(errp,
                           "cdrom-cue: FLAGS must appear before INDEX at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }

            while ((fl = cue_next_token(&p, &unterminated)) != NULL) {
                if (g_ascii_strcasecmp(fl, "PRE") == 0) {
                    cur_track->flags |= CDROM_CUE_FLAG_PRE;
                    cur_track->control |= 0x01;
                } else if (g_ascii_strcasecmp(fl, "DCP") == 0) {
                    cur_track->flags |= CDROM_CUE_FLAG_DCP;
                    cur_track->control |= 0x02;
                } else if (g_ascii_strcasecmp(fl, "4CH") == 0) {
                    cur_track->flags |= CDROM_CUE_FLAG_4CH;
                    cur_track->control |= 0x08;
                } else if (g_ascii_strcasecmp(fl, "SCMS") == 0) {
                    cur_track->flags |= CDROM_CUE_FLAG_SCMS;
                } else {
                    error_setg(errp,
                               "cdrom-cue: unknown FLAG '%s' at line %d of '%s'",
                               fl, line_no, cue_path);
                    goto fail;
                }
                flag_count++;
            }
            if (unterminated || flag_count == 0) {
                error_setg(errp, "cdrom-cue: malformed FLAGS at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            cur_track->has_flags = true;
            continue;
        }

        if (g_ascii_strcasecmp(kw, "ISRC") == 0) {
            char *code;
            size_t k;

            if (!cur_track) {
                error_setg(errp, "cdrom-cue: ISRC outside TRACK at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (cur_track->has_isrc) {
                error_setg(errp,
                           "cdrom-cue: duplicate ISRC for track %02u at line %d of '%s'",
                           cur_track->number, line_no, cue_path);
                goto fail;
            }
            if (cur_track->nb_indices > 0 || cur_track->has_postgap) {
                error_setg(errp,
                           "cdrom-cue: ISRC must appear before INDEX at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            code = cue_next_token(&p, &unterminated);
            if (unterminated || !code || cue_has_trailing_tokens(p) ||
                strlen(code) != 12) {
                error_setg(errp,
                           "cdrom-cue: ISRC must be 12 alphanumeric characters "
                           "at line %d of '%s'", line_no, cue_path);
                goto fail;
            }
            for (k = 0; k < 12; k++) {
                if (!g_ascii_isalnum(code[k])) {
                    error_setg(errp,
                               "cdrom-cue: invalid ISRC '%s' at line %d of '%s'",
                               code, line_no, cue_path);
                    goto fail;
                }
            }
            memcpy(cur_track->isrc, code, 13);
            cur_track->has_isrc = true;
            continue;
        }

        if (g_ascii_strcasecmp(kw, "PREGAP") == 0) {
            char *msf_str;
            uint32_t frames;

            if (!cur_track) {
                error_setg(errp, "cdrom-cue: PREGAP outside TRACK at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (cur_track->has_pregap) {
                error_setg(errp,
                           "cdrom-cue: duplicate PREGAP for track %02u at line %d of '%s'",
                           cur_track->number, line_no, cue_path);
                goto fail;
            }
            if (cur_track->nb_indices > 0 || cur_track->has_postgap) {
                error_setg(errp,
                           "cdrom-cue: PREGAP must appear before INDEX at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            msf_str = cue_next_token(&p, &unterminated);
            if (unterminated || !msf_str || cue_has_trailing_tokens(p) ||
                !cue_parse_msf(msf_str, &frames)) {
                error_setg(errp, "cdrom-cue: invalid PREGAP MSF at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            cur_track->pregap_sectors = frames;
            cur_track->has_pregap = true;
            continue;
        }

        if (g_ascii_strcasecmp(kw, "POSTGAP") == 0) {
            char *msf_str;
            uint32_t frames;

            if (!cur_track) {
                error_setg(errp,
                           "cdrom-cue: POSTGAP outside TRACK at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (cur_track->has_postgap) {
                error_setg(errp,
                           "cdrom-cue: duplicate POSTGAP for track %02u at line %d of '%s'",
                           cur_track->number, line_no, cue_path);
                goto fail;
            }
            if (!cur_track->has_index1) {
                error_setg(errp,
                           "cdrom-cue: POSTGAP must appear after INDEX 01 at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            msf_str = cue_next_token(&p, &unterminated);
            if (unterminated || !msf_str || cue_has_trailing_tokens(p) ||
                !cue_parse_msf(msf_str, &frames)) {
                error_setg(errp, "cdrom-cue: invalid POSTGAP MSF at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            cur_track->postgap_sectors = frames;
            cur_track->has_postgap = true;
            continue;
        }

        if (g_ascii_strcasecmp(kw, "INDEX") == 0) {
            char *idx_str;
            char *msf_str;
            unsigned int idx_num;
            uint32_t frames;
            CdromCueIndex *idx;

            if (!cur_track || cur_file_idx < 0) {
                error_setg(errp, "cdrom-cue: INDEX outside TRACK at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (cur_track->has_postgap) {
                error_setg(errp,
                           "cdrom-cue: INDEX after POSTGAP at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            idx_str = cue_next_token(&p, &unterminated);
            if (unterminated || !idx_str) {
                error_setg(errp, "cdrom-cue: malformed INDEX at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            msf_str = cue_next_token(&p, &unterminated);
            if (unterminated || !msf_str || cue_has_trailing_tokens(p)) {
                error_setg(errp, "cdrom-cue: malformed INDEX at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (!cue_parse_uint_range(idx_str, 0, 99, &idx_num) ||
                !cue_parse_msf(msf_str, &frames)) {
                error_setg(errp, "cdrom-cue: invalid INDEX at line %d of '%s'",
                           line_no, cue_path);
                goto fail;
            }
            if (cur_track->nb_indices == 0) {
                if (idx_num != 0 && idx_num != 1) {
                    error_setg(errp,
                               "cdrom-cue: first INDEX of track %02u must be 00 or 01 "
                               "at line %d of '%s'",
                               cur_track->number, line_no, cue_path);
                    goto fail;
                }
            } else {
                const CdromCueIndex *prev =
                    &cur_track->indices[cur_track->nb_indices - 1];
                if (idx_num <= prev->number) {
                    error_setg(errp,
                               "cdrom-cue: non-ascending INDEX %02u at line %d of '%s'",
                               idx_num, line_no, cue_path);
                    goto fail;
                }
                if (prev->number == 0 && idx_num != 1) {
                    error_setg(errp,
                               "cdrom-cue: INDEX 00 must be followed by INDEX 01 "
                               "at line %d of '%s'", line_no, cue_path);
                    goto fail;
                }
                if (prev->file_idx == cur_file_idx && frames < prev->file_frame) {
                    error_setg(errp,
                               "cdrom-cue: INDEX %02u timestamp precedes previous INDEX "
                               "at line %d of '%s'", idx_num, line_no, cue_path);
                    goto fail;
                }
            }
            if (cur_track->nb_indices >= CDROM_MAX_INDICES_PER_TRACK) {
                error_setg(errp, "cdrom-cue: too many INDEX entries in '%s'",
                           cue_path);
                goto fail;
            }

            cur_track->indices = g_renew(CdromCueIndex, cur_track->indices,
                                         cur_track->nb_indices + 1);
            idx = &cur_track->indices[cur_track->nb_indices++];
            memset(idx, 0, sizeof(*idx));
            idx->number = (uint8_t)idx_num;
            idx->file_idx = cur_file_idx;
            idx->file_frame = frames;
            if (idx_num == 1) {
                cur_track->has_index1 = true;
            }
            continue;
        }

        error_setg(errp, "cdrom-cue: unknown directive '%s' at line %d of '%s'",
                   kw, line_no, cue_path);
        goto fail;
    }

    if (img->nb_tracks == 0) {
        error_setg(errp, "cdrom-cue: no tracks found in '%s'", cue_path);
        goto fail;
    }
    for (i = 0; i < img->nb_tracks; i++) {
        if (!img->tracks[i].has_index1) {
            error_setg(errp, "cdrom-cue: track %02u missing INDEX 01 in '%s'",
                       img->tracks[i].number, cue_path);
            goto fail;
        }
    }

    if (!cue_build_layout(img, cue_path, errp)) {
        goto fail;
    }

    return img;

fail:
    cdrom_cue_close(img);
    return NULL;
}

void cdrom_cue_close(CdromCueImage *img)
{
    int i;

    if (!img) {
        return;
    }
    for (i = 0; i < img->nb_files; i++) {
        cue_file_close(&img->files[i]);
    }
    for (i = 0; i < img->nb_tracks; i++) {
        g_free(img->tracks[i].indices);
        g_free(img->tracks[i].title);
        g_free(img->tracks[i].performer);
        g_free(img->tracks[i].songwriter);
    }
    g_free(img->extents);
    g_free(img->cdtextfile);
    g_free(img->title);
    g_free(img->performer);
    g_free(img->songwriter);
    g_free(img);
}

/* --------------------------------------------------------------------------
 * Track / Extent lookup helpers (O(log N) binary search)
 * -------------------------------------------------------------------------- */

const CdromCueExtent *cdrom_cue_find_extent(const CdromCueImage *img,
                                            uint32_t lba)
{
    int lo = 0;
    int hi;

    if (!img || img->nb_extents == 0 || lba >= img->total_sectors) {
        return NULL;
    }
    hi = img->nb_extents - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        const CdromCueExtent *ext = &img->extents[mid];
        if (lba < ext->disc_lba) {
            hi = mid - 1;
        } else if (lba >= ext->disc_lba + ext->length) {
            lo = mid + 1;
        } else {
            return ext;
        }
    }
    return NULL;
}

const CdromCueTrack *cdrom_cue_find_track(const CdromCueImage *img,
                                          int32_t lba)
{
    int lo = 0;
    int hi;
    uint32_t ulba;

    if (cue_is_track1_pregap(img, lba)) {
        return &img->tracks[0];
    }
    if (!img || img->nb_tracks == 0 || lba < 0 ||
        (uint32_t)lba >= img->total_sectors) {
        return NULL;
    }
    ulba = (uint32_t)lba;
    hi = img->nb_tracks - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        const CdromCueTrack *tr = &img->tracks[mid];
        if (ulba < tr->start_lba) {
            hi = mid - 1;
        } else if (ulba >= tr->end_lba) {
            lo = mid + 1;
        } else {
            return tr;
        }
    }
    return NULL;
}

const CdromCueTrack *cdrom_cue_find_track_by_number(const CdromCueImage *img,
                                                    uint8_t track_num)
{
    int i;

    if (!img) {
        return NULL;
    }
    for (i = 0; i < img->nb_tracks; i++) {
        if (img->tracks[i].number == track_num) {
            return &img->tracks[i];
        }
    }
    return NULL;
}

bool cdrom_cue_lba_is_audio(const CdromCueImage *img, int32_t lba)
{
    const CdromCueTrack *tr = cdrom_cue_find_track(img, lba);
    return tr != NULL && cdrom_cue_track_is_audio(tr->mode);
}

bool cdrom_cue_range_has_audio(const CdromCueImage *img, int32_t lba,
                               uint32_t count)
{
    int64_t start = lba;
    int64_t end_lba = start + (int64_t)count;
    int i;

    if (!img || count == 0) {
        return false;
    }
    for (i = 0; i < img->nb_tracks; i++) {
        const CdromCueTrack *tr = &img->tracks[i];
        int64_t tr_start = (i == 0) ? -CDROM_PREGAP_SECTORS : (int64_t)tr->start_lba;
        int64_t tr_end = (int64_t)tr->end_lba;

        if (tr_end <= start) {
            continue;
        }
        if (tr_start >= end_lba) {
            break;
        }
        if (cdrom_cue_track_is_audio(tr->mode)) {
            return true;
        }
    }
    return false;
}

bool cdrom_cue_range_has_data(const CdromCueImage *img, int32_t lba,
                              uint32_t count)
{
    int64_t start = lba;
    int64_t end_lba = start + (int64_t)count;
    int i;

    if (!img || count == 0) {
        return false;
    }
    for (i = 0; i < img->nb_tracks; i++) {
        const CdromCueTrack *tr = &img->tracks[i];
        int64_t tr_start = (i == 0) ? -CDROM_PREGAP_SECTORS : (int64_t)tr->start_lba;
        int64_t tr_end = (int64_t)tr->end_lba;

        if (tr_end <= start) {
            continue;
        }
        if (tr_start >= end_lba) {
            break;
        }
        if (!cdrom_cue_track_is_audio(tr->mode)) {
            return true;
        }
    }
    return false;
}

bool cdrom_cue_range_matches_expected(const CdromCueImage *img, int32_t lba,
                                      uint32_t count, uint8_t expected_type)
{
    int64_t start = lba;
    int64_t end_lba = start + (int64_t)count;
    int i;

    if (!img || count == 0 || expected_type == 0) {
        return true;
    }
    for (i = 0; i < img->nb_tracks; i++) {
        const CdromCueTrack *tr = &img->tracks[i];
        int64_t tr_start = (i == 0) ? -CDROM_PREGAP_SECTORS : (int64_t)tr->start_lba;
        int64_t tr_end = (int64_t)tr->end_lba;
        uint8_t dmode;

        if (tr_end <= start) {
            continue;
        }
        if (tr_start >= end_lba) {
            break;
        }
        dmode = cdrom_cue_track_data_mode(tr->mode);
        switch (expected_type) {
        case 1: /* CD-DA */
            if (dmode != 0) {
                return false;
            }
            break;
        case 2: /* Mode 1 */
            if (dmode != 1) {
                return false;
            }
            break;
        case 3: /* Mode 2 formless */
        case 4: /* Mode 2 Form 1 */
        case 5: /* Mode 2 Form 2 */
            if (dmode != 2) {
                return false;
            }
            break;
        default:
            return false;
        }
    }
    return true;
}

/* --------------------------------------------------------------------------
 * ECMA-130 EDC (CRC-32), RS-PC ECC (P/Q parity), and Q-subchannel CRC-16
 * -------------------------------------------------------------------------- */

static uint32_t cue_edc_table[256];
static uint8_t cue_ecc_f_lut[256];
static uint8_t cue_ecc_b_lut[256];
static uint16_t cue_subq_crc16_table[256];
static bool cue_ecc_tables_initialized;

static void cue_init_ecc_tables(void)
{
    uint32_t i, j;

    if (cue_ecc_tables_initialized) {
        return;
    }

    /* ECMA-130 EDC CRC-32: reflected polynomial 0xD8018001 */
    for (i = 0; i < 256; i++) {
        uint32_t c = i;
        for (j = 0; j < 8; j++) {
            c = (c & 1u) ? ((c >> 1) ^ 0xd8018001u) : (c >> 1);
        }
        cue_edc_table[i] = c;
    }

    /* ECMA-130 RS-PC GF(2^8) tables (primitive polynomial 0x11D) */
    for (i = 0; i < 256; i++) {
        uint8_t f = (uint8_t)((i << 1) ^ ((i & 0x80u) ? 0x11du : 0u));
        cue_ecc_f_lut[i] = f;
        cue_ecc_b_lut[i ^ f] = (uint8_t)i;
    }

    /* ECMA-130 Q-subchannel CRC-16-CCITT (polynomial 0x1021) */
    for (i = 0; i < 256; i++) {
        uint16_t crc = (uint16_t)(i << 8);
        for (j = 0; j < 8; j++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
        }
        cue_subq_crc16_table[i] = crc;
    }

    cue_ecc_tables_initialized = true;
}

static uint32_t cue_edc_crc32(const uint8_t *buf, size_t len)
{
    uint32_t crc = 0;
    size_t i;

    cue_init_ecc_tables();
    for (i = 0; i < len; i++) {
        crc = (crc >> 8) ^ cue_edc_table[(crc ^ buf[i]) & 0xffu];
    }
    return crc;
}

static uint16_t cue_subq_crc16(const uint8_t *buf, size_t len)
{
    uint16_t crc = 0;
    size_t i;

    cue_init_ecc_tables();
    for (i = 0; i < len; i++) {
        crc = (uint16_t)((crc << 8) ^
                         cue_subq_crc16_table[((crc >> 8) ^ buf[i]) & 0xffu]);
    }
    return (uint16_t)(crc ^ 0xffffu);
}

static void cue_compute_ecc_block(uint8_t *parity, const uint8_t *data,
                                  uint32_t major_count, uint32_t minor_count,
                                  uint32_t major_mult, uint32_t minor_inc,
                                  bool mask_header)
{
    uint32_t size = major_count * minor_count;
    uint32_t major, minor;

    cue_init_ecc_tables();
    for (major = 0; major < major_count; major++) {
        uint32_t index = (major >> 1) * major_mult + (major & 1u);
        uint8_t ecc_a = 0;
        uint8_t ecc_b = 0;

        for (minor = 0; minor < minor_count; minor++) {
            uint8_t temp = (mask_header && index < 4) ? 0x00 : data[index];
            index += minor_inc;
            if (index >= size) {
                index -= size;
            }
            ecc_a ^= temp;
            ecc_b ^= temp;
            ecc_a = cue_ecc_f_lut[ecc_a];
        }

        parity[major] = cue_ecc_b_lut[cue_ecc_f_lut[ecc_a] ^ ecc_b];
        parity[major + major_count] = parity[major] ^ ecc_b;
    }
}

static void cue_generate_mode1_edc_ecc(uint8_t *raw)
{
    uint32_t edc = cue_edc_crc32(raw, 2064);

    stl_le_p(raw + 2064, edc);
    memset(raw + 2068, 0, 8);
    cue_compute_ecc_block(raw + 2076, raw + 12, 86, 24, 2, 86, false);
    cue_compute_ecc_block(raw + 2248, raw + 12, 52, 43, 86, 88, false);
}

static void cue_generate_mode2_f1_edc_ecc(uint8_t *raw)
{
    uint32_t edc = cue_edc_crc32(raw + 16, 2056);

    stl_le_p(raw + 2072, edc);
    cue_compute_ecc_block(raw + 2076, raw + 12, 86, 24, 2, 86, true);
    cue_compute_ecc_block(raw + 2248, raw + 12, 52, 43, 86, 88, true);
}

static void cue_generate_mode2_f2_edc(uint8_t *raw)
{
    uint32_t edc = cue_edc_crc32(raw + 16, 2332);
    stl_le_p(raw + 2348, edc);
}

static inline uint8_t cue_bin2bcd(uint32_t val)
{
    return (uint8_t)(((val / 10u) << 4) | (val % 10u));
}

/*
 * Validate raw 2352-byte data sector integrity (Sync, Mode, ECMA-130 EDC,
 * and RS-PC ECC P/Q parity), matching physical CD-ROM hardware and 86Box.
 * Returns 0 if valid, CDROM_CUE_ERR_CIRC on Sync/Mode corruption (including
 * all-zero unreadable fills), or CDROM_CUE_ERR_LEC on EDC/ECC mismatch.
 */
static int cue_validate_raw_data_sector(const uint8_t *raw,
                                        CdromTrackMode track_mode)
{
    static const uint8_t sync[12] = {
        0x00, 0xff, 0xff, 0xff, 0xff, 0xff,
        0xff, 0xff, 0xff, 0xff, 0xff, 0x00
    };
    uint8_t mode_byte;

    if (memcmp(raw, sync, 12) != 0) {
        return CDROM_CUE_ERR_CIRC;
    }

    mode_byte = raw[15];
    if (mode_byte == 0x01) {
        uint8_t parity[172];
        uint32_t edc = cue_edc_crc32(raw, 2064);

        if (edc != (uint32_t)ldl_le_p(raw + 2064)) {
            return CDROM_CUE_ERR_LEC;
        }
        cue_compute_ecc_block(parity, raw + 12, 86, 24, 2, 86, false);
        if (memcmp(parity, raw + 2076, 172) != 0) {
            return CDROM_CUE_ERR_LEC;
        }
        cue_compute_ecc_block(parity, raw + 12, 52, 43, 86, 88, false);
        if (memcmp(parity, raw + 2248, 104) != 0) {
            return CDROM_CUE_ERR_LEC;
        }
        return 0;
    }

    if (mode_byte == 0x02) {
        bool is_xa_track = (track_mode == CDROM_TRACK_MODE2_2352 ||
                            track_mode == CDROM_TRACK_CDI_2352);
        bool subhdr_ok = (raw[18] == raw[22]);

        if (is_xa_track && subhdr_ok) {
            bool is_form2 = (raw[18] & 0x20u) != 0;
            if (!is_form2) {
                uint8_t parity[172];
                uint32_t edc = cue_edc_crc32(raw + 16, 2056);

                if (edc != (uint32_t)ldl_le_p(raw + 2072)) {
                    return CDROM_CUE_ERR_LEC;
                }
                cue_compute_ecc_block(parity, raw + 12, 86, 24, 2, 86, true);
                if (memcmp(parity, raw + 2076, 172) != 0) {
                    return CDROM_CUE_ERR_LEC;
                }
                cue_compute_ecc_block(parity, raw + 12, 52, 43, 86, 88, true);
                if (memcmp(parity, raw + 2248, 104) != 0) {
                    return CDROM_CUE_ERR_LEC;
                }
            } else {
                uint32_t stored_edc = (uint32_t)ldl_le_p(raw + 2348);
                if (stored_edc != 0 &&
                    cue_edc_crc32(raw + 16, 2332) != stored_edc) {
                    return CDROM_CUE_ERR_LEC;
                }
            }
        }
        return 0;
    }

    return CDROM_CUE_ERR_CIRC;
}

/* --------------------------------------------------------------------------
 * Sector reading (cooked 2048B, raw 2352B, and flexible MMC-3 READ CD)
 * -------------------------------------------------------------------------- */

static void cue_swap_pcm16(uint8_t *buf, size_t len)
{
    size_t i;

    for (i = 0; i + 1 < len; i += 2) {
        uint8_t t = buf[i];
        buf[i] = buf[i + 1];
        buf[i + 1] = t;
    }
}

static void cue_write_sync_header(uint8_t *buf, int32_t lba, uint8_t mode_byte)
{
    int64_t abs_f_i = (int64_t)lba + CDROM_PREGAP_SECTORS;
    uint32_t abs_f = abs_f_i < 0 ? 0u : (uint32_t)abs_f_i;

    buf[0] = 0x00;
    memset(buf + 1, 0xff, 10);
    buf[11] = 0x00;
    buf[12] = cue_bin2bcd((abs_f / 75u) / 60u);
    buf[13] = cue_bin2bcd((abs_f / 75u) % 60u);
    buf[14] = cue_bin2bcd(abs_f % 75u);
    buf[15] = mode_byte;
}

static void cue_synthesize_zero_sector(CdromTrackMode mode, int32_t lba,
                                       uint8_t *raw)
{
    memset(raw, 0, CDROM_RAW_SECTOR_SIZE);
    if (!cdrom_cue_track_is_audio(mode)) {
        uint8_t dm = cdrom_cue_track_data_mode(mode);
        cue_write_sync_header(raw, lba, dm);
        if (dm == 0x01) {
            cue_generate_mode1_edc_ecc(raw);
        } else if (dm == 0x02) {
            if (mode == CDROM_TRACK_MODE2_2324) {
                static const uint8_t m2f2_subhdr[8] = {
                    0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x20, 0x00
                };
                memcpy(raw + 16, m2f2_subhdr, 8);
                cue_generate_mode2_f2_edc(raw);
            } else {
                static const uint8_t m2f1_subhdr[8] = {
                    0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x08, 0x00
                };
                memcpy(raw + 16, m2f1_subhdr, 8);
                cue_generate_mode2_f1_edc_ecc(raw);
            }
        }
    }
}

/*
 * Read a full 2352-byte sector into raw[], performing EDC/ECC verification on
 * raw 2352-byte data sectors and synthesizing valid headers/EDC/ECC for cooked
 * or virtual pregap/postgap sectors.
 */
static int cue_load_raw_sector(const CdromCueImage *img,
                               const CdromCueExtent *ext, uint32_t lba,
                               uint8_t *raw, bool validate_ecc)
{
    const CdromCueFile *f;
    int64_t offset;
    int ret;

    if (ext->file_idx < 0) {
        cue_synthesize_zero_sector(ext->mode, (int32_t)lba, raw);
        return 0;
    }

    f = &img->files[ext->file_idx];
    offset = ext->file_offset +
             (int64_t)(lba - ext->disc_lba) * ext->sector_size;

    switch (ext->mode) {
    case CDROM_TRACK_AUDIO:
    case CDROM_TRACK_CDG:
        /* CDG sectors are 2448B (2352B main audio + 96B R-W subchannel) */
        ret = cue_file_pread(f, raw, CDROM_RAW_SECTOR_SIZE, offset);
        if (ret == 0 && f->swap_audio_bytes) {
            cue_swap_pcm16(raw, CDROM_RAW_SECTOR_SIZE);
        }
        return ret;

    case CDROM_TRACK_MODE1_2352:
    case CDROM_TRACK_MODE2_2352:
    case CDROM_TRACK_CDI_2352:
        ret = cue_file_pread(f, raw, CDROM_RAW_SECTOR_SIZE, offset);
        if (ret < 0) {
            return ret;
        }
        if (validate_ecc) {
            return cue_validate_raw_data_sector(raw, ext->mode);
        }
        return 0;

    case CDROM_TRACK_MODE1_2048:
        cue_write_sync_header(raw, (int32_t)lba, 0x01);
        ret = cue_file_pread(f, raw + 16, CDROM_COOKED_SECTOR_SIZE, offset);
        if (ret < 0) {
            return ret;
        }
        cue_generate_mode1_edc_ecc(raw);
        return 0;

    case CDROM_TRACK_MODE2_2048: {
        static const uint8_t m2f1_subhdr[8] = {
            0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x08, 0x00
        };
        cue_write_sync_header(raw, (int32_t)lba, 0x02);
        memcpy(raw + 16, m2f1_subhdr, 8);
        ret = cue_file_pread(f, raw + 24, CDROM_COOKED_SECTOR_SIZE, offset);
        if (ret < 0) {
            return ret;
        }
        cue_generate_mode2_f1_edc_ecc(raw);
        return 0;
    }

    case CDROM_TRACK_MODE2_2324: {
        static const uint8_t m2f2_subhdr[8] = {
            0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x20, 0x00
        };
        cue_write_sync_header(raw, (int32_t)lba, 0x02);
        memcpy(raw + 16, m2f2_subhdr, 8);
        ret = cue_file_pread(f, raw + 24, CDROM_MODE2_FORM2_DATA_SIZE, offset);
        if (ret < 0) {
            return ret;
        }
        cue_generate_mode2_f2_edc(raw);
        return 0;
    }

    case CDROM_TRACK_MODE2_2336:
    case CDROM_TRACK_CDI_2336:
        cue_write_sync_header(raw, (int32_t)lba, 0x02);
        return cue_file_pread(f, raw + 16, 2336, offset);
    }

    return -EINVAL;
}

int cdrom_cue_read_data_sector(const CdromCueImage *img, int32_t lba,
                               uint8_t *buf, bool validate_ecc)
{
    const CdromCueExtent *ext;
    int64_t offset;
    uint32_t ulba;

    if (cue_is_track1_pregap(img, lba)) {
        CdromTrackMode mode = img->tracks[0].mode;
        if (cdrom_cue_track_is_audio(mode) ||
            mode == CDROM_TRACK_MODE2_2324) {
            return -EINVAL;
        }
        memset(buf, 0, CDROM_COOKED_SECTOR_SIZE);
        return 0;
    }
    if (lba < 0) {
        return -EINVAL;
    }
    ulba = (uint32_t)lba;
    ext = cdrom_cue_find_extent(img, ulba);

    if (!ext || cdrom_cue_track_is_audio(ext->mode) ||
        ext->mode == CDROM_TRACK_MODE2_2324) {
        return -EINVAL;
    }

    if (ext->file_idx < 0) {
        memset(buf, 0, CDROM_COOKED_SECTOR_SIZE);
        return 0;
    }

    /* Raw 2352-byte data sectors must pass Sync/Mode/EDC/ECC verification */
    if (ext->sector_size == CDROM_RAW_SECTOR_SIZE) {
        uint8_t raw[CDROM_RAW_SECTOR_SIZE];
        int ret = cue_load_raw_sector(img, ext, ulba, raw, validate_ecc);

        if (ret < 0) {
            return ret;
        }
        memcpy(buf, raw + (raw[15] == 0x01 ? 16 : 24),
               CDROM_COOKED_SECTOR_SIZE);
        return 0;
    }

    offset = ext->file_offset +
             (int64_t)(ulba - ext->disc_lba) * ext->sector_size +
             ext->data_offset;
    return cue_file_pread(&img->files[ext->file_idx], buf,
                          CDROM_COOKED_SECTOR_SIZE, offset);
}

int cdrom_cue_read_raw_sector(const CdromCueImage *img, int32_t lba,
                              uint8_t *buf, bool validate_ecc)
{
    const CdromCueExtent *ext;

    if (cue_is_track1_pregap(img, lba)) {
        cue_synthesize_zero_sector(img->tracks[0].mode, lba, buf);
        return 0;
    }
    if (lba < 0) {
        return -EINVAL;
    }
    ext = cdrom_cue_find_extent(img, (uint32_t)lba);

    if (!ext) {
        return -EINVAL;
    }
    return cue_load_raw_sector(img, ext, (uint32_t)lba, buf, validate_ecc);
}

static int cue_sector_main_len(CdromTrackMode mode, uint8_t flags)
{
    uint8_t main_flags = flags & 0xf8u;
    int len = 0;

    if (main_flags == 0) {
        return 0;
    }

    if (cdrom_cue_track_is_audio(mode)) {
        /* MMC-3 Table 255: any non-zero main channel flag on CD-DA reads 2352B */
        return CDROM_RAW_SECTOR_SIZE;
    }

    if (main_flags == 0x08) {
        /* EDC/ECC alone is illegal per MMC-3 Table 255 */
        return -EINVAL;
    }

    if (mode == CDROM_TRACK_MODE1_2048 || mode == CDROM_TRACK_MODE1_2352) {
        if (main_flags & 0x80u) {
            len += 12; /* Sync */
        }
        if (main_flags & 0x20u) {
            len += 4;  /* Header */
        }
        if ((main_flags & 0x40u) && !(main_flags & 0x10u)) {
            len += 8;  /* Sub-header (only when user data omitted on Mode 1) */
        }
        if (main_flags & 0x10u) {
            len += 2048; /* User Data */
        }
        if (main_flags & 0x08u) {
            len += 288;  /* EDC/ECC */
        }
        return len;
    }

    if (mode == CDROM_TRACK_MODE2_2324) {
        if (main_flags & 0x80u) {
            len += 12;
        }
        if (main_flags & 0x20u) {
            len += 4;
        }
        if (main_flags & 0x40u) {
            len += 8;
        }
        if (main_flags & 0x10u) {
            len += 2328; /* 2324 user + 4 EDC */
        }
        return len;
    }

    /* Mode 2 XA Form 1 (MODE2/2048, MODE2/2336, MODE2/2352, CDI/2336, CDI/2352) */
    if (main_flags & 0x80u) {
        len += 12;
    }
    if (main_flags & 0x20u) {
        len += 4;
    }
    if (main_flags & 0x40u) {
        len += 8;
    }
    if (main_flags & 0x10u) {
        len += 2048;
    }
    if (main_flags & 0x08u) {
        len += 280;
    }
    return len;
}

static int cue_extra_len(uint8_t flags, uint8_t subch)
{
    int extra = 0;

    switch (flags & 0x06u) {
    case 0x00:
        break;
    case 0x02:
        extra += 294; /* C2 error bit field */
        break;
    case 0x04:
        extra += 296; /* C2 block error byte + pad + 294B bit field */
        break;
    default:
        return -EINVAL;
    }

    switch (subch & 0x07u) {
    case 0x00:
        break;
    case 0x01:
        extra += 96; /* Raw P-W subchannel */
        break;
    case 0x02:
        extra += 16; /* Formatted Q subchannel */
        break;
    case 0x04:
        extra += 96; /* De-interleaved R-W subchannel */
        break;
    default:
        return -EINVAL;
    }

    return extra;
}

int cdrom_cue_calc_read_cd_len(const CdromCueImage *img, int32_t lba,
                               uint32_t count, uint8_t flags, uint8_t subch)
{
    int64_t start = lba;
    int64_t end_lba = start + (int64_t)count;
    int extra, expected_len = -1;
    int i;

    if (!img || count == 0) {
        return 0;
    }

    extra = cue_extra_len(flags, subch);
    if (extra < 0) {
        return -EINVAL;
    }

    for (i = 0; i < img->nb_tracks; i++) {
        const CdromCueTrack *tr = &img->tracks[i];
        int64_t tr_start = (i == 0) ? -CDROM_PREGAP_SECTORS : (int64_t)tr->start_lba;
        int64_t tr_end = (int64_t)tr->end_lba;
        int main_len, total;

        if (tr_end <= start) {
            continue;
        }
        if (tr_start >= end_lba) {
            break;
        }
        main_len = cue_sector_main_len(tr->mode, flags);
        if (main_len < 0) {
            return -EINVAL;
        }
        total = main_len + extra;
        if (expected_len < 0) {
            expected_len = total;
        } else if (expected_len != total) {
            /* Mixed track range with incompatible per-sector transfer lengths */
            return CDROM_CUE_ERR_ILLEGAL_MODE;
        }
    }

    return expected_len < 0 ? -EINVAL : expected_len;
}

static void cue_build_q_subchannel(const CdromCueImage *img,
                                   const CdromCueExtent *ext, int32_t lba,
                                   uint8_t q[12], bool *p_bit_out)
{
    const CdromCueTrack *tr = cdrom_cue_find_track(img, lba);
    uint8_t control = tr ? tr->control : 0x14;
    uint8_t tnum = tr ? tr->number : 1;
    uint8_t inum = ext ? ext->index_num : (lba < 0 ? 0 : 1);
    int64_t abs_f_i = (int64_t)lba + CDROM_PREGAP_SECTORS;
    uint32_t abs_f = abs_f_i < 0 ? 0u : (uint32_t)abs_f_i;
    uint32_t rel_f = 0;
    uint16_t crc;

    if (tr) {
        int64_t idx1 = (int64_t)tr->index1_lba;
        if ((int64_t)lba < idx1) {
            rel_f = (uint32_t)(idx1 - (int64_t)lba);
        } else {
            rel_f = (uint32_t)((int64_t)lba - idx1);
        }
    }

    /* Raw Q subchannel byte 0 is Control(7..4) | ADR(3..0) */
    q[0] = (uint8_t)(((control & 0x0fu) << 4) | ((control >> 4) & 0x0fu));
    q[1] = cue_bin2bcd(tnum);
    q[2] = cue_bin2bcd(inum);
    q[3] = cue_bin2bcd((rel_f / 75u) / 60u);
    q[4] = cue_bin2bcd((rel_f / 75u) % 60u);
    q[5] = cue_bin2bcd(rel_f % 75u);
    q[6] = 0x00;
    q[7] = cue_bin2bcd((abs_f / 75u) / 60u);
    q[8] = cue_bin2bcd((abs_f / 75u) % 60u);
    q[9] = cue_bin2bcd(abs_f % 75u);
    crc = cue_subq_crc16(q, 10);
    stw_be_p(q + 10, crc);

    if (p_bit_out) {
        *p_bit_out = (inum == 0);
    }
}

int cdrom_cue_read_cd_sector(const CdromCueImage *img, int32_t lba,
                             uint8_t flags, uint8_t subch,
                             uint8_t *buf, int *out_len, bool validate_ecc)
{
    const CdromCueExtent *ext = NULL;
    CdromTrackMode mode;
    uint8_t raw[CDROM_RAW_SECTOR_SIZE];
    uint8_t main_flags = flags & 0xf8u;
    uint8_t *p = buf;
    int ret;

    if (cue_is_track1_pregap(img, lba)) {
        mode = img->tracks[0].mode;
        if (main_flags != 0 || !cdrom_cue_track_is_audio(mode)) {
            cue_synthesize_zero_sector(mode, lba, raw);
        }
    } else {
        if (lba < 0) {
            return -EINVAL;
        }
        ext = cdrom_cue_find_extent(img, (uint32_t)lba);
        if (!ext) {
            return -EINVAL;
        }
        mode = ext->mode;
        if (main_flags != 0 || !cdrom_cue_track_is_audio(mode)) {
            ret = cue_load_raw_sector(img, ext, (uint32_t)lba, raw,
                                      validate_ecc);
            if (ret < 0) {
                return ret;
            }
        }
    }

    if (main_flags != 0) {
        if (cdrom_cue_track_is_audio(mode)) {
            memcpy(p, raw, CDROM_RAW_SECTOR_SIZE);
            p += CDROM_RAW_SECTOR_SIZE;
        } else if (mode == CDROM_TRACK_MODE1_2048 ||
                   mode == CDROM_TRACK_MODE1_2352) {
            if (main_flags & 0x80u) {
                memcpy(p, raw, 12);
                p += 12;
            }
            if (main_flags & 0x20u) {
                memcpy(p, raw + 12, 4);
                p += 4;
            }
            if ((main_flags & 0x40u) && !(main_flags & 0x10u)) {
                memcpy(p, raw + 16, 8);
                p += 8;
            }
            if (main_flags & 0x10u) {
                memcpy(p, raw + 16, 2048);
                p += 2048;
            }
            if (main_flags & 0x08u) {
                memcpy(p, raw + 2064, 288);
                p += 288;
            }
        } else if (mode == CDROM_TRACK_MODE2_2324) {
            if (main_flags & 0x80u) {
                memcpy(p, raw, 12);
                p += 12;
            }
            if (main_flags & 0x20u) {
                memcpy(p, raw + 12, 4);
                p += 4;
            }
            if (main_flags & 0x40u) {
                memcpy(p, raw + 16, 8);
                p += 8;
            }
            if (main_flags & 0x10u) {
                memcpy(p, raw + 24, 2328);
                p += 2328;
            }
        } else {
            /* Mode 2 XA Form 1 layout */
            if (main_flags & 0x80u) {
                memcpy(p, raw, 12);
                p += 12;
            }
            if (main_flags & 0x20u) {
                memcpy(p, raw + 12, 4);
                p += 4;
            }
            if (main_flags & 0x40u) {
                memcpy(p, raw + 16, 8);
                p += 8;
            }
            if (main_flags & 0x10u) {
                memcpy(p, raw + 24, 2048);
                p += 2048;
            }
            if (main_flags & 0x08u) {
                memcpy(p, raw + 2072, 280);
                p += 280;
            }
        }
    }

    /* C2 Error Information (all zero for validated good sectors) */
    if ((flags & 0x06u) == 0x02u) {
        memset(p, 0, 294);
        p += 294;
    } else if ((flags & 0x06u) == 0x04u) {
        memset(p, 0, 296);
        p += 296;
    }

    /* Subchannel selection (MMC-3 Table 256) */
    switch (subch & 0x07u) {
    case 0x00:
        break;
    case 0x01: { /* Raw P-W subchannel (96 bytes interleaved) */
        uint8_t q[12];
        bool p_bit = false;
        int bi, bj;

        memset(p, 0, CDROM_SUBCHANNEL_SIZE);
        if (ext && ext->mode == CDROM_TRACK_CDG && ext->file_idx >= 0) {
            int64_t off = ext->file_offset +
                          (int64_t)((uint32_t)lba - ext->disc_lba) *
                          ext->sector_size + CDROM_RAW_SECTOR_SIZE;
            (void)cue_file_pread(&img->files[ext->file_idx], p,
                                 CDROM_SUBCHANNEL_SIZE, off);
        }
        cue_build_q_subchannel(img, ext, lba, q, &p_bit);
        for (bi = 0; bi < 12; bi++) {
            for (bj = 0; bj < 8; bj++) {
                uint8_t pq = (uint8_t)((p_bit ? 0x80u : 0x00u) |
                                       (((q[bi] >> (7 - bj)) & 1u) << 6));
                p[bi * 8 + bj] = (uint8_t)((p[bi * 8 + bj] & 0x3fu) | pq);
            }
        }
        p += CDROM_SUBCHANNEL_SIZE;
        break;
    }
    case 0x02: { /* Formatted Q subchannel (16 bytes) */
        uint8_t q[12];
        bool p_bit = false;

        cue_build_q_subchannel(img, ext, lba, q, &p_bit);
        memcpy(p, q, 12);
        p[12] = 0;
        p[13] = 0;
        p[14] = 0;
        p[15] = p_bit ? 0x80u : 0x00u;
        p += 16;
        break;
    }
    case 0x04: /* De-interleaved R-W subchannel (96 bytes) */
        memset(p, 0, CDROM_SUBCHANNEL_SIZE);
        if (ext && ext->mode == CDROM_TRACK_CDG && ext->file_idx >= 0) {
            int64_t off = ext->file_offset +
                          (int64_t)((uint32_t)lba - ext->disc_lba) *
                          ext->sector_size + CDROM_RAW_SECTOR_SIZE;
            (void)cue_file_pread(&img->files[ext->file_idx], p,
                                 CDROM_SUBCHANNEL_SIZE, off);
        }
        p += CDROM_SUBCHANNEL_SIZE;
        break;
    default:
        return -EINVAL;
    }

    if (out_len) {
        *out_len = (int)(p - buf);
    }
    return 0;
}

int cdrom_cue_read_track_info(const CdromCueImage *img, uint8_t addr_type,
                              uint32_t addr, uint8_t *buf)
{
    const CdromCueTrack *tr = NULL;
    uint32_t track_len;
    int idx = -1;
    int i;

    if (!img || img->nb_tracks == 0) {
        return -1;
    }

    switch (addr_type & 0x03u) {
    case 0x00: /* Logical Block Address */
        if (cue_is_track1_pregap(img, (int32_t)addr)) {
            idx = 0;
            break;
        }
        for (i = 0; i < img->nb_tracks; i++) {
            if (addr >= img->tracks[i].start_lba &&
                addr < img->tracks[i].end_lba) {
                idx = i;
                break;
            }
        }
        break;
    case 0x01: /* Logical Track Number */
        for (i = 0; i < img->nb_tracks; i++) {
            if (img->tracks[i].number == addr) {
                idx = i;
                break;
            }
        }
        break;
    case 0x02: /* Session Number */
        if (addr == 1) {
            idx = 0;
        }
        break;
    default:
        return -1;
    }

    if (idx < 0) {
        return -1;
    }

    tr = &img->tracks[idx];
    if (idx + 1 < img->nb_tracks) {
        track_len = img->tracks[idx + 1].index1_lba - tr->index1_lba;
    } else {
        track_len = img->total_sectors - tr->index1_lba;
    }

    memset(buf, 0, 36);
    stw_be_p(buf + 0, 34);                  /* Track Information Length */
    buf[2] = tr->number;                    /* Logical Track Number (LSB) */
    buf[3] = 1;                             /* Session Number (LSB) */
    buf[5] = tr->control & 0x0fu;           /* Track Mode (includes DCP/Data) */
    buf[6] = cdrom_cue_track_data_mode(tr->mode); /* Data Mode (0/1/2) */
    stl_be_p(buf + 8, tr->index1_lba);      /* Logical Track Start Address */
    stl_be_p(buf + 24, track_len);          /* Logical Track Size */
    return 36;
}

/* --------------------------------------------------------------------------
 * ATAPI READ TOC (Formats 0, 1, 2) and READ SUB-CHANNEL (Formats 1, 2, 3)
 * -------------------------------------------------------------------------- */

int cdrom_cue_read_toc(const CdromCueImage *img, uint8_t *buf, int msf,
                       int start_track)
{
    uint8_t *q;
    int i, len;
    uint8_t first_track;
    uint8_t last_track;

    if (!img || img->nb_tracks == 0) {
        return -1;
    }
    first_track = img->tracks[0].number;
    last_track = img->tracks[img->nb_tracks - 1].number;

    if (start_track > last_track && start_track != 0xaa) {
        return -1;
    }

    q = buf + 2;
    *q++ = first_track;
    *q++ = last_track;

    if (start_track != 0xaa) {
        for (i = 0; i < img->nb_tracks; i++) {
            const CdromCueTrack *tr = &img->tracks[i];
            if (tr->number < start_track) {
                continue;
            }
            *q++ = 0;
            *q++ = tr->control;
            *q++ = tr->number;
            *q++ = 0;
            if (msf) {
                *q++ = 0;
                cue_lba_to_msf(q, tr->index1_lba);
                q += 3;
            } else {
                stl_be_p(q, tr->index1_lba);
                q += 4;
            }
        }
    }

    /* Lead-out track (0xAA) */
    *q++ = 0;
    *q++ = img->tracks[img->nb_tracks - 1].control;
    *q++ = 0xaa;
    *q++ = 0;
    if (msf) {
        *q++ = 0;
        cue_lba_to_msf(q, img->total_sectors);
        q += 3;
    } else {
        stl_be_p(q, img->total_sectors);
        q += 4;
    }

    len = (int)(q - buf);
    stw_be_p(buf, len - 2);
    return len;
}

int cdrom_cue_read_toc_session(const CdromCueImage *img, uint8_t *buf, int msf)
{
    const CdromCueTrack *first;
    uint8_t *q;
    int len;

    if (!img || img->nb_tracks == 0) {
        return -1;
    }
    first = &img->tracks[0];
    q = buf + 2;

    *q++ = 1; /* first session */
    *q++ = 1; /* last session */
    *q++ = 0;
    *q++ = first->control;
    *q++ = first->number;
    *q++ = 0;
    if (msf) {
        *q++ = 0;
        cue_lba_to_msf(q, first->index1_lba);
        q += 3;
    } else {
        stl_be_p(q, first->index1_lba);
        q += 4;
    }

    len = (int)(q - buf);
    stw_be_p(buf, len - 2);
    return len;
}

int cdrom_cue_read_toc_raw(const CdromCueImage *img, uint8_t *buf, int msf,
                           int session_num)
{
    uint8_t *q;
    int i, len;
    const CdromCueTrack *first;
    const CdromCueTrack *last;
    uint8_t disc_type = 0x00;

    (void)msf; /* MMC-3 Table 422: Full TOC always encodes PMIN/PSEC/PFRAME in MSF */

    if (!img || img->nb_tracks == 0 || session_num > 1) {
        return -1;
    }
    first = &img->tracks[0];
    last = &img->tracks[img->nb_tracks - 1];

    if (first->mode == CDROM_TRACK_CDI_2336 ||
        first->mode == CDROM_TRACK_CDI_2352) {
        disc_type = 0x10; /* CD-I */
    } else if (first->mode == CDROM_TRACK_MODE2_2048 ||
               first->mode == CDROM_TRACK_MODE2_2324 ||
               first->mode == CDROM_TRACK_MODE2_2336 ||
               first->mode == CDROM_TRACK_MODE2_2352) {
        disc_type = 0x20; /* CD-ROM XA */
    }

    q = buf + 2;
    *q++ = 1; /* first session */
    *q++ = 1; /* last session */

    /* POINT 0xA0: first track number & disc type */
    *q++ = 1;
    *q++ = first->control;
    *q++ = 0;
    *q++ = 0xa0;
    *q++ = 0; *q++ = 0; *q++ = 0;
    *q++ = 0;
    *q++ = first->number;
    *q++ = disc_type;
    *q++ = 0x00;

    /* POINT 0xA1: last track number */
    *q++ = 1;
    *q++ = last->control;
    *q++ = 0;
    *q++ = 0xa1;
    *q++ = 0; *q++ = 0; *q++ = 0;
    *q++ = 0;
    *q++ = last->number;
    *q++ = 0x00;
    *q++ = 0x00;

    /* POINT 0xA2: lead-out position (always MSF) */
    *q++ = 1;
    *q++ = last->control;
    *q++ = 0;
    *q++ = 0xa2;
    *q++ = 0; *q++ = 0; *q++ = 0;
    *q++ = 0;
    cue_lba_to_msf(q, img->total_sectors);
    q += 3;

    /* Per-track descriptors (always MSF) */
    for (i = 0; i < img->nb_tracks; i++) {
        const CdromCueTrack *tr = &img->tracks[i];
        *q++ = 1;
        *q++ = tr->control;
        *q++ = 0;
        *q++ = tr->number;
        *q++ = 0; *q++ = 0; *q++ = 0;
        *q++ = 0;
        cue_lba_to_msf(q, tr->index1_lba);
        q += 3;
    }

    len = (int)(q - buf);
    stw_be_p(buf, len - 2);
    return len;
}

int cdrom_cue_read_subchannel(const CdromCueImage *img, uint8_t *buf, int msf,
                              int subq, int format, uint8_t track_num,
                              int32_t cur_lba)
{
    memset(buf, 0, 24);
    buf[0] = 0;
    buf[1] = CDROM_AUDIO_NO_STATUS;

    if (!subq) {
        stw_be_p(buf + 2, 0);
        return 4;
    }

    switch (format) {
    case 0x01: /* CD-ROM Current Position */
    {
        const CdromCueTrack *tr = img ? cdrom_cue_find_track(img, cur_lba)
                                      : NULL;
        const CdromCueExtent *ext = (img && cur_lba >= 0) ?
            cdrom_cue_find_extent(img, (uint32_t)cur_lba) : NULL;
        uint8_t control = tr ? tr->control : 0x14;
        uint8_t tnum = tr ? tr->number : 1;
        uint8_t inum = ext ? ext->index_num : (cur_lba < 0 ? 0 : 1);
        int64_t rel_lba = (int64_t)cur_lba;

        if (tr) {
            rel_lba = (int64_t)cur_lba - (int64_t)tr->index1_lba;
        }

        stw_be_p(buf + 2, 12);
        buf[4] = 0x01;
        buf[5] = control;
        buf[6] = tnum;
        buf[7] = inum;
        if (msf) {
            buf[8] = 0;
            cue_lba_to_msf(buf + 9, cur_lba);
            buf[12] = 0;
            cue_frames_to_msf(buf + 13,
                              (uint32_t)(rel_lba < 0 ? -rel_lba : rel_lba));
        } else {
            stl_be_p(buf + 8, (uint32_t)cur_lba);
            stl_be_p(buf + 12, (uint32_t)(int32_t)rel_lba);
        }
        return 16;
    }
    case 0x02: /* Media Catalog Number (UPC/EAN) */
        stw_be_p(buf + 2, 20);
        buf[4] = 0x02;
        if (img && img->has_catalog) {
            buf[8] = 0x80; /* MCVAL = 1 */
            memcpy(buf + 9, img->catalog, 13);
        }
        return 24;

    case 0x03: /* Track International Standard Recording Code (ISRC) */
    {
        const CdromCueTrack *tr;
        if (img) {
            tr = cdrom_cue_find_track_by_number(img, track_num);
            if (!tr) {
                return -1;
            }
        } else {
            if (track_num != 1) {
                return -1;
            }
            tr = NULL;
        }
        stw_be_p(buf + 2, 20);
        buf[4] = 0x03;
        buf[5] = tr ? tr->control : 0x14;
        buf[6] = tr ? tr->number : 1;
        if (tr && tr->has_isrc) {
            buf[8] = 0x80; /* TCVAL = 1 */
            memcpy(buf + 9, tr->isrc, 12);
        }
        return 24;
    }
    default:
        return -1;
    }
}
