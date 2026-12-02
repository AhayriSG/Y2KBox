/*
 * QEMU IDE ATAPI CD-ROM Full BIN/CUE Disc Image Support
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_IDE_CDROM_CUE_H
#define HW_IDE_CDROM_CUE_H

#include "qemu/osdep.h"

#define CDROM_MAX_TRACKS            99
#define CDROM_MAX_FILES             128
#define CDROM_MAX_INDICES_PER_TRACK 100
#define CDROM_RAW_SECTOR_SIZE       2352
#define CDROM_COOKED_SECTOR_SIZE    2048
#define CDROM_MODE2_FORM2_DATA_SIZE 2324
#define CDROM_SUBCHANNEL_SIZE       96
#define CDROM_MAX_C2_SIZE           296
#define CDROM_CUE_MAX_SECTOR_SIZE   (CDROM_RAW_SECTOR_SIZE + CDROM_MAX_C2_SIZE + CDROM_SUBCHANNEL_SIZE)
#define CDROM_FRAMES_PER_SEC        75
#define CDROM_PREGAP_SECTORS        150 /* 2s Track 1 pregap (LBA -150..-1) */

/* Distinct negative return codes for raw data sector integrity errors */
#define CDROM_CUE_ERR_LEC           (-1001) /* 03/11/05 L-EC uncorrectable error */
#define CDROM_CUE_ERR_CIRC          (-1002) /* 03/11/06 CIRC unrecovered error */
#define CDROM_CUE_ERR_ILLEGAL_MODE  (-1003) /* 05/64/00 Illegal mode for track */

/* MMC-3 Audio Status codes (Table 342) */
#define CDROM_AUDIO_NO_STATUS       0x15

/* CUE FLAGS bitmask (CDRWIN / Red Book subcode flags) */
#define CDROM_CUE_FLAG_PRE          (1u << 0) /* Pre-emphasis (audio) */
#define CDROM_CUE_FLAG_DCP          (1u << 1) /* Digital copy permitted */
#define CDROM_CUE_FLAG_4CH          (1u << 2) /* Four-channel audio */
#define CDROM_CUE_FLAG_SCMS         (1u << 3) /* Serial Copy Management */

typedef enum CdromCueFileType {
    CDROM_CUE_FILE_BINARY = 0,
    CDROM_CUE_FILE_MOTOROLA,
    CDROM_CUE_FILE_WAVE,
    CDROM_CUE_FILE_AIFF,
} CdromCueFileType;

typedef enum CdromTrackMode {
    CDROM_TRACK_AUDIO = 0,
    CDROM_TRACK_CDG,
    CDROM_TRACK_MODE1_2048,
    CDROM_TRACK_MODE1_2352,
    CDROM_TRACK_MODE2_2048,
    CDROM_TRACK_MODE2_2324,
    CDROM_TRACK_MODE2_2336,
    CDROM_TRACK_MODE2_2352,
    CDROM_TRACK_CDI_2336,
    CDROM_TRACK_CDI_2352,
} CdromTrackMode;

typedef struct CdromCueFile {
#ifdef _WIN32
    void *handle;
#else
    int fd;
#endif
    int64_t file_size;
    int64_t data_offset;
    int64_t data_size;
    CdromCueFileType type;
    bool swap_audio_bytes;
    char *path;
} CdromCueFile;

typedef struct CdromCueIndex {
    uint8_t number;          /* 00..99 */
    int file_idx;            /* backing file index */
    uint32_t file_frame;     /* MM:SS:FF converted to frames within file */
    int64_t file_byte_offset;/* byte offset relative to file->data_offset */
    uint32_t disc_lba;       /* resolved disc LBA */
} CdromCueIndex;

typedef struct CdromCueExtent {
    uint8_t track_num;       /* 1..99 */
    uint8_t index_num;       /* 0..99 */
    uint32_t disc_lba;       /* starting LBA on disc */
    uint32_t length;         /* sector count (> 0) */
    int file_idx;            /* -1 for virtual PREGAP/POSTGAP zeros */
    int64_t file_offset;     /* absolute byte offset in backing file */
    uint16_t sector_size;    /* bytes per sector in backing file */
    uint16_t data_offset;    /* offset of 2048-byte user data inside sector */
    CdromTrackMode mode;
    bool is_pregap;
    bool is_postgap;
} CdromCueExtent;

typedef struct CdromCueTrack {
    uint8_t number;          /* 1..99 */
    uint8_t control;         /* ADR (0x10) | Control nibble */
    uint8_t flags;           /* CDROM_CUE_FLAG_* bitmask */
    CdromTrackMode mode;
    uint16_t sector_size;    /* 2048, 2324, 2336, 2352, or 2448 */
    uint16_t data_offset;    /* offset of 2048-byte user data in sector */
    uint32_t pregap_sectors; /* virtual zero sectors from PREGAP */
    uint32_t postgap_sectors;/* virtual zero sectors from POSTGAP */
    uint32_t start_lba;      /* first disc LBA of track (incl. PREGAP/INDEX 00) */
    uint32_t index1_lba;     /* disc LBA of INDEX 01 (reported in TOC) */
    uint32_t end_lba;        /* exclusive disc LBA of track end */
    CdromCueIndex *indices;
    int nb_indices;
    bool has_flags;
    bool has_pregap;
    bool has_postgap;
    bool has_index1;
    bool has_isrc;
    char isrc[13];           /* 12-char ISRC + NUL */
    char *title;
    char *performer;
    char *songwriter;
} CdromCueTrack;

typedef struct CdromCueImage {
    CdromCueFile files[CDROM_MAX_FILES];
    int nb_files;
    CdromCueTrack tracks[CDROM_MAX_TRACKS];
    int nb_tracks;
    CdromCueExtent *extents;
    int nb_extents;
    uint32_t total_sectors;
    bool has_catalog;
    char catalog[14];        /* 13-digit MCN + NUL */
    char *cdtextfile;
    char *title;
    char *performer;
    char *songwriter;
} CdromCueImage;

bool cdrom_cue_filename_is_cue(const char *filename);
CdromCueImage *cdrom_cue_open(const char *cue_path, Error **errp);
void cdrom_cue_close(CdromCueImage *img);

const CdromCueTrack *cdrom_cue_find_track(const CdromCueImage *img,
                                          int32_t lba);
const CdromCueTrack *cdrom_cue_find_track_by_number(const CdromCueImage *img,
                                                    uint8_t track_num);
const CdromCueExtent *cdrom_cue_find_extent(const CdromCueImage *img,
                                            uint32_t lba);

bool cdrom_cue_track_is_audio(CdromTrackMode mode);
bool cdrom_cue_lba_is_audio(const CdromCueImage *img, int32_t lba);
bool cdrom_cue_range_has_audio(const CdromCueImage *img, int32_t lba,
                               uint32_t count);
bool cdrom_cue_range_has_data(const CdromCueImage *img, int32_t lba,
                              uint32_t count);
bool cdrom_cue_range_matches_expected(const CdromCueImage *img, int32_t lba,
                                      uint32_t count, uint8_t expected_type);
uint8_t cdrom_cue_track_data_mode(CdromTrackMode mode);

int cdrom_cue_read_data_sector(const CdromCueImage *img, int32_t lba,
                               uint8_t *buf, bool validate_ecc);
int cdrom_cue_read_raw_sector(const CdromCueImage *img, int32_t lba,
                              uint8_t *buf, bool validate_ecc);
int cdrom_cue_calc_read_cd_len(const CdromCueImage *img, int32_t lba,
                               uint32_t count, uint8_t flags, uint8_t subch);
int cdrom_cue_read_cd_sector(const CdromCueImage *img, int32_t lba,
                             uint8_t flags, uint8_t subch,
                             uint8_t *buf, int *out_len, bool validate_ecc);
int cdrom_cue_read_track_info(const CdromCueImage *img, uint8_t addr_type,
                              uint32_t addr, uint8_t *buf);

int cdrom_cue_read_toc(const CdromCueImage *img, uint8_t *buf, int msf,
                       int start_track);
int cdrom_cue_read_toc_session(const CdromCueImage *img, uint8_t *buf, int msf);
int cdrom_cue_read_toc_raw(const CdromCueImage *img, uint8_t *buf, int msf,
                           int session_num);
int cdrom_cue_read_subchannel(const CdromCueImage *img, uint8_t *buf, int msf,
                              int subq, int format, uint8_t track_num,
                              int32_t cur_lba);

#endif /* HW_IDE_CDROM_CUE_H */
