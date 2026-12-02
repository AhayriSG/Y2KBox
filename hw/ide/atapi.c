/*
 * QEMU ATAPI Emulation
 *
 * Copyright (c) 2003 Fabrice Bellard
 * Copyright (c) 2006 Openedhand Ltd.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include "qemu/cutils.h"
#include "qemu/timer.h"
#include "hw/scsi/scsi.h"
#include "system/block-backend.h"
#include "scsi/constants.h"
#include "ide-internal.h"
#include "hw/ide/cdrom-cue.h"
#include "trace.h"

#define ATAPI_SECTOR_BITS (2 + BDRV_SECTOR_BITS)
#define ATAPI_SECTOR_SIZE (1 << ATAPI_SECTOR_BITS)
#define IDE_ATAPI_NO_LBA  INT32_MIN

static void ide_atapi_cmd_read_dma_cb(void *opaque, int ret);

static void padstr8(uint8_t *buf, int buf_size, const char *src)
{
    int i;
    for(i = 0; i < buf_size; i++) {
        if (*src)
            buf[i] = *src++;
        else
            buf[i] = ' ';
    }
}

static void lba_to_msf(uint8_t *buf, int lba)
{
    lba += 150;
    buf[0] = (lba / 75) / 60;
    buf[1] = (lba / 75) % 60;
    buf[2] = lba % 75;
}

static bool msf_to_lba(uint8_t m, uint8_t s, uint8_t f, int32_t *lba_out)
{
    if (s >= 60 || f >= 75) {
        return false;
    }
    *lba_out = ((int32_t)m * 60 + (int32_t)s) * 75 + (int32_t)f -
               CDROM_PREGAP_SECTORS;
    return true;
}

static inline bool ide_atapi_validate_ecc(const IDEState *s)
{
    /* Mode Page 0x01 byte 2 bit 0 (DCR): Disable Correction */
    return (s->cd_rw_error_page[0] & 0x01) == 0;
}

/*
 * Model realistic 32x optical head seek latency (1.5 ms .. 16 ms) on
 * non-sequential CUE/BIN reads so timing-sensitive probes distinguish
 * track seeks from sequential/cached reads without slowing down streaming.
 */
static int64_t ide_atapi_cue_seek_delay_ns(IDEState *s, int lba,
                                           int nb_sectors)
{
    int64_t dist;
    int64_t delay_us;

    if (!s->cue) {
        return 0;
    }
    dist = (s->cd_last_end_lba >= 0) ?
           llabs((int64_t)lba - s->cd_last_end_lba) : 0;
    s->cd_last_end_lba = (int64_t)lba + (int64_t)nb_sectors;

    if (dist <= 16) {
        return 0;
    }
    delay_us = 1500 + MIN(dist / 2, (int64_t)14500);
    return delay_us * 1000;
}

void ide_atapi_cancel_seek_timer(IDEState *s, bool abort_dma)
{
    bool was_pending = s->cd_seek_pending;

    if (s->cd_seek_timer) {
        timer_del(s->cd_seek_timer);
    }
    s->cd_seek_pending = false;
    s->cd_seek_delay_ns = 0;
    if (abort_dma && was_pending) {
        block_acct_failed(blk_get_stats(s->blk), &s->acct);
        ide_set_inactive(s, false);
    }
}

void ide_atapi_cd_seek_timer_cb(void *opaque)
{
    IDEState *s = opaque;

    if (!s->cd_seek_pending) {
        return;
    }
    s->cd_seek_pending = false;
    if (!s->cue || s->lba == IDE_ATAPI_NO_LBA) {
        ide_set_inactive(s, false);
        return;
    }
    ide_atapi_cmd_read_dma_cb(s, 0);
}

static inline int media_present(IDEState *s)
{
    return !s->tray_open && s->nb_sectors > 0;
}

/* XXX: DVDs that could fit on a CD will be reported as a CD */
static inline int media_is_dvd(IDEState *s)
{
    return (media_present(s) && !s->cue && s->nb_sectors > CD_MAX_SECTORS);
}

static inline int media_is_cd(IDEState *s)
{
    return (media_present(s) && (s->cue != NULL || s->nb_sectors <= CD_MAX_SECTORS));
}

static void cd_data_to_raw(uint8_t *buf, int lba)
{
    /* sync bytes */
    buf[0] = 0x00;
    memset(buf + 1, 0xff, 10);
    buf[11] = 0x00;
    buf += 12;
    /* MSF */
    lba_to_msf(buf, lba);
    buf[3] = 0x01; /* mode 1 data */
    buf += 4;
    /* data */
    buf += 2048;
    /* XXX: ECC not computed */
    memset(buf, 0, 288);
}

static void cd_read_sector_cb(void *opaque, int ret)
{
    IDEState *s = opaque;
    int et = s->elementary_transfer_size;
    int skip = s->io_buffer_index;
    int nsec = DIV_ROUND_UP(skip + et, s->cd_sector_size);
    uint8_t *buf;
    int i;

    trace_cd_read_sector_cb(s->lba, ret);

    if (ret < 0) {
        block_acct_failed(blk_get_stats(s->blk), &s->acct);
        ide_atapi_io_error(s, ret);
        return;
    }

    block_acct_done(blk_get_stats(s->blk), &s->acct);

    if (s->cd_sector_size == 2352) {
        /* unpack back-to-front so a sector never clobbers an unmoved one */
        for (i = nsec - 1; i >= 0; i--) {
            memmove(s->io_buffer + i * 2352 + 16, s->io_buffer + i * 2048,
                    ATAPI_SECTOR_SIZE);
            cd_data_to_raw(s->io_buffer + i * 2352, s->lba + i);
        }
    }

    s->status &= ~BUSY_STAT;

    s->nsector = (s->nsector & ~7) | ATAPI_INT_REASON_IO;
    s->lcyl = et & 0xff;
    s->hcyl = (et >> 8) & 0xff;
    ide_bus_set_irq(s->bus);

    /* a boundary sector shared with the next burst is re-read there */
    buf = s->io_buffer + skip;
    s->packet_transfer_size -= et;
    s->lba += (skip + et) / s->cd_sector_size;
    s->io_buffer_index = (skip + et) % s->cd_sector_size;
    s->elementary_transfer_size = 0;

    if (ide_transfer_start_norecurse(s, buf, et, ide_atapi_cmd_reply_end)) {
        ide_atapi_cmd_reply_end(s);
    }
}

/*
 * Read the whole elementary transfer (one DRQ burst) in a single async
 * request. No read is issued mid-burst, so unlike the old synchronous
 * rebuffer it cannot deadlock against a concurrent drain.
 */
static int cd_read_sector(IDEState *s)
{
    int et = s->elementary_transfer_size;
    int skip = s->io_buffer_index;
    int nsec = DIV_ROUND_UP(skip + et, s->cd_sector_size);

    if (s->cue) {
        if (s->cd_sector_size <= 0 ||
            s->cd_sector_size > CDROM_CUE_MAX_SECTOR_SIZE) {
            block_acct_invalid(blk_get_stats(s->blk), BLOCK_ACCT_READ);
            return -EINVAL;
        }
    } else if (s->cd_sector_size != 2048 && s->cd_sector_size != 2352) {
        block_acct_invalid(blk_get_stats(s->blk), BLOCK_ACCT_READ);
        return -EINVAL;
    }

    /* a burst is bounded by the byte count limit, so it fits io_buffer */
    assert(nsec * s->cd_sector_size <= s->io_buffer_total_len);

    if (s->cue) {
        int i, ret;
        uint8_t *buf;
        bool validate_ecc = ide_atapi_validate_ecc(s);

        trace_cd_read_sector(s->lba);
        block_acct_start(blk_get_stats(s->blk), &s->acct,
                         nsec * s->cd_sector_size, BLOCK_ACCT_READ);
        for (i = 0; i < nsec; i++) {
            uint8_t *dst = s->io_buffer + i * s->cd_sector_size;
            if (s->cd_read_flags != 0 || s->cd_read_subch != 0) {
                ret = cdrom_cue_read_cd_sector(s->cue, s->lba + i,
                                               s->cd_read_flags,
                                               s->cd_read_subch, dst, NULL,
                                               validate_ecc);
            } else if (s->cd_sector_size == 2352) {
                ret = cdrom_cue_read_raw_sector(s->cue, s->lba + i, dst,
                                                validate_ecc);
            } else {
                ret = cdrom_cue_read_data_sector(s->cue, s->lba + i, dst,
                                                 validate_ecc);
            }
            if (ret < 0) {
                s->lba += i;
                block_acct_failed(blk_get_stats(s->blk), &s->acct);
                return ret;
            }
        }
        block_acct_done(blk_get_stats(s->blk), &s->acct);

        s->status &= ~BUSY_STAT;
        s->nsector = (s->nsector & ~7) | ATAPI_INT_REASON_IO;
        s->lcyl = et & 0xff;
        s->hcyl = (et >> 8) & 0xff;
        ide_bus_set_irq(s->bus);

        buf = s->io_buffer + skip;
        s->packet_transfer_size -= et;
        s->lba += (skip + et) / s->cd_sector_size;
        s->io_buffer_index = (skip + et) % s->cd_sector_size;
        s->elementary_transfer_size = 0;

        if (ide_transfer_start_norecurse(s, buf, et, ide_atapi_cmd_reply_end)) {
            ide_atapi_cmd_reply_end(s);
        }
        return 0;
    }

    /*
     * Read the payload packed at the front of io_buffer; the 2352 raw case is
     * unpacked into place on completion.
     */
    qemu_iovec_init_buf(&s->qiov, s->io_buffer, nsec * ATAPI_SECTOR_SIZE);

    trace_cd_read_sector(s->lba);

    block_acct_start(blk_get_stats(s->blk), &s->acct,
                     nsec * ATAPI_SECTOR_SIZE, BLOCK_ACCT_READ);

    ide_buffered_readv(s, (int64_t)s->lba << 2, &s->qiov, nsec * 4,
                       cd_read_sector_cb, s);

    s->status |= BUSY_STAT;
    return 0;
}

static void ide_atapi_clear_sense(IDEState *s)
{
    s->sense_key = NO_SENSE;
    s->asc = 0;
    s->ascq = 0;
    s->sense_info = 0;
    s->sense_info_valid = false;
}

void ide_atapi_cmd_ok(IDEState *s)
{
    s->error = 0;
    if (s->sense_key != UNIT_ATTENTION) {
        ide_atapi_clear_sense(s);
    }
    s->status = READY_STAT | SEEK_STAT;
    s->nsector = (s->nsector & ~7) | ATAPI_INT_REASON_IO | ATAPI_INT_REASON_CD;
    ide_transfer_stop(s);
    ide_bus_set_irq(s->bus);
}

void ide_atapi_cmd_error_ext(IDEState *s, int sense_key, int asc, int ascq,
                             bool info_valid, uint32_t info)
{
    trace_ide_atapi_cmd_error(s, sense_key, asc, ascq, info);
    s->error = sense_key << 4;
    s->status = READY_STAT | ERR_STAT;
    s->nsector = (s->nsector & ~7) | ATAPI_INT_REASON_IO | ATAPI_INT_REASON_CD;
    s->sense_key = sense_key;
    s->asc = asc;
    s->ascq = ascq;
    s->sense_info_valid = info_valid;
    s->sense_info = info;
    ide_transfer_stop(s);
    ide_bus_set_irq(s->bus);
}

void ide_atapi_cmd_error(IDEState *s, int sense_key, int asc)
{
    ide_atapi_cmd_error_ext(s, sense_key, asc, 0, false, 0);
}

void ide_atapi_io_error(IDEState *s, int ret)
{
    /* XXX: handle more errors */
    if (ret == CDROM_CUE_ERR_LEC) {
        bool valid = (s->lba != IDE_ATAPI_NO_LBA);
        ide_atapi_cmd_error_ext(s, MEDIUM_ERROR, ASC_UNRECOVERED_READ_ERROR,
                                ASCQ_L_EC_UNCORRECTABLE_ERROR,
                                valid, valid ? (uint32_t)s->lba : 0);
    } else if (ret == CDROM_CUE_ERR_CIRC) {
        bool valid = (s->lba != IDE_ATAPI_NO_LBA);
        ide_atapi_cmd_error_ext(s, MEDIUM_ERROR, ASC_UNRECOVERED_READ_ERROR,
                                ASCQ_CIRC_UNRECOVERED_ERROR,
                                valid, valid ? (uint32_t)s->lba : 0);
    } else if (ret == -ENOMEDIUM) {
        ide_atapi_cmd_error(s, NOT_READY,
                            ASC_MEDIUM_NOT_PRESENT);
    } else {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_LOGICAL_BLOCK_OOR);
    }
}

static uint16_t atapi_byte_count_limit(IDEState *s)
{
    uint16_t bcl;

    bcl = s->lcyl | (s->hcyl << 8);
    if (bcl == 0xffff) {
        return 0xfffe;
    }
    return bcl;
}

/* The whole ATAPI transfer logic is handled in this function */
void ide_atapi_cmd_reply_end(IDEState *s)
{
    int byte_count_limit, size, ret;

    trace_ide_atapi_cmd_reply_end(s, s->packet_transfer_size,
                                  s->elementary_transfer_size,
                                  s->io_buffer_index);

    if (s->lba != IDE_ATAPI_NO_LBA && s->packet_transfer_size > 0) {
        byte_count_limit = atapi_byte_count_limit(s);
        trace_ide_atapi_cmd_reply_end_bcl(s, byte_count_limit);
        size = s->packet_transfer_size;
        if (size > byte_count_limit) {
            /* byte count limit must be even if this case */
            if (byte_count_limit & 1) {
                byte_count_limit--;
            }
            size = byte_count_limit;
        }
        s->elementary_transfer_size = size;
        ret = cd_read_sector(s);
        if (ret < 0) {
            ide_atapi_io_error(s, ret);
        }
        return;
    }

    while (s->packet_transfer_size > 0) {
        /* a new transfer is needed */
        s->nsector = (s->nsector & ~7) | ATAPI_INT_REASON_IO;
        ide_bus_set_irq(s->bus);
        byte_count_limit = atapi_byte_count_limit(s);
        trace_ide_atapi_cmd_reply_end_bcl(s, byte_count_limit);
        size = s->packet_transfer_size;
        if (size > byte_count_limit) {
            /* byte count limit must be even if this case */
            if (byte_count_limit & 1) {
                byte_count_limit--;
            }
            size = byte_count_limit;
        }
        s->lcyl = size & 0xff;
        s->hcyl = size >> 8;
        s->elementary_transfer_size = size;
        trace_ide_atapi_cmd_reply_end_new(s, s->status);

        s->packet_transfer_size -= size;
        s->elementary_transfer_size -= size;
        s->io_buffer_index += size;
        assert(size <= s->io_buffer_total_len);
        assert(s->io_buffer_index <= s->io_buffer_total_len);

        /* Some adapters process PIO data right away.  In that case, we need
         * to avoid mutual recursion between ide_transfer_start
         * and ide_atapi_cmd_reply_end.
         */
        if (!ide_transfer_start_norecurse(s,
                                          s->io_buffer + s->io_buffer_index - size,
                                          size, ide_atapi_cmd_reply_end)) {
            return;
        }
    }

    /* end of transfer */
    trace_ide_atapi_cmd_reply_end_eot(s, s->status);
    ide_atapi_cmd_ok(s);
    ide_bus_set_irq(s->bus);
}

/* send a reply of 'size' bytes in s->io_buffer to an ATAPI command */
static void ide_atapi_cmd_reply(IDEState *s, int size, int max_size)
{
    if (size > max_size)
        size = max_size;
    s->lba = IDE_ATAPI_NO_LBA; /* no sector read */
    s->packet_transfer_size = size;
    s->io_buffer_size = size;    /* dma: send the reply data as one chunk */
    s->elementary_transfer_size = 0;

    if (s->atapi_dma) {
        block_acct_start(blk_get_stats(s->blk), &s->acct, size,
                         BLOCK_ACCT_READ);
        s->status = READY_STAT | SEEK_STAT | DRQ_STAT;
        ide_start_dma(s, ide_atapi_cmd_read_dma_cb);
    } else {
        s->status = READY_STAT | SEEK_STAT;
        s->io_buffer_index = 0;
        ide_atapi_cmd_reply_end(s);
    }
}

/* start a CD-ROM read command */
static void ide_atapi_cmd_read_pio(IDEState *s, int lba, int nb_sectors,
                                   int sector_size)
{
    assert(0 <= lba && lba < (int64_t)(s->nb_sectors >> 2));
    if (s->cue) {
        s->cd_last_end_lba = (int64_t)lba + (int64_t)nb_sectors;
    }

    s->lba = lba;
    s->packet_transfer_size = nb_sectors * sector_size;
    s->elementary_transfer_size = 0;
    s->io_buffer_index = 0;
    s->cd_sector_size = sector_size;

    ide_atapi_cmd_reply_end(s);
}

static void ide_atapi_cmd_check_status(IDEState *s)
{
    trace_ide_atapi_cmd_check_status(s);
    s->error = MC_ERR | (UNIT_ATTENTION << 4);
    s->status = ERR_STAT;
    s->nsector = 0;
    ide_bus_set_irq(s->bus);
}
/* ATAPI DMA support */

static void ide_atapi_cmd_read_dma_cb(void *opaque, int ret)
{
    IDEState *s = opaque;
    int data_offset, n;

    if (ret < 0) {
        if (ide_handle_rw_error(s, -ret, ide_dma_cmd_to_retry(s->dma_cmd))) {
            if (s->bus->error_status) {
                s->bus->dma->aiocb = NULL;
                return;
            }
            goto eot;
        }
    }

    if (s->cue && s->lba != IDE_ATAPI_NO_LBA) {
        if (s->cd_seek_delay_ns > 0 && s->cd_seek_timer) {
            int64_t delay_ns = s->cd_seek_delay_ns;
            s->cd_seek_delay_ns = 0;
            s->cd_seek_pending = true;
            timer_mod(s->cd_seek_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + delay_ns);
            return;
        }
        int max_sec = (IDE_DMA_BUF_SECTORS * 512) / s->cd_sector_size;
        bool validate_ecc = ide_atapi_validate_ecc(s);
        while (s->packet_transfer_size > 0) {
            int rem = s->packet_transfer_size / s->cd_sector_size;
            int i;
            n = MIN(rem, max_sec);
            if (n <= 0) {
                break;
            }
            for (i = 0; i < n; i++) {
                uint8_t *dst = s->io_buffer + i * s->cd_sector_size;
                if (s->cd_read_flags != 0 || s->cd_read_subch != 0) {
                    ret = cdrom_cue_read_cd_sector(s->cue, s->lba + i,
                                                   s->cd_read_flags,
                                                   s->cd_read_subch, dst, NULL,
                                                   validate_ecc);
                } else if (s->cd_sector_size == 2352) {
                    ret = cdrom_cue_read_raw_sector(s->cue, s->lba + i, dst,
                                                    validate_ecc);
                } else {
                    ret = cdrom_cue_read_data_sector(s->cue, s->lba + i, dst,
                                                     validate_ecc);
                }
                if (ret < 0) {
                    s->lba += i;
                    block_acct_failed(blk_get_stats(s->blk), &s->acct);
                    ide_set_inactive(s, false);
                    ide_atapi_io_error(s, ret);
                    return;
                }
            }
            s->io_buffer_index = 0;
            s->io_buffer_size = n * s->cd_sector_size;
            s->lba += n;
            s->packet_transfer_size -= s->io_buffer_size;
            if (s->bus->dma->ops->rw_buf(s->bus->dma, 1) == 0) {
                goto eot;
            }
        }
        s->error = 0;
        if (s->sense_key != UNIT_ATTENTION) {
            ide_atapi_clear_sense(s);
        }
        s->status = READY_STAT | SEEK_STAT;
        s->nsector = (s->nsector & ~7) | ATAPI_INT_REASON_IO | ATAPI_INT_REASON_CD;
        block_acct_done(blk_get_stats(s->blk), &s->acct);
        ide_set_inactive(s, false);
        ide_bus_set_irq(s->bus);
        return;
    }

    if (s->io_buffer_size > 0) {
        /*
         * For a cdrom read sector command (s->lba != IDE_ATAPI_NO_LBA),
         * adjust the lba for the next s->io_buffer_size chunk
         * and dma the current chunk.
         * For a command != read (s->lba == IDE_ATAPI_NO_LBA), just transfer
         * the reply data.
         */
        if (s->lba != IDE_ATAPI_NO_LBA) {
            if (s->cd_sector_size == 2352) {
                n = 1;
                cd_data_to_raw(s->io_buffer, s->lba);
            } else {
                n = s->io_buffer_size >> 11;
            }
            s->lba += n;
        }
        s->packet_transfer_size -= s->io_buffer_size;
        if (s->bus->dma->ops->rw_buf(s->bus->dma, 1) == 0)
            goto eot;
    }

    if (s->packet_transfer_size <= 0) {
        s->error = 0;
        if (s->sense_key != UNIT_ATTENTION) {
            ide_atapi_clear_sense(s);
        }
        s->status = READY_STAT | SEEK_STAT;
        s->nsector = (s->nsector & ~7) | ATAPI_INT_REASON_IO | ATAPI_INT_REASON_CD;
        block_acct_done(blk_get_stats(s->blk), &s->acct);
        ide_set_inactive(s, false);
        ide_bus_set_irq(s->bus);
        return;
    }

    s->io_buffer_index = 0;
    if (s->cd_sector_size == 2352) {
        n = 1;
        s->io_buffer_size = s->cd_sector_size;
        data_offset = 16;
    } else {
        n = s->packet_transfer_size >> 11;
        if (n > (IDE_DMA_BUF_SECTORS / 4))
            n = (IDE_DMA_BUF_SECTORS / 4);
        s->io_buffer_size = n * 2048;
        data_offset = 0;
    }
    trace_ide_atapi_cmd_read_dma_cb_aio(s, s->lba, n);
    qemu_iovec_init_buf(&s->bus->dma->qiov, s->io_buffer + data_offset,
                        n * ATAPI_SECTOR_SIZE);

    s->bus->dma->aiocb = ide_buffered_readv(s, (int64_t)s->lba << 2,
                                            &s->bus->dma->qiov, n * 4,
                                            ide_atapi_cmd_read_dma_cb, s);
    return;

eot:
    if (ret < 0) {
        block_acct_failed(blk_get_stats(s->blk), &s->acct);
    } else {
        block_acct_done(blk_get_stats(s->blk), &s->acct);
    }
    ide_set_inactive(s, false);
}

/* start a CD-ROM read command with DMA */
/* XXX: test if DMA is available */
static void ide_atapi_cmd_read_dma(IDEState *s, int lba, int nb_sectors,
                                   int sector_size)
{
    assert(0 <= lba && lba < (int64_t)(s->nb_sectors >> 2));

    ide_atapi_cancel_seek_timer(s, false);
    s->cd_seek_delay_ns = ide_atapi_cue_seek_delay_ns(s, lba, nb_sectors);
    s->lba = lba;
    s->packet_transfer_size = nb_sectors * sector_size;
    s->io_buffer_size = 0;
    s->cd_sector_size = sector_size;

    block_acct_start(blk_get_stats(s->blk), &s->acct, s->packet_transfer_size,
                     BLOCK_ACCT_READ);

    /* XXX: check if BUSY_STAT should be set */
    s->status = READY_STAT | SEEK_STAT | DRQ_STAT | BUSY_STAT;
    ide_start_dma(s, ide_atapi_cmd_read_dma_cb);
}

static void ide_atapi_cmd_read(IDEState *s, int lba, int nb_sectors,
                               int sector_size)
{
    trace_ide_atapi_cmd_read(s, s->atapi_dma ? "dma" : "pio",
                             lba, nb_sectors);
    if (s->atapi_dma) {
        ide_atapi_cmd_read_dma(s, lba, nb_sectors, sector_size);
    } else {
        ide_atapi_cmd_read_pio(s, lba, nb_sectors, sector_size);
    }
}

void ide_atapi_dma_restart(IDEState *s)
{
    /*
     * At this point we can just re-evaluate the packet command and start over.
     * The presence of ->dma_cb callback in the pre_save ensures that the packet
     * command has been completely sent and we can safely restart command.
     */
    s->unit = s->bus->retry_unit;
    s->bus->dma->ops->restart_dma(s->bus->dma);
    ide_atapi_cmd(s);
}

static int ide_dvd_read_structure(IDEState *s, int format,
                                  const uint8_t *packet, uint8_t *buf)
{
    switch (format) {
        case 0x0: /* Physical format information */
            {
                int layer = packet[6];
                uint64_t total_sectors;

                if (layer != 0)
                    return -ASC_INV_FIELD_IN_CMD_PACKET;

                total_sectors = s->nb_sectors >> 2;
                if (total_sectors == 0) {
                    return -ASC_MEDIUM_NOT_PRESENT;
                }

                buf[4] = 1;   /* DVD-ROM, part version 1 */
                buf[5] = 0xf; /* 120mm disc, minimum rate unspecified */
                buf[6] = 1;   /* one layer, read-only (per MMC-2 spec) */
                buf[7] = 0;   /* default densities */

                /* FIXME: 0x30000 per spec? */
                stl_be_p(buf + 8, 0); /* start sector */
                stl_be_p(buf + 12, total_sectors - 1); /* end sector */
                stl_be_p(buf + 16, total_sectors - 1); /* l0 end sector */

                /* Size of buffer, not including 2 byte size field */
                stw_be_p(buf, 2048 + 2);

                /* 2k data + 4 byte header */
                return (2048 + 4);
            }

        case 0x01: /* DVD copyright information */
            buf[4] = 0; /* no copyright data */
            buf[5] = 0; /* no region restrictions */

            /* Size of buffer, not including 2 byte size field */
            stw_be_p(buf, 4 + 2);

            /* 4 byte header + 4 byte data */
            return (4 + 4);

        case 0x03: /* BCA information - invalid field for no BCA info */
            return -ASC_INV_FIELD_IN_CMD_PACKET;

        case 0x04: /* DVD disc manufacturing information */
            /* Size of buffer, not including 2 byte size field */
            stw_be_p(buf, 2048 + 2);

            /* 2k data + 4 byte header */
            return (2048 + 4);

        case 0xff:
            /*
             * This lists all the command capabilities above.  Add new ones
             * in order and update the length and buffer return values.
             */

            buf[4] = 0x00; /* Physical format */
            buf[5] = 0x40; /* Not writable, is readable */
            stw_be_p(buf + 6, 2048 + 4);

            buf[8] = 0x01; /* Copyright info */
            buf[9] = 0x40; /* Not writable, is readable */
            stw_be_p(buf + 10, 4 + 4);

            buf[12] = 0x03; /* BCA info */
            buf[13] = 0x40; /* Not writable, is readable */
            stw_be_p(buf + 14, 188 + 4);

            buf[16] = 0x04; /* Manufacturing info */
            buf[17] = 0x40; /* Not writable, is readable */
            stw_be_p(buf + 18, 2048 + 4);

            /* Size of buffer, not including 2 byte size field */
            stw_be_p(buf, 16 + 2);

            /* data written + 4 byte header */
            return (16 + 4);

        default: /* TODO: formats beyond DVD-ROM requires */
            return -ASC_INV_FIELD_IN_CMD_PACKET;
    }
}

static unsigned int event_status_media(IDEState *s,
                                       uint8_t *buf)
{
    uint8_t event_code, media_status;

    media_status = 0;
    if (s->tray_open) {
        media_status = MS_TRAY_OPEN;
    } else if (blk_is_inserted(s->blk)) {
        media_status = MS_MEDIA_PRESENT;
    }

    /* Event notification descriptor */
    event_code = MEC_NO_CHANGE;
    if (media_status != MS_TRAY_OPEN) {
        if (s->events.new_media) {
            event_code = MEC_NEW_MEDIA;
            s->events.new_media = false;
        } else if (s->events.eject_request) {
            event_code = MEC_EJECT_REQUESTED;
            s->events.eject_request = false;
        }
    }

    buf[4] = event_code;
    buf[5] = media_status;

    /* These fields are reserved, just clear them. */
    buf[6] = 0;
    buf[7] = 0;

    return 8; /* We wrote to 4 extra bytes from the header */
}

/*
 * Before transferring data or otherwise signalling acceptance of a command
 * marked CONDDATA, we must check the validity of the byte_count_limit.
 */
static bool validate_bcl(IDEState *s)
{
    /* TODO: Check IDENTIFY data word 125 for defacult BCL (currently 0) */
    if (s->atapi_dma || atapi_byte_count_limit(s)) {
        return true;
    }

    /* TODO: Move abort back into core.c and introduce proper error flow between
     *       ATAPI layer and IDE core layer */
    ide_abort_command(s);
    return false;
}

static void cmd_get_event_status_notification(IDEState *s,
                                              uint8_t *buf)
{
    const uint8_t *packet = buf;

    struct {
        uint8_t opcode;
        uint8_t polled;        /* lsb bit is polled; others are reserved */
        uint8_t reserved2[2];
        uint8_t class;
        uint8_t reserved3[2];
        uint16_t len;
        uint8_t control;
    } QEMU_PACKED *gesn_cdb;

    struct {
        uint16_t len;
        uint8_t notification_class;
        uint8_t supported_events;
    } QEMU_PACKED *gesn_event_header;
    unsigned int max_len, used_len;

    gesn_cdb = (void *)packet;
    gesn_event_header = (void *)buf;

    max_len = be16_to_cpu(gesn_cdb->len);

    /* It is fine by the MMC spec to not support async mode operations */
    if (!(gesn_cdb->polled & 0x01)) { /* asynchronous mode */
        /* Only polling is supported, asynchronous mode is not. */
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_INV_FIELD_IN_CMD_PACKET);
        return;
    }

    /* polling mode operation */

    /*
     * These are the supported events.
     *
     * We currently only support requests of the 'media' type.
     * Notification class requests and supported event classes are bitmasks,
     * but they are build from the same values as the "notification class"
     * field.
     */
    gesn_event_header->supported_events = 1 << GESN_MEDIA;

    /*
     * We use |= below to set the class field; other bits in this byte
     * are reserved now but this is useful to do if we have to use the
     * reserved fields later.
     */
    gesn_event_header->notification_class = 0;

    /*
     * Responses to requests are to be based on request priority.  The
     * notification_class_request_type enum above specifies the
     * priority: upper elements are higher prio than lower ones.
     */
    if (gesn_cdb->class & (1 << GESN_MEDIA)) {
        gesn_event_header->notification_class |= GESN_MEDIA;
        used_len = event_status_media(s, buf);
    } else {
        gesn_event_header->notification_class = 0x80; /* No event available */
        used_len = sizeof(*gesn_event_header);
    }
    gesn_event_header->len = cpu_to_be16(used_len
                                         - sizeof(*gesn_event_header));
    ide_atapi_cmd_reply(s, used_len, max_len);
}

static void cmd_request_sense(IDEState *s, uint8_t *buf)
{
    int max_len = buf[4];

    if (max_len == 0) {
        ide_atapi_clear_sense(s);
        ide_atapi_cmd_ok(s);
        return;
    }
    if (!validate_bcl(s)) {
        return;
    }

    memset(buf, 0, 18);
    buf[0] = s->sense_info_valid ? (0x70 | (1 << 7)) : 0x70;
    buf[2] = s->sense_key;
    if (s->sense_info_valid) {
        stl_be_p(buf + 3, s->sense_info);
    }
    buf[7] = 10;
    buf[12] = s->asc;
    buf[13] = s->ascq;

    ide_atapi_clear_sense(s);
    ide_atapi_cmd_reply(s, 18, max_len);
}

static void cmd_inquiry(IDEState *s, uint8_t *buf)
{
    uint8_t page_code = buf[2];
    int max_len = buf[4];

    unsigned idx = 0;
    unsigned size_idx;
    unsigned preamble_len;

    /* If the EVPD (Enable Vital Product Data) bit is set in byte 1,
     * we are being asked for a specific page of info indicated by byte 2. */
    if (buf[1] & 0x01) {
        preamble_len = 4;
        size_idx = 3;

        buf[idx++] = 0x05;      /* CD-ROM */
        buf[idx++] = page_code; /* Page Code */
        buf[idx++] = 0x00;      /* reserved */
        idx++;                  /* length (set later) */

        switch (page_code) {
        case 0x00:
            /* Supported Pages: List of supported VPD responses. */
            buf[idx++] = 0x00; /* 0x00: Supported Pages, and: */
            buf[idx++] = 0x83; /* 0x83: Device Identification. */
            break;

        case 0x83:
            /* Device Identification. Each entry is optional, but the entries
             * included here are modeled after libata's VPD responses.
             * If the response is given, at least one entry must be present. */

            /* Entry 1: Serial */
            if (idx + 24 > max_len) {
                /* Not enough room for even the first entry: */
                /* 4 byte header + 20 byte string */
                ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                    ASC_DATA_PHASE_ERROR);
                return;
            }
            buf[idx++] = 0x02; /* Ascii */
            buf[idx++] = 0x00; /* Vendor Specific */
            buf[idx++] = 0x00;
            buf[idx++] = 20;   /* Remaining length */
            padstr8(buf + idx, 20, s->drive_serial_str);
            idx += 20;

            /* Entry 2: Drive Model and Serial */
            if (idx + 72 > max_len) {
                /* 4 (header) + 8 (vendor) + 60 (model & serial) */
                goto out;
            }
            buf[idx++] = 0x02; /* Ascii */
            buf[idx++] = 0x01; /* T10 Vendor */
            buf[idx++] = 0x00;
            buf[idx++] = 68;
            padstr8(buf + idx, 8, "ATA"); /* Generic T10 vendor */
            idx += 8;
            padstr8(buf + idx, 40, s->drive_model_str);
            idx += 40;
            padstr8(buf + idx, 20, s->drive_serial_str);
            idx += 20;

            /* Entry 3: WWN */
            if (s->wwn && (idx + 12 <= max_len)) {
                /* 4 byte header + 8 byte wwn */
                buf[idx++] = 0x01; /* Binary */
                buf[idx++] = 0x03; /* NAA */
                buf[idx++] = 0x00;
                buf[idx++] = 0x08;
                stq_be_p(&buf[idx], s->wwn);
                idx += 8;
            }
            break;

        default:
            /* SPC-3, revision 23 sec. 6.4 */
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_INV_FIELD_IN_CMD_PACKET);
            return;
        }
    } else {
        preamble_len = 5;
        size_idx = 4;

        buf[0] = 0x05; /* CD-ROM */
        buf[1] = 0x80; /* removable */
        buf[2] = 0x00; /* ISO */
        buf[3] = 0x21; /* ATAPI-2 (XXX: put ATAPI-4 ?) */
        /* buf[size_idx] set below. */
        buf[5] = 0;    /* reserved */
        buf[6] = 0;    /* reserved */
        buf[7] = 0;    /* reserved */
        padstr8(buf + 8, 8, "QEMU");
        padstr8(buf + 16, 16, "QEMU DVD-ROM");
        padstr8(buf + 32, 4, s->version);
        idx = 36;
    }

 out:
    buf[size_idx] = idx - preamble_len;
    ide_atapi_cmd_reply(s, idx, max_len);
}

static bool gc_want_feature(uint16_t feat, bool current, uint8_t rt,
                            uint16_t start_feature)
{
    if (rt == 2) {
        return feat == start_feature;
    }
    if (feat < start_feature) {
        return false;
    }
    if (rt == 1 && !current) {
        return false;
    }
    return true;
}

static void cmd_get_configuration(IDEState *s, uint8_t *buf)
{
    uint8_t rt = buf[1] & 0x03;
    uint16_t start_feature = lduw_be_p(buf + 2);
    int max_len = lduw_be_p(buf + 7);
    uint16_t current_profile = MMC_PROFILE_NONE;
    bool has_media = media_present(s);
    bool is_cd = media_is_cd(s);
    bool is_dvd = media_is_dvd(s);
    uint8_t out[128];
    uint32_t pos = 8;

    if (rt == 3) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
        return;
    }
    if (max_len == 0) {
        ide_atapi_cmd_ok(s);
        return;
    }
    if (!validate_bcl(s)) {
        return;
    }

    if (is_dvd) {
        current_profile = MMC_PROFILE_DVD_ROM;
    } else if (is_cd) {
        current_profile = MMC_PROFILE_CD_ROM;
    }

    memset(out, 0, sizeof(out));
    stw_be_p(out + 6, current_profile);

    /* 0x0000: Profile List */
    if (gc_want_feature(0x0000, true, rt, start_feature)) {
        stw_be_p(out + pos, 0x0000);
        out[pos + 2] = 0x02 | 0x01; /* persistent and current */
        out[pos + 3] = 8;
        stw_be_p(out + pos + 4, MMC_PROFILE_DVD_ROM);
        out[pos + 6] = is_dvd ? 0x01 : 0x00;
        stw_be_p(out + pos + 8, MMC_PROFILE_CD_ROM);
        out[pos + 10] = is_cd ? 0x01 : 0x00;
        pos += 12;
    }

    /* 0x0001: Core (Physical Interface = ATAPI) */
    if (gc_want_feature(0x0001, true, rt, start_feature)) {
        stw_be_p(out + pos, 0x0001);
        out[pos + 2] = (1 << 2) | 0x02 | 0x01;
        out[pos + 3] = 8;
        stl_be_p(out + pos + 4, 0x00000002); /* ATAPI */
        out[pos + 8] = 0x01; /* DBE */
        pos += 12;
    }

    /* 0x0002: Morphing */
    if (gc_want_feature(0x0002, true, rt, start_feature)) {
        stw_be_p(out + pos, 0x0002);
        out[pos + 2] = (1 << 2) | 0x02 | 0x01;
        out[pos + 3] = 4;
        out[pos + 4] = 0x02; /* OCEvent */
        pos += 8;
    }

    /* 0x0003: Removable Medium */
    if (gc_want_feature(0x0003, true, rt, start_feature)) {
        stw_be_p(out + pos, 0x0003);
        out[pos + 2] = 0x02 | 0x01;
        out[pos + 3] = 4;
        out[pos + 4] = (1 << 5) | (1 << 3) | (1 << 0); /* Tray, Eject, Lock */
        pos += 8;
    }

    /* 0x0010: Random Readable */
    if (gc_want_feature(0x0010, has_media, rt, start_feature)) {
        stw_be_p(out + pos, 0x0010);
        out[pos + 2] = has_media ? 0x01 : 0x00;
        out[pos + 3] = 8;
        stl_be_p(out + pos + 4, 2048);
        stw_be_p(out + pos + 8, is_dvd ? 0x0010 : 0x0001);
        out[pos + 10] = 0x01; /* PP = 1 (Error Recovery Page present) */
        pos += 12;
    }

    /* 0x001D: Multi-Read */
    if (gc_want_feature(0x001d, is_cd, rt, start_feature)) {
        stw_be_p(out + pos, 0x001d);
        out[pos + 2] = is_cd ? 0x01 : 0x00;
        out[pos + 3] = 0;
        pos += 4;
    }

    /* 0x001E: CD Read */
    if (gc_want_feature(0x001e, is_cd, rt, start_feature)) {
        stw_be_p(out + pos, 0x001e);
        out[pos + 2] = (2 << 2) | (is_cd ? 0x01 : 0x00);
        out[pos + 3] = 4;
        out[pos + 4] = 0x02; /* C2 Flags supported */
        pos += 8;
    }

    /* 0x001F: DVD Read */
    if (gc_want_feature(0x001f, is_dvd, rt, start_feature)) {
        stw_be_p(out + pos, 0x001f);
        out[pos + 2] = is_dvd ? 0x01 : 0x00;
        out[pos + 3] = 0;
        pos += 4;
    }

    /* 0x0100: Power Management */
    if (gc_want_feature(0x0100, true, rt, start_feature)) {
        stw_be_p(out + pos, 0x0100);
        out[pos + 2] = 0x02 | 0x01;
        out[pos + 3] = 0;
        pos += 4;
    }

    stl_be_p(out, pos - 4);
    memcpy(buf, out, pos);
    ide_atapi_cmd_reply(s, (int)pos, max_len);
}

static uint8_t ide_atapi_medium_type(IDEState *s)
{
    if (s->tray_open) {
        return 0x71; /* Door open */
    }
    if (!media_present(s)) {
        return 0x70; /* Door closed, no disc present */
    }
    if (media_is_dvd(s)) {
        return 0x41; /* DVD-ROM */
    }
    if (s->cue && s->cue->nb_tracks > 0) {
        bool has_data = false;
        bool has_audio = false;
        int i;

        for (i = 0; i < s->cue->nb_tracks; i++) {
            if (cdrom_cue_track_is_audio(s->cue->tracks[i].mode)) {
                has_audio = true;
            } else {
                has_data = true;
            }
        }
        if (has_data && has_audio) {
            return 0x03; /* 120mm mixed data/audio CD */
        }
        if (has_audio) {
            return 0x02; /* 120mm audio CD */
        }
    }
    return 0x01; /* 120mm data CD */
}

static int ide_atapi_append_mode_page(IDEState *s, uint8_t *dst,
                                      uint8_t page, int action)
{
    static const uint8_t rw_default[6] = { 0x00, 0x05, 0x00, 0x00, 0x00, 0x00 };
    static const uint8_t rw_changeable[6] = { 0xff, 0xff, 0x00, 0x00, 0x00, 0x00 };
    static const uint8_t cdrom_default[6] = { 0x00, 0x01, 0x00, 0x3c, 0x00, 0x4b };
    static const uint8_t cdrom_changeable[6] = { 0x00, 0x0f, 0xff, 0xff, 0xff, 0xff };
    static const uint8_t audio_default[14] = {
        0x04, 0x00, 0x00, 0x00, 0x00, 0x4b, 0x01, 0xff,
        0x02, 0xff, 0x00, 0x00, 0x00, 0x00
    };
    static const uint8_t audio_changeable[14] = {
        0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0xff,
        0x0f, 0xff, 0x00, 0x00, 0x00, 0x00
    };

    switch (page) {
    case MODE_PAGE_R_W_ERROR:
        dst[0] = MODE_PAGE_R_W_ERROR;
        dst[1] = 6;
        if (action == 1) {
            memcpy(dst + 2, rw_changeable, 6);
        } else if (action == 2) {
            memcpy(dst + 2, rw_default, 6);
        } else {
            memcpy(dst + 2, s->cd_rw_error_page, 6);
        }
        return 8;

    case MODE_PAGE_CDROM:
        dst[0] = MODE_PAGE_CDROM;
        dst[1] = 6;
        if (action == 1) {
            memcpy(dst + 2, cdrom_changeable, 6);
        } else if (action == 2) {
            memcpy(dst + 2, cdrom_default, 6);
        } else {
            memcpy(dst + 2, s->cd_cdrom_page, 6);
        }
        return 8;

    case MODE_PAGE_AUDIO_CTL:
        dst[0] = MODE_PAGE_AUDIO_CTL;
        dst[1] = 14;
        if (action == 1) {
            memcpy(dst + 2, audio_changeable, 14);
        } else if (action == 2) {
            memcpy(dst + 2, audio_default, 14);
        } else {
            memcpy(dst + 2, s->cd_audio_page, 14);
        }
        return 16;

    case MODE_PAGE_CAPABILITIES:
        dst[0] = MODE_PAGE_CAPABILITIES;
        dst[1] = 24; /* MMC-2/3 capabilities page (26 bytes total) */
        memset(dst + 2, 0, 24);
        if (action != 1) {
            dst[2] = 0x3f; /* read CDR/CDRW/Method2/DVDROM/DVDR/DVDRAM */
            dst[3] = 0x00; /* read-only drive */
            /* Audio Play (0x01), DigPort1 (0x04), Mode 2 Form 1/2, Multi Session */
            dst[4] = 0x75;
            /* CD-DA (0x03), R-W (0x0c), C2 Pointers (0x10), UPC/ISRC (0x60) */
            dst[5] = (3 << 5) | 0x1f;
            dst[6] = (1 << 0) | (1 << 3) | (1 << 5);
            if (s->tray_locked) {
                dst[6] |= 1 << 1;
            }
            dst[7] = 0x00;            /* No volume & mute control, no changer */
            stw_be_p(dst + 8, 5632);  /* 32x max read speed (5632 KB/s) */
            stw_be_p(dst + 10, 256);  /* 256 volume levels */
            stw_be_p(dst + 12, 512);  /* 512k buffer */
            stw_be_p(dst + 14, 5632); /* 32x current read speed */
            stw_be_p(dst + 22, 1);    /* Copy Management Revision 1 */
        }
        return 26;

    default:
        return -1;
    }
}

static void cmd_mode_sense(IDEState *s, uint8_t *buf)
{
    bool is_6 = (buf[0] == GPCMD_MODE_SENSE_6);
    int max_len = is_6 ? buf[4] : lduw_be_p(buf + 7);
    int action = buf[2] >> 6;
    int code = buf[2] & 0x3f;
    uint8_t out[128];
    int hdr_len = is_6 ? 4 : 8;
    int pos = hdr_len;
    int added;

    if (action == 3) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_SAVING_PARAMETERS_NOT_SUPPORTED);
        return;
    }

    if (max_len == 0) {
        ide_atapi_cmd_ok(s);
        return;
    }
    if (!validate_bcl(s)) {
        return;
    }

    memset(out, 0, sizeof(out));
    if (code == 0x00) {
        if (action != 0) {
            goto error_cmd;
        }
    } else if (code == MODE_PAGE_ALLS) {
        static const uint8_t pages[] = {
            MODE_PAGE_R_W_ERROR,
            MODE_PAGE_CDROM,
            MODE_PAGE_AUDIO_CTL,
            MODE_PAGE_CAPABILITIES,
        };
        size_t i;

        for (i = 0; i < ARRAY_SIZE(pages); i++) {
            added = ide_atapi_append_mode_page(s, out + pos, pages[i], action);
            if (added > 0) {
                pos += added;
            }
        }
    } else {
        added = ide_atapi_append_mode_page(s, out + pos, (uint8_t)code, action);
        if (added < 0) {
            goto error_cmd;
        }
        pos += added;
    }

    if (is_6) {
        out[0] = (uint8_t)(pos - 1);
        out[1] = ide_atapi_medium_type(s);
    } else {
        stw_be_p(out, (uint16_t)(pos - 2));
        out[2] = ide_atapi_medium_type(s);
    }

    memcpy(buf, out, pos);
    ide_atapi_cmd_reply(s, pos, max_len);
    return;

error_cmd:
    ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
}

static void ide_atapi_mode_select_commit(IDEState *s)
{
    uint8_t *buf = s->io_buffer;
    uint32_t param_len = s->cd_mode_select_len;
    uint32_t hdr_len = (s->cd_mode_select_opcode == GPCMD_MODE_SELECT_6) ? 4 : 8;
    uint32_t bd_len;
    uint32_t pos;

    if (param_len < hdr_len) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_INV_FIELD_IN_PARAMETER_LIST);
        return;
    }

    bd_len = (hdr_len == 4) ? buf[3] : lduw_be_p(buf + 6);
    pos = hdr_len + bd_len;
    if (pos > param_len) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_INV_FIELD_IN_PARAMETER_LIST);
        return;
    }

    while (pos < param_len) {
        uint8_t page;
        uint8_t page_len;

        if (pos + 2 > param_len) {
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_INV_FIELD_IN_PARAMETER_LIST);
            return;
        }
        page = buf[pos] & 0x3f;
        page_len = buf[pos + 1];
        pos += 2;
        if (pos + page_len > param_len) {
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_INV_FIELD_IN_PARAMETER_LIST);
            return;
        }

        switch (page) {
        case MODE_PAGE_R_W_ERROR:
            if (page_len != 6 && page_len != 10) {
                ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                    ASC_INV_FIELD_IN_PARAMETER_LIST);
                return;
            }
            memcpy(s->cd_rw_error_page, buf + pos, 6);
            break;
        case MODE_PAGE_CDROM:
            if (page_len != 6) {
                ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                    ASC_INV_FIELD_IN_PARAMETER_LIST);
                return;
            }
            memcpy(s->cd_cdrom_page, buf + pos, 6);
            break;
        case MODE_PAGE_AUDIO_CTL:
            if (page_len != 14) {
                ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                    ASC_INV_FIELD_IN_PARAMETER_LIST);
                return;
            }
            memcpy(s->cd_audio_page, buf + pos, 14);
            break;
        case MODE_PAGE_CAPABILITIES:
            /* Read-only capabilities page; accept if echoed back */
            if (page_len < 18) {
                ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                    ASC_INV_FIELD_IN_PARAMETER_LIST);
                return;
            }
            break;
        default:
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_INV_FIELD_IN_PARAMETER_LIST);
            return;
        }
        pos += page_len;
    }

    ide_atapi_cmd_ok(s);
}

void ide_atapi_mode_select_end(IDEState *s)
{
    while (s->packet_transfer_size > 0) {
        int bcl = atapi_byte_count_limit(s);
        int size = s->packet_transfer_size;
        int xfer_size;

        if (size > bcl) {
            if (bcl & 1) {
                bcl--;
            }
            if (bcl <= 0) {
                ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_DATA_PHASE_ERROR);
                return;
            }
            size = bcl;
        }
        s->nsector = (s->nsector & ~7); /* IO=0 (host->dev), CD=0 (data) */
        s->lcyl = size & 0xff;
        s->hcyl = (size >> 8) & 0xff;
        s->status = READY_STAT | SEEK_STAT;
        ide_bus_set_irq(s->bus);

        xfer_size = (size + 1) & ~1;
        s->packet_transfer_size -= size;
        s->io_buffer_index += size;
        assert(s->io_buffer_index - size + xfer_size <= s->io_buffer_total_len);

        if (!ide_transfer_start_norecurse(s,
                                          s->io_buffer + s->io_buffer_index - size,
                                          xfer_size,
                                          ide_atapi_mode_select_end)) {
            return;
        }
    }

    ide_atapi_mode_select_commit(s);
}

static void ide_atapi_mode_select_dma_cb(void *opaque, int ret)
{
    IDEState *s = opaque;

    if (ret < 0) {
        ide_set_inactive(s, false);
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_DATA_PHASE_ERROR);
        return;
    }

    if (s->io_buffer_size > 0) {
        if (s->bus->dma->ops->rw_buf(s->bus->dma, 0) == 0) {
            ide_set_inactive(s, false);
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_DATA_PHASE_ERROR);
            return;
        }
    }

    ide_set_inactive(s, false);
    ide_atapi_mode_select_commit(s);
}

static void cmd_mode_select(IDEState *s, uint8_t *buf)
{
    uint8_t opcode = buf[0];
    uint32_t param_len = (opcode == GPCMD_MODE_SELECT_6) ?
                         buf[4] : lduw_be_p(buf + 7);

    if (param_len == 0) {
        ide_atapi_cmd_ok(s);
        return;
    }
    if (param_len > 4096 || (int)param_len + 1 > s->io_buffer_total_len) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
        return;
    }
    if (!validate_bcl(s)) {
        return;
    }

    s->cd_mode_select_opcode = opcode;
    s->cd_mode_select_len = param_len;
    s->lba = IDE_ATAPI_NO_LBA;
    s->io_buffer_index = 0;
    s->io_buffer_size = (int32_t)param_len;
    s->packet_transfer_size = (int)param_len;

    if (s->atapi_dma) {
        s->status = READY_STAT | SEEK_STAT | DRQ_STAT;
        ide_start_dma(s, ide_atapi_mode_select_dma_cb);
    } else {
        s->status = READY_STAT | SEEK_STAT;
        ide_atapi_mode_select_end(s);
    }
}

static void cmd_test_unit_ready(IDEState *s, uint8_t *buf)
{
    /* Not Ready Conditions are already handled in ide_atapi_cmd(), so if we
     * come here, we know that it's ready. */
    ide_atapi_cmd_ok(s);
}

static void cmd_prevent_allow_medium_removal(IDEState *s, uint8_t* buf)
{
    s->tray_locked = buf[4] & 1;
    blk_lock_medium(s->blk, buf[4] & 1);
    ide_atapi_cmd_ok(s);
}

static void cmd_read(IDEState *s, uint8_t* buf)
{
    uint32_t nb_sectors;
    int32_t lba;
    int64_t start, end;

    /* Total logical sectors of ATAPI_SECTOR_SIZE(=2048) bytes */
    uint64_t total_sectors = s->nb_sectors >> 2;

    if (buf[0] == GPCMD_READ_6) {
        nb_sectors = buf[4] ? buf[4] : 256;
        lba = (int32_t)((((uint32_t)buf[1] & 0x1f) << 16) |
                        ((uint32_t)buf[2] << 8) | buf[3]);
    } else {
        if (buf[0] == GPCMD_READ_10) {
            nb_sectors = lduw_be_p(buf + 7);
        } else {
            nb_sectors = ldl_be_p(buf + 6);
        }
        if (nb_sectors == 0) {
            ide_atapi_cmd_ok(s);
            return;
        }
        lba = (int32_t)ldl_be_p(buf + 2);
    }
    start = (int64_t)lba;
    end = start + (int64_t)nb_sectors;
    if (start < 0 || start >= (int64_t)total_sectors ||
        end > (int64_t)total_sectors) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_LOGICAL_BLOCK_OOR);
        return;
    }

    if (s->cue && cdrom_cue_range_has_audio(s->cue, lba, nb_sectors)) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_ILLEGAL_MODE_FOR_THIS_TRACK);
        return;
    }

    s->cd_read_flags = 0;
    s->cd_read_subch = 0;
    s->cd_cur_lba = lba;
    ide_atapi_cmd_read(s, lba, nb_sectors, 2048);
}

static void cmd_read_cd_common(IDEState *s, int32_t lba, uint32_t nb_sectors,
                               uint8_t expected_type, uint8_t read_flags,
                               uint8_t subchannel)
{
    /* Total logical sectors of ATAPI_SECTOR_SIZE(=2048) bytes */
    uint64_t total_sectors = s->nb_sectors >> 2;
    int64_t start = (int64_t)lba;
    int64_t end = start + (int64_t)nb_sectors;
    uint8_t transfer_request = read_flags & 0xf8;

    if (nb_sectors == 0) {
        ide_atapi_cmd_ok(s);
        return;
    }

    if (start < 0 || start >= (int64_t)total_sectors ||
        end > (int64_t)total_sectors) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_LOGICAL_BLOCK_OOR);
        return;
    }

    if (expected_type > 5) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
        return;
    }

    if (s->cue) {
        int sec_len;

        if ((read_flags & 0xfe) == 0 && subchannel == 0) {
            ide_atapi_cmd_ok(s);
            return;
        }
        if (!cdrom_cue_range_matches_expected(s->cue, lba, nb_sectors,
                                              expected_type)) {
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_ILLEGAL_MODE_FOR_THIS_TRACK);
            return;
        }
        sec_len = cdrom_cue_calc_read_cd_len(s->cue, lba, nb_sectors,
                                             read_flags, subchannel);
        if (sec_len == CDROM_CUE_ERR_ILLEGAL_MODE) {
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_ILLEGAL_MODE_FOR_THIS_TRACK);
            return;
        }
        if (sec_len <= 0 || sec_len > CDROM_CUE_MAX_SECTOR_SIZE) {
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_INV_FIELD_IN_CMD_PACKET);
            return;
        }
        if (!validate_bcl(s)) {
            return;
        }
        s->cd_read_flags = read_flags;
        s->cd_read_subch = subchannel;
        s->cd_cur_lba = lba;
        ide_atapi_cmd_read(s, lba, nb_sectors, sec_len);
        return;
    }

    if (subchannel != 0 || (read_flags & 0x06) != 0) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
        return;
    }

    if (transfer_request == 0x00) {
        /* nothing */
        ide_atapi_cmd_ok(s);
        return;
    }

    if (expected_type == 1) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_ILLEGAL_MODE_FOR_THIS_TRACK);
        return;
    }

    /* Check validity of BCL before transferring data */
    if (!validate_bcl(s)) {
        return;
    }

    s->cd_read_flags = 0;
    s->cd_read_subch = 0;
    s->cd_cur_lba = lba;
    switch (transfer_request) {
    case 0x10:
        /* normal read */
        ide_atapi_cmd_read(s, lba, nb_sectors, 2048);
        break;
    case 0xf8:
        /* read all data */
        ide_atapi_cmd_read(s, lba, nb_sectors, 2352);
        break;
    default:
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_INV_FIELD_IN_CMD_PACKET);
        break;
    }
}

static void cmd_read_cd(IDEState *s, uint8_t* buf)
{
    uint32_t nb_sectors = (buf[6] << 16) | (buf[7] << 8) | buf[8];
    int32_t lba = (int32_t)ldl_be_p(buf + 2);
    uint8_t expected_type = (buf[1] >> 2) & 0x07;
    uint8_t read_flags = buf[9] & 0xfe;
    uint8_t subchannel = buf[10] & 0x07;

    cmd_read_cd_common(s, lba, nb_sectors, expected_type,
                       read_flags, subchannel);
}

static void cmd_read_cd_msf(IDEState *s, uint8_t *buf)
{
    int32_t start_lba, end_lba;
    uint8_t expected_type = (buf[1] >> 2) & 0x07;
    uint8_t read_flags = buf[9] & 0xfe;
    uint8_t subchannel = buf[10] & 0x07;

    if (!msf_to_lba(buf[3], buf[4], buf[5], &start_lba) ||
        !msf_to_lba(buf[6], buf[7], buf[8], &end_lba)) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
        return;
    }
    if (end_lba < start_lba) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_LOGICAL_BLOCK_OOR);
        return;
    }
    cmd_read_cd_common(s, start_lba, (uint32_t)(end_lba - start_lba),
                       expected_type, read_flags, subchannel);
}

static void cmd_seek(IDEState *s, uint8_t* buf)
{
    int32_t lba = (int32_t)ldl_be_p(buf + 2);
    uint64_t total_sectors = s->nb_sectors >> 2;

    if (lba < 0 || (uint64_t)lba >= total_sectors) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_LOGICAL_BLOCK_OOR);
        return;
    }

    s->cd_cur_lba = lba;
    s->cd_last_end_lba = (int64_t)lba;
    ide_atapi_cmd_ok(s);
}

static void cmd_start_stop_unit(IDEState *s, uint8_t* buf)
{
    int sense;
    bool start = buf[4] & 1;
    bool loej = buf[4] & 2;     /* load on start, eject on !start */
    int pwrcnd = buf[4] & 0xf0;

    if (pwrcnd) {
        /* eject/load only happens for power condition == 0 */
        ide_atapi_cmd_ok(s);
        return;
    }

    if (loej) {
        if (!start && !s->tray_open && s->tray_locked) {
            sense = blk_is_inserted(s->blk)
                ? NOT_READY : ILLEGAL_REQUEST;
            ide_atapi_cmd_error(s, sense, ASC_MEDIA_REMOVAL_PREVENTED);
            return;
        }

        if (s->tray_open != !start) {
            blk_eject(s->blk, !start);
            s->tray_open = !start;
        }
    }

    ide_atapi_cmd_ok(s);
}

static void cmd_mechanism_status(IDEState *s, uint8_t* buf)
{
    int max_len = lduw_be_p(buf + 8);

    stw_be_p(buf, 0);
    /* no current LBA */
    buf[2] = 0;
    buf[3] = 0;
    buf[4] = 0;
    buf[5] = 1;
    stw_be_p(buf + 6, 0);
    ide_atapi_cmd_reply(s, 8, max_len);
}

static void cmd_read_toc_pma_atip(IDEState *s, uint8_t* buf)
{
    int format, msf, start_track, len;
    int max_len;
    uint64_t total_sectors = s->nb_sectors >> 2;

    max_len = lduw_be_p(buf + 7);
    format = buf[2] & 0x0f;
    if (format == 0) {
        format = buf[9] >> 6;
    }
    msf = (buf[1] >> 1) & 1;
    start_track = buf[6];

    switch(format) {
    case 0:
        if (s->cue) {
            len = cdrom_cue_read_toc(s->cue, buf, msf, start_track);
        } else {
            len = cdrom_read_toc(total_sectors, buf, msf, start_track);
        }
        if (len < 0)
            goto error_cmd;
        ide_atapi_cmd_reply(s, len, max_len);
        break;
    case 1:
        /* multi session : only a single session defined */
        if (s->cue) {
            len = cdrom_cue_read_toc_session(s->cue, buf, msf);
            if (len < 0) {
                goto error_cmd;
            }
            ide_atapi_cmd_reply(s, len, max_len);
        } else {
            memset(buf, 0, 12);
            buf[1] = 0x0a;
            buf[2] = 0x01;
            buf[3] = 0x01;
            ide_atapi_cmd_reply(s, 12, max_len);
        }
        break;
    case 2:
        if (s->cue) {
            len = cdrom_cue_read_toc_raw(s->cue, buf, msf, start_track);
        } else {
            len = cdrom_read_toc_raw(total_sectors, buf, msf, start_track);
        }
        if (len < 0)
            goto error_cmd;
        ide_atapi_cmd_reply(s, len, max_len);
        break;
    default:
    error_cmd:
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_INV_FIELD_IN_CMD_PACKET);
    }
}

static void cmd_read_subchannel(IDEState *s, uint8_t *buf)
{
    int msf = (buf[1] >> 1) & 1;
    int subq = (buf[2] >> 6) & 1;
    int format = buf[3];
    uint8_t track_num = buf[6];
    int max_len = lduw_be_p(buf + 7);
    int len;

    len = cdrom_cue_read_subchannel(s->cue, buf, msf, subq, format,
                                    track_num, s->cd_cur_lba);
    if (len < 0) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
        return;
    }
    ide_atapi_cmd_reply(s, len, max_len);
}

static void cmd_read_header(IDEState *s, uint8_t *buf)
{
    int msf = (buf[1] >> 1) & 1;
    int32_t lba = (int32_t)ldl_be_p(buf + 2);
    int max_len = lduw_be_p(buf + 7);
    uint64_t total_sectors = s->nb_sectors >> 2;
    uint8_t data_mode = 0x01;

    if (lba < 0 || (uint64_t)lba >= total_sectors) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_LOGICAL_BLOCK_OOR);
        return;
    }
    if (s->cue) {
        const CdromCueTrack *tr = cdrom_cue_find_track(s->cue, lba);
        if (tr) {
            data_mode = cdrom_cue_track_data_mode(tr->mode);
        }
    }

    memset(buf, 0, 8);
    buf[0] = data_mode;
    if (msf) {
        buf[4] = 0;
        lba_to_msf(buf + 5, lba);
    } else {
        stl_be_p(buf + 4, lba);
    }
    ide_atapi_cmd_reply(s, 8, max_len);
}

static void cmd_read_cdvd_capacity(IDEState *s, uint8_t* buf)
{
    uint64_t total_sectors = s->nb_sectors >> 2;

    /* NOTE: it is really the number of sectors minus 1 */
    stl_be_p(buf, total_sectors - 1);
    stl_be_p(buf + 4, 2048);
    ide_atapi_cmd_reply(s, 8, 8);
}

static void cmd_read_disc_information(IDEState *s, uint8_t* buf)
{
    uint8_t type = buf[1] & 7;
    uint32_t max_len = lduw_be_p(buf + 7);

    /* Types 1/2 are only defined for Blu-Ray.  */
    if (type != 0) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                            ASC_INV_FIELD_IN_CMD_PACKET);
        return;
    }

    memset(buf, 0, 34);
    buf[1] = 32;
    buf[2] = 0xe; /* last session complete, disc finalized */
    buf[3] = s->cue ? s->cue->tracks[0].number : 1; /* first track on disc */
    buf[4] = 1;   /* # of sessions */
    buf[5] = s->cue ? s->cue->tracks[0].number : 1; /* first track of last session */
    buf[6] = s->cue ? s->cue->tracks[s->cue->nb_tracks - 1].number : 1;
    buf[7] = 0x20; /* unrestricted use */
    buf[8] = 0x00; /* CD-ROM or DVD-ROM */
    if (s->cue && s->cue->nb_tracks > 0) {
        CdromTrackMode fm = s->cue->tracks[0].mode;
        if (fm == CDROM_TRACK_CDI_2336 || fm == CDROM_TRACK_CDI_2352) {
            buf[8] = 0x10;
        } else if (fm == CDROM_TRACK_MODE2_2048 ||
                   fm == CDROM_TRACK_MODE2_2324 ||
                   fm == CDROM_TRACK_MODE2_2336 ||
                   fm == CDROM_TRACK_MODE2_2352) {
            buf[8] = 0x20;
        }
        /* Bytes 16..19: Last Session Lead-in Start Time (00:00:00 single-session) */
        /* Bytes 20..23: Last Possible Start Time for Start of Lead-out */
        buf[20] = 0;
        lba_to_msf(buf + 21, s->cue->total_sectors);
    }
    /* 9-10-11: most significant byte corresponding bytes 4-5-6 */
    /* 12-23: not meaningful for CD-ROM or DVD-ROM */
    /* 24-31: disc bar code */
    /* 32: disc application code */
    /* 33: number of OPC tables */

    ide_atapi_cmd_reply(s, 34, max_len);
}

static void cmd_read_track_information(IDEState *s, uint8_t *buf)
{
    uint8_t addr_type = buf[1] & 0x03;
    uint32_t addr = ldl_be_p(buf + 2);
    int max_len = lduw_be_p(buf + 7);
    uint64_t total_sectors = s->nb_sectors >> 2;
    int len;

    if (s->cue) {
        len = cdrom_cue_read_track_info(s->cue, addr_type, addr, buf);
        if (len < 0) {
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_INV_FIELD_IN_CMD_PACKET);
            return;
        }
        ide_atapi_cmd_reply(s, len, max_len);
        return;
    }

    if ((addr_type == 0x00 && addr >= total_sectors) ||
        (addr_type == 0x01 && addr != 1) ||
        (addr_type == 0x02 && addr != 1) ||
        addr_type > 0x02) {
        ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
        return;
    }

    memset(buf, 0, 36);
    stw_be_p(buf + 0, 34);
    buf[2] = 1; /* Logical Track Number */
    buf[3] = 1; /* Session Number */
    buf[5] = 0x04; /* Data track */
    buf[6] = 0x01; /* Mode 1 */
    stl_be_p(buf + 8, 0);
    stl_be_p(buf + 24, (uint32_t)total_sectors);
    ide_atapi_cmd_reply(s, 36, max_len);
}

static void cmd_read_dvd_structure(IDEState *s, uint8_t* buf)
{
    int max_len;
    int media = buf[1];
    int format = buf[7];
    int ret;

    max_len = lduw_be_p(buf + 8);

    if (format < 0xff) {
        if (media_is_cd(s)) {
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_INCOMPATIBLE_FORMAT);
            return;
        } else if (!media_present(s)) {
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_INV_FIELD_IN_CMD_PACKET);
            return;
        }
    }

    memset(buf, 0, max_len > IDE_DMA_BUF_SECTORS * BDRV_SECTOR_SIZE + 4 ?
           IDE_DMA_BUF_SECTORS * BDRV_SECTOR_SIZE + 4 : max_len);

    switch (format) {
        case 0x00 ... 0x7f:
        case 0xff:
            if (media == 0) {
                ret = ide_dvd_read_structure(s, format, buf, buf);

                if (ret < 0) {
                    ide_atapi_cmd_error(s, ILLEGAL_REQUEST, -ret);
                } else {
                    ide_atapi_cmd_reply(s, ret, max_len);
                }

                break;
            }
            /* TODO: BD support, fall through for now */

        /* Generic disk structures */
        case 0x80: /* TODO: AACS volume identifier */
        case 0x81: /* TODO: AACS media serial number */
        case 0x82: /* TODO: AACS media identifier */
        case 0x83: /* TODO: AACS media key block */
        case 0x90: /* TODO: List of recognized format layers */
        case 0xc0: /* TODO: Write protection status */
        default:
            ide_atapi_cmd_error(s, ILLEGAL_REQUEST,
                                ASC_INV_FIELD_IN_CMD_PACKET);
            break;
    }
}

static void cmd_read_format_capacities(IDEState *s, uint8_t *buf)
{
    int max_len = lduw_be_p(buf + 7);
    uint64_t total_sectors = s->nb_sectors >> 2;

    if (max_len == 0) {
        ide_atapi_cmd_ok(s);
        return;
    }
    if (!validate_bcl(s)) {
        return;
    }

    memset(buf, 0, 12);
    buf[3] = 8; /* Capacity List Length */
    if (media_present(s)) {
        stl_be_p(buf + 4, (uint32_t)total_sectors);
        buf[8] = 0x02; /* Formatted Media */
    } else {
        stl_be_p(buf + 4, 0x00231000);
        buf[8] = 0x03; /* No Media Present */
    }
    buf[9] = 0x00;
    buf[10] = 0x08;
    buf[11] = 0x00; /* 2048-byte block length */
    ide_atapi_cmd_reply(s, 12, max_len);
}

static void cmd_read_buffer_capacity(IDEState *s, uint8_t *buf)
{
    int max_len = lduw_be_p(buf + 7);
    bool blocks = (buf[1] & 0x01) != 0;

    if (max_len == 0) {
        ide_atapi_cmd_ok(s);
        return;
    }
    if (!validate_bcl(s)) {
        return;
    }

    memset(buf, 0, 12);
    stw_be_p(buf, 10);
    if (blocks) {
        stl_be_p(buf + 4, 256);
        stl_be_p(buf + 8, 256);
    } else {
        stl_be_p(buf + 4, 512 * 1024);
        stl_be_p(buf + 8, 512 * 1024);
    }
    ide_atapi_cmd_reply(s, 12, max_len);
}

static void cmd_synchronize_cache(IDEState *s, uint8_t *buf)
{
    ide_atapi_cmd_ok(s);
}

static void cmd_stop_play_scan(IDEState *s, uint8_t *buf)
{
    ide_atapi_cmd_ok(s);
}

static void cmd_set_speed(IDEState *s, uint8_t* buf)
{
    ide_atapi_cmd_ok(s);
}

enum {
    /*
     * Only commands flagged as ALLOW_UA are allowed to run under a
     * unit attention condition. (See MMC-5, section 4.1.6.1)
     */
    ALLOW_UA = 0x01,

    /*
     * Commands flagged with CHECK_READY can only execute if a medium is present.
     * Otherwise they report the Not Ready Condition. (See MMC-5, section
     * 4.1.8)
     */
    CHECK_READY = 0x02,

    /*
     * Commands flagged with NONDATA do not in any circumstances return
     * any data via ide_atapi_cmd_reply. These commands are exempt from
     * the normal byte_count_limit constraints.
     * See ATA8-ACS3 "7.21.5 Byte Count Limit"
     */
    NONDATA = 0x04,

    /*
     * CONDDATA implies a command that transfers data only conditionally based
     * on the presence of suboptions. It should be exempt from the BCL check at
     * command validation time, but it needs to be checked at the command
     * handler level instead.
     */
    CONDDATA = 0x08,
};

static const struct AtapiCmd {
    void (*handler)(IDEState *s, uint8_t *buf);
    int flags;
} atapi_cmd_table[0x100] = {
    [ 0x00 ] = { cmd_test_unit_ready,               CHECK_READY | NONDATA },
    [ 0x03 ] = { cmd_request_sense,                 ALLOW_UA | CONDDATA },
    [ 0x08 ] = { cmd_read, /* (6) */                CHECK_READY },
    [ 0x12 ] = { cmd_inquiry,                       ALLOW_UA },
    [ 0x15 ] = { cmd_mode_select, /* (6) */         CONDDATA },
    [ 0x1a ] = { cmd_mode_sense, /* (6) */          CONDDATA },
    [ 0x1b ] = { cmd_start_stop_unit,               NONDATA }, /* [1] */
    [ 0x1e ] = { cmd_prevent_allow_medium_removal,  NONDATA },
    [ 0x23 ] = { cmd_read_format_capacities,        CONDDATA },
    [ 0x25 ] = { cmd_read_cdvd_capacity,            CHECK_READY },
    [ 0x28 ] = { cmd_read, /* (10) */               CHECK_READY },
    [ 0x2b ] = { cmd_seek,                          CHECK_READY | NONDATA },
    [ 0x35 ] = { cmd_synchronize_cache,             CHECK_READY | NONDATA },
    [ 0x42 ] = { cmd_read_subchannel,               CHECK_READY },
    [ 0x43 ] = { cmd_read_toc_pma_atip,             CHECK_READY },
    [ 0x44 ] = { cmd_read_header,                   CHECK_READY },
    [ 0x46 ] = { cmd_get_configuration,             ALLOW_UA | CONDDATA },
    [ 0x4a ] = { cmd_get_event_status_notification, ALLOW_UA },
    [ 0x4e ] = { cmd_stop_play_scan,                CHECK_READY | NONDATA },
    [ 0x51 ] = { cmd_read_disc_information,         CHECK_READY },
    [ 0x52 ] = { cmd_read_track_information,        CHECK_READY },
    [ 0x55 ] = { cmd_mode_select, /* (10) */        CONDDATA },
    [ 0x5a ] = { cmd_mode_sense, /* (10) */         CONDDATA },
    [ 0x5c ] = { cmd_read_buffer_capacity,          CONDDATA },
    [ 0xa8 ] = { cmd_read, /* (12) */               CHECK_READY },
    [ 0xad ] = { cmd_read_dvd_structure,            CHECK_READY },
    [ 0xbb ] = { cmd_set_speed,                     NONDATA },
    [ 0xbd ] = { cmd_mechanism_status,              0 },
    [ 0xb9 ] = { cmd_read_cd_msf,                   CHECK_READY | CONDDATA },
    [ 0xbe ] = { cmd_read_cd,                       CHECK_READY | CONDDATA },
    /* [1] handler detects and reports not ready condition itself */
};

void ide_atapi_cmd(IDEState *s)
{
    uint8_t *buf = s->io_buffer;
    const struct AtapiCmd *cmd = &atapi_cmd_table[s->io_buffer[0]];

    trace_ide_atapi_cmd(s, s->io_buffer[0]);

    if (trace_event_get_state_backends(TRACE_IDE_ATAPI_CMD_PACKET)) {
        g_autoptr(GString) str =
            qemu_hexdump_line(NULL, buf, ATAPI_PACKET_SIZE, 1, 0);
        trace_ide_atapi_cmd_packet(s, s->lcyl | (s->hcyl << 8), str->str);
    }

    /*
     * If there's a UNIT_ATTENTION condition pending, only command flagged with
     * ALLOW_UA are allowed to complete. with other commands getting a CHECK
     * condition response unless a higher priority status, defined by the drive
     * here, is pending.
     */
    if (s->sense_key == UNIT_ATTENTION && !(cmd->flags & ALLOW_UA)) {
        ide_atapi_cmd_check_status(s);
        return;
    }
    /*
     * When a CD gets changed, we have to report an ejected state and
     * then a loaded state to guests so that they detect tray
     * open/close and media change events.  Guests that do not use
     * GET_EVENT_STATUS_NOTIFICATION to detect such tray open/close
     * states rely on this behavior.
     */
    if (!(cmd->flags & ALLOW_UA) &&
        !s->tray_open && blk_is_inserted(s->blk) && s->cdrom_changed) {

        if (s->cdrom_changed == 1) {
            ide_atapi_cmd_error(s, NOT_READY, ASC_MEDIUM_NOT_PRESENT);
            s->cdrom_changed = 2;
        } else {
            ide_atapi_cmd_error(s, UNIT_ATTENTION, ASC_MEDIUM_MAY_HAVE_CHANGED);
            s->cdrom_changed = 0;
        }

        return;
    }

    /* Report a Not Ready condition if appropriate for the command */
    if ((cmd->flags & CHECK_READY) &&
        (!media_present(s) || !blk_is_inserted(s->blk)))
    {
        ide_atapi_cmd_error(s, NOT_READY, ASC_MEDIUM_NOT_PRESENT);
        return;
    }

    /* Commands that don't transfer DATA permit the byte_count_limit to be 0.
     * If this is a data-transferring PIO command and BCL is 0,
     * we abort at the /ATA/ level, not the ATAPI level.
     * See ATA8 ACS3 section 7.17.6.49 and 7.21.5 */
    if (cmd->handler && !(cmd->flags & (NONDATA | CONDDATA))) {
        if (!validate_bcl(s)) {
            return;
        }
    }

    /* Execute the command */
    if (cmd->handler) {
        cmd->handler(s, buf);
        return;
    }

    trace_ide_atapi_cmd_unsupported(s, s->io_buffer[0]);
    ide_atapi_cmd_error(s, ILLEGAL_REQUEST, ASC_ILLEGAL_OPCODE);
}
