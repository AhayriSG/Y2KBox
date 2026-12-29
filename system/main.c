/*
 * QEMU System Emulator
 *
 * Copyright (c) 2003-2020 Fabrice Bellard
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
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include "qemu-main.h"
#include "qemu/main-loop.h"
#include "system/replay.h"
#include "system/system.h"
#ifdef CONFIG_Y2KBOX_PRODUCT
#include "ui/y2kbox-preferences.h"
#include "ui/y2kbox-diagnostics.h"
#include "ui/y2kbox-floppy.h"
#include "hw/ide/cdrom-cue.h"
#endif
#ifdef CONFIG_SDL
#include <SDL.h>
#endif
#ifdef CONFIG_DARWIN
#include <CoreFoundation/CoreFoundation.h>
#endif

static void *qemu_default_main(void *opaque)
{
    int status;
    replay_mutex_lock();
    bql_lock();
    status = qemu_main_loop();
    qemu_cleanup(status);
    bql_unlock();
    replay_mutex_unlock();
    exit(status);
}

int (*qemu_main)(void);

#ifdef CONFIG_DARWIN
static int os_darwin_cfrunloop_main(void)
{
    CFRunLoopRun();
    g_assert_not_reached();
}
int (*qemu_main)(void) = os_darwin_cfrunloop_main;
#endif

#ifdef CONFIG_Y2KBOX_PRODUCT
static char *y2kbox_escape_drive_path(const char *path)
{
    GString *escaped = g_string_new(NULL);
    for (const char *p = path; *p; p++) {
        g_string_append_c(escaped, *p);
        if (*p == ',') {
            g_string_append_c(escaped, ',');
        }
    }
    return g_string_free(escaped, FALSE);
}

static const char *y2kbox_secondary_problem(Y2KBoxSecondaryImageStatus status)
{
    switch (status) {
    case Y2KBOX_SECONDARY_IMAGE_NO_PATH:
        return "no image is selected";
    case Y2KBOX_SECONDARY_IMAGE_MISSING:
        return "the image file was not found";
    case Y2KBOX_SECONDARY_IMAGE_SAME_AS_PRIMARY:
        return "it is the same file as the primary drive";
    default:
        return "unknown problem";
    }
}
#endif

int main(int argc, char **argv)
{
#ifdef CONFIG_Y2KBOX_PRODUCT
    {
        char **product_argv;
        char *hdd_image = y2kbox_preferences_get_hdd_image();
        char *floppy_image = y2kbox_preferences_get_floppy_image();
        char *cdrom_image = y2kbox_preferences_get_cdrom_image();
        char *hdd2_image = y2kbox_preferences_get_hdd2_image();
        char *floppy2_image = y2kbox_preferences_get_floppy2_image();
        bool hdd2_enabled = y2kbox_preferences_get_hdd2_enabled();
        bool floppy2_enabled = y2kbox_preferences_get_floppy2_enabled();
        char *host_transfer_directory = y2kbox_preferences_get_host_transfer_directory();
        int host_transfer_mode = y2kbox_preferences_get_host_transfer_mode();
        char *hdd_drive_arg = NULL;
        char *cdrom_drive_arg;
        char *floppy_drive_arg;
        char *floppy2_drive_arg = NULL;
        char *hdd2_drive_arg = NULL;
        int i;
        bool custom_media = false;
        bool custom_floppy = false;
        bool custom_floppy2 = false;
        bool custom_cdrom = false;
        bool y2kbox_cli_option = false;
        bool whpx_requested = false;
        bool atapi_trace = false;
        bool atapi_trace_cli = false;
        int diagnostic_mode = y2kbox_preferences_get_diagnostic_mode();
        bool diagnostic_mode_cli = false;

        /*
         * Consume Y2KBox-only arguments before QEMU parses its own options.
         * Launch overrides are process-local and never modify preferences.ini.
         */
        for (i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "-atapi-trace")) {
                atapi_trace_cli = true;
                y2kbox_cli_option = true;
                continue;
            }
            if (!strcmp(argv[i], "-f")) {
                y2kbox_preferences_set_start_fullscreen_override(true);
                y2kbox_cli_option = true;
                continue;
            }
            if (!strcmp(argv[i], "-whpx")) {
                whpx_requested = true;
                y2kbox_cli_option = true;
                continue;
            }
            if (!strcmp(argv[i], "-y2kboxdebugmode")) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "Y2KBox: -y2kboxdebugmode requires on or cdvd-atapi.\n");
                    g_free(hdd_image);
                    g_free(floppy_image);
                    g_free(cdrom_image);
                    g_free(hdd2_image);
                    g_free(floppy2_image);
                    return 1;
                }
                if (!strcmp(argv[i + 1], "on") ||
                    !strcmp(argv[i + 1], "detailed") ||
                    !strcmp(argv[i + 1], "simple")) {
                    diagnostic_mode = Y2KBOX_DIAGNOSTIC_DETAILED;
                } else if (!strcmp(argv[i + 1], "cdvd-atapi")) {
                    diagnostic_mode = Y2KBOX_DIAGNOSTIC_CDVD_ATAPI;
                } else {
                    fprintf(stderr, "Y2KBox: invalid -y2kboxdebugmode value '%s'; expected on or cdvd-atapi (legacy 'simple' is also accepted).\n",
                            argv[i + 1]);
                    g_free(hdd_image);
                    g_free(floppy_image);
                    g_free(cdrom_image);
                    g_free(hdd2_image);
                    g_free(floppy2_image);
                    return 1;
                }
                diagnostic_mode_cli = true;
                y2kbox_cli_option = true;
                i++;
                continue;
            }
            if (!strcmp(argv[i], "-cdvd") || !strcmp(argv[i], "-fd") ||
                !strcmp(argv[i], "-fd2")) {
                bool is_cdrom = !strcmp(argv[i], "-cdvd");
                bool is_floppy2 = !strcmp(argv[i], "-fd2");
                char **target = is_cdrom ? &cdrom_image :
                                is_floppy2 ? &floppy2_image : &floppy_image;

                if (i + 1 >= argc || !argv[i + 1][0] ||
                    argv[i + 1][0] == '-') {
                    fprintf(stderr, "Y2KBox: %s requires an image path.\n",
                            argv[i]);
                    g_free(hdd_image);
                    g_free(floppy_image);
                    g_free(cdrom_image);
                    g_free(hdd2_image);
                    g_free(floppy2_image);
                    return 1;
                }
                g_free(*target);
                *target = g_strdup(argv[++i]);
                custom_media = true;
                if (is_cdrom) {
                    custom_cdrom = true;
                } else if (is_floppy2) {
                    /* -fd2 turns the second floppy on for this launch only. */
                    custom_floppy2 = true;
                    floppy2_enabled = true;
                } else {
                    custom_floppy = true;
                }
            }
        }

#ifndef CONFIG_WIN32
        if (whpx_requested) {
            fprintf(stderr, "Y2KBox: -whpx is available only on Windows hosts.\\n");
            g_free(hdd_image);
            g_free(floppy_image);
            g_free(cdrom_image);
            g_free(hdd2_image);
            g_free(floppy2_image);
            g_free(host_transfer_directory);
            return 1;
        }
#endif
        if (whpx_requested) {
            for (i = 1; i < argc; i++) {
                if (!strcmp(argv[i], "-accel")) {
                    fprintf(stderr, "Y2KBox: do not combine -whpx with an explicit -accel option.\\n");
                    g_free(hdd_image);
                    g_free(floppy_image);
                    g_free(cdrom_image);
                    g_free(hdd2_image);
                    g_free(floppy2_image);
                    g_free(host_transfer_directory);
                    return 1;
                }
            }
        }

        atapi_trace = atapi_trace_cli ||
            diagnostic_mode == Y2KBOX_DIAGNOSTIC_CDVD_ATAPI;
        if (atapi_trace_cli) {
            diagnostic_mode = Y2KBOX_DIAGNOSTIC_CDVD_ATAPI;
        }
        if (diagnostic_mode_cli || atapi_trace_cli) {
            y2kbox_preferences_set_diagnostic_mode_override(diagnostic_mode);
        }

        /*
         * Build the normal Y2KBox machine when launched without QEMU options,
         * with custom media, or with any Y2KBox-only startup option. These
         * switches must not bypass configured HDD/floppy/CD-ROM media injection.
         */
        if (argc == 1 || custom_media || atapi_trace || y2kbox_cli_option) {
            int product_argc = 0;

            /*
             * Fixed product arguments (including both optional secondary
             * drives) stay below 40 entries; the rest are pass-through.
             */
            product_argv = g_newa(char *, argc + 40);
            if (host_transfer_mode != Y2KBOX_HOST_TRANSFER_OFF &&
                (!host_transfer_directory || !host_transfer_directory[0] ||
                 !g_file_test(host_transfer_directory, G_FILE_TEST_IS_DIR))) {
                /* A missing directory must not leave the feature enabled. */
                y2kbox_preferences_set_host_transfer_mode(
                    Y2KBOX_HOST_TRANSFER_OFF);
                host_transfer_mode = Y2KBOX_HOST_TRANSFER_OFF;
            }
            if (hdd_image && !g_file_test(hdd_image, G_FILE_TEST_IS_REGULAR)) {
                g_free(hdd_image);
                hdd_image = NULL;
            }
            if (!custom_floppy && floppy_image &&
                !g_file_test(floppy_image, G_FILE_TEST_IS_REGULAR)) {
                g_free(floppy_image);
                floppy_image = NULL;
            }
            if (!custom_cdrom && cdrom_image &&
                !g_file_test(cdrom_image, G_FILE_TEST_IS_REGULAR)) {
                g_free(cdrom_image);
                cdrom_image = NULL;
            }
            /*
             * A second drive that cannot be attached safely is skipped with a
             * warning instead of letting QEMU abort startup (empty or missing
             * image, or the same file as the primary drive). The GUI shows
             * the same problem once it starts.
             */
            if (hdd2_enabled) {
                Y2KBoxSecondaryImageStatus status =
                    y2kbox_preferences_check_secondary_image(hdd_image,
                                                             hdd2_image);
                if (status != Y2KBOX_SECONDARY_IMAGE_OK) {
                    fprintf(stderr, "Y2KBox: second HDD not attached: %s.\n",
                            y2kbox_secondary_problem(status));
                    hdd2_enabled = false;
                }
            }
            if (floppy2_enabled && floppy2_image && floppy2_image[0]) {
                Y2KBoxSecondaryImageStatus status =
                    y2kbox_preferences_check_secondary_image(floppy_image,
                                                             floppy2_image);
                /*
                 * An explicit -fd2 path is passed through even if missing,
                 * like -fd, so QEMU reports it. In every other case the
                 * drive is still attached, just empty (insert a disk later).
                 */
                if (status == Y2KBOX_SECONDARY_IMAGE_SAME_AS_PRIMARY ||
                    (status == Y2KBOX_SECONDARY_IMAGE_MISSING &&
                     !custom_floppy2)) {
                    fprintf(stderr, "Y2KBox: second floppy image not mounted: %s.\n",
                            y2kbox_secondary_problem(status));
                    g_free(floppy2_image);
                    floppy2_image = NULL;
                }
            }

            product_argv[product_argc++] = argv[0];
            product_argv[product_argc++] = (char *)"-audiodev";
            product_argv[product_argc++] = (char *)"sdl,id=audio0,in.voices=0";
            product_argv[product_argc++] = (char *)"-device";
            product_argv[product_argc++] = (char *)"AC97,audiodev=audio0";
            product_argv[product_argc++] = (char *)"-rtc";
            product_argv[product_argc++] = (char *)"clock=vm,driftfix=slew";
            product_argv[product_argc++] = (char *)"-netdev";
            product_argv[product_argc++] = (char *)"user,id=net0";
            product_argv[product_argc++] = (char *)"-device";
            product_argv[product_argc++] = (char *)"virtio-net-pci,netdev=net0";

            if (whpx_requested) {
                product_argv[product_argc++] = (char *)"-accel";
                product_argv[product_argc++] = (char *)"whpx";
            }

            if (atapi_trace) {
                char *base_path;
                char *trace_path;

#ifdef CONFIG_SDL
                base_path = SDL_GetBasePath();
#else
                base_path = g_get_current_dir();
#endif
                trace_path = g_build_filename(base_path ? base_path : ".",
                                              "atapi.log", NULL);
#ifdef CONFIG_SDL
                SDL_free(base_path);
#else
                g_free(base_path);
#endif
                product_argv[product_argc++] = (char *)"-trace";
                product_argv[product_argc++] = (char *)"ide_atapi_*";
                product_argv[product_argc++] = (char *)"-D";
                product_argv[product_argc++] = trace_path;
            }

            {
                GString *escaped = g_string_new(NULL);
                const char *format_opt = "";
                if (cdrom_image) {
                    char *escaped_path = y2kbox_escape_drive_path(cdrom_image);
                    g_string_append(escaped, escaped_path);
                    g_free(escaped_path);
                    if (cdrom_cue_filename_is_cue(cdrom_image)) {
                        format_opt = ",format=raw";
                    }
                }
                cdrom_drive_arg = g_strdup_printf(
                    "id=cdrom,if=ide,index=2,media=cdrom,readonly=on%s%s%s",
                    cdrom_image ? ",file=" : "", escaped->str, format_opt);
                g_string_free(escaped, TRUE);
            }
            /*
             * Boot priority is an explicit user preference. Attaching a CD-ROM
             * image must not silently change which device the BIOS tries first.
             * c = first hard disk, d = CD-ROM, a = floppy.
             */
            {
                static const char *boot_orders[] = {
                    "order=cda", /* Hard Disk, CD-ROM, Floppy */
                    "order=dca", /* CD-ROM, Hard Disk, Floppy */
                    "order=adc", /* Floppy, CD-ROM, Hard Disk */
                };
                int boot_priority = y2kbox_preferences_get_boot_priority();
                if (boot_priority < Y2KBOX_BOOT_PRIORITY_HDD_CDROM_FLOPPY ||
                    boot_priority > Y2KBOX_BOOT_PRIORITY_FLOPPY_CDROM_HDD) {
                    boot_priority = Y2KBOX_BOOT_PRIORITY_HDD_CDROM_FLOPPY;
                }
                product_argv[product_argc++] = (char *)"-boot";
                product_argv[product_argc++] = (char *)boot_orders[boot_priority];
            }

            product_argv[product_argc++] = (char *)"-drive";
            product_argv[product_argc++] = cdrom_drive_arg;

            {
                GString *escaped = g_string_new(NULL);
                if (floppy_image) {
                    char *escaped_path = y2kbox_escape_drive_path(floppy_image);
                    g_string_append(escaped, escaped_path);
                    g_free(escaped_path);
                }
                floppy_drive_arg = g_strdup_printf(
                    "id=floppy,if=floppy,index=0%s%s",
                    floppy_image ? ",file=" : "", escaped->str);
                g_string_free(escaped, TRUE);
            }
            product_argv[product_argc++] = (char *)"-drive";
            product_argv[product_argc++] = floppy_drive_arg;

            /*
             * Optional second floppy drive (B:, index=1) with the same
             * controller as A:. It is also attached when empty so a disk can
             * be hot-swapped into it later.
             */
            if (floppy2_enabled) {
                GString *escaped = g_string_new(NULL);
                if (floppy2_image) {
                    char *escaped_path = y2kbox_escape_drive_path(floppy2_image);
                    g_string_append(escaped, escaped_path);
                    g_free(escaped_path);
                }
                floppy2_drive_arg = g_strdup_printf(
                    "id=" Y2KBOX_FLOPPY_B_DEVICE ",if=floppy,index=1%s%s",
                    floppy2_image ? ",file=" : "", escaped->str);
                g_string_free(escaped, TRUE);
                product_argv[product_argc++] = (char *)"-drive";
                product_argv[product_argc++] = floppy2_drive_arg;
            }

            if (hdd_image && hdd_image[0]) {
                char *escaped_path = y2kbox_escape_drive_path(hdd_image);
                hdd_drive_arg = g_strdup_printf(
                    "id=system,if=none,file=%s,format=qcow2", escaped_path);
                g_free(escaped_path);
                product_argv[product_argc++] = (char *)"-drive";
                product_argv[product_argc++] = hdd_drive_arg;
                product_argv[product_argc++] = (char *)"-device";
                product_argv[product_argc++] =
                    (char *)"virtio-blk-pci,drive=system";
            } else {
                product_argv[product_argc++] = (char *)"-S";
            }

            /*
             * Optional second hard disk: the same VirtIO block model as the
             * primary, with its own drive id. It is added right after the
             * primary so the primary keeps the lower PCI slot and stays the
             * BIOS boot disk ("order=c...").
             */
            if (hdd2_enabled) {
                char *escaped_path = y2kbox_escape_drive_path(hdd2_image);
                hdd2_drive_arg = g_strdup_printf(
                    "id=system2,if=none,file=%s,format=qcow2", escaped_path);
                g_free(escaped_path);
                product_argv[product_argc++] = (char *)"-drive";
                product_argv[product_argc++] = hdd2_drive_arg;
                product_argv[product_argc++] = (char *)"-device";
                product_argv[product_argc++] =
                    (char *)"virtio-blk-pci,drive=system2";
            }

            /*
             * Host-Guest Transfer is a startup-only virtual FAT disk in either
             * read-only or read-write mode. Attach the vvfat backend explicitly
             * through VirtIO block; no runtime hotplug or eject operation is
             * attempted by the frontend.
             */
            if (host_transfer_mode != Y2KBOX_HOST_TRANSFER_OFF) {
                char *escaped_path =
                    y2kbox_escape_drive_path(host_transfer_directory);
                char *host_transfer_drive_arg;

                if (host_transfer_mode == Y2KBOX_HOST_TRANSFER_READ_WRITE) {
                    host_transfer_drive_arg = g_strdup_printf(
                        "id=host-transfer,if=none,file=fat:rw:%s,format=raw",
                        escaped_path);
                } else {
                    host_transfer_drive_arg = g_strdup_printf(
                        "id=host-transfer,if=none,file=fat:%s,format=raw,readonly=on",
                        escaped_path);
                }
                g_free(escaped_path);
                product_argv[product_argc++] = (char *)"-drive";
                product_argv[product_argc++] = host_transfer_drive_arg;
                product_argv[product_argc++] = (char *)"-device";
                product_argv[product_argc++] =
                    (char *)"virtio-blk-pci,drive=host-transfer";
            }

            /* Preserve additional QEMU options while removing Y2KBox media flags. */
            for (i = 1; i < argc; i++) {
                if (!strcmp(argv[i], "-cdvd") || !strcmp(argv[i], "-fd") ||
                    !strcmp(argv[i], "-fd2")) {
                    i++;
                } else if (!strcmp(argv[i], "-whpx")) {
                    /* Translated to -accel whpx above. */
                } else if (!strcmp(argv[i], "-atapi-trace") ||
                           !strcmp(argv[i], "-f")) {
                    /* Consumed above; do not pass frontend switches to QEMU. */
                } else if (!strcmp(argv[i], "-y2kboxdebugmode")) {
                    /* Diagnostic mode is configured above; consume its value. */
                    i++;
                } else {
                    product_argv[product_argc++] = argv[i];
                }
            }
            product_argv[product_argc] = NULL;
            argc = product_argc;
            argv = product_argv;
        }
        g_free(hdd_image);
        g_free(floppy_image);
        g_free(cdrom_image);
        g_free(hdd2_image);
        g_free(floppy2_image);
        g_free(host_transfer_directory);
    }
#endif
    qemu_init(argc, argv);

    /*
     * qemu_init acquires the BQL and replay mutex lock. BQL is acquired when
     * initializing cpus, to block associated threads until initialization
     * is complete. Replay_mutex lock is acquired on initialization, because it
     * must be held when configuring icount_mode.
     *
     * On MacOS, QEMU main event loop runs in a background thread, as main
     * thread must be reserved for UI. Thus, we need to transfer lock ownership,
     * and the simplest way to do that is to release them, and reacquire them
     * from qemu_default_main.
     */
    bql_unlock();
    replay_mutex_unlock();

    if (qemu_main) {
        QemuThread main_loop_thread;
        qemu_thread_create(&main_loop_thread, "qemu_main",
                           qemu_default_main, NULL, QEMU_THREAD_DETACHED);
        return qemu_main();
    } else {
        qemu_default_main(NULL);
        g_assert_not_reached();
    }
}
