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
#endif

#ifdef CONFIG_SDL
/*
 * SDL insists on wrapping the main() function with its own implementation on
 * some platforms; it does so via a macro that renames our main function, so
 * <SDL.h> must be #included here even with no SDL code called from this file.
 */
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

int main(int argc, char **argv)
{
#ifdef CONFIG_Y2KBOX_PRODUCT
    /*
     * A normal Y2KBox launch boots the selected system disk with Y2KBox's
     * default audio, network, and empty CD-ROM devices. Without a selected
     * disk, keep the guest stopped so the user can configure one in the
     * frontend. Explicit command-line invocations retain QEMU's normal
     * argument handling.
     */
    if (argc == 1) {
        char **product_argv = g_newa(char *, 16);
        char *hdd_image = y2kbox_preferences_get_hdd_image();
        char *drive_arg = NULL;

        product_argv[0] = argv[0];
        product_argv[1] = (char *)"-audiodev";
        product_argv[2] = (char *)"sdl,id=audio0,in.voices=0";
        product_argv[3] = (char *)"-device";
        product_argv[4] = (char *)"AC97,audiodev=audio0";
        product_argv[5] = (char *)"-netdev";
        product_argv[6] = (char *)"user,id=net0";
        product_argv[7] = (char *)"-device";
        product_argv[8] = (char *)"virtio-net-pci,netdev=net0";
        product_argv[9] = (char *)"-drive";
        product_argv[10] = (char *)"id=cdrom,if=ide,index=2,media=cdrom,readonly=on";
        argc = 11;

        if (hdd_image && hdd_image[0]) {
            /*
             * QEMU keyval syntax escapes a literal comma as a doubled comma.
             * This keeps paths containing commas from being split into
             * additional -drive options.
             */
            GString *escaped_path = g_string_new(NULL);
            for (const char *p = hdd_image; *p; p++) {
                g_string_append_c(escaped_path, *p);
                if (*p == ',') {
                    g_string_append_c(escaped_path, ',');
                }
            }
            drive_arg = g_strdup_printf(
                "id=system,if=none,file=%s,format=qcow2",
                escaped_path->str);
            g_string_free(escaped_path, TRUE);
            product_argv[argc++] = (char *)"-drive";
            product_argv[argc++] = drive_arg;
            product_argv[argc++] = (char *)"-device";
            product_argv[argc++] = (char *)"virtio-blk-pci,drive=system";
        } else {
            /*
             * Without a configured boot disk, leave the guest stopped so
             * the frontend can be used to select one in System Settings.
             */
            product_argv[argc++] = (char *)"-S";
        }

        product_argv[argc] = NULL;
        argv = product_argv;
        g_free(hdd_image);
    }
#endif

    qemu_init(argc, argv);

    /*
     * qemu_init acquires the BQL and replay mutex lock. BQL is acquired when
     * initializing cpus, to block associated threads until initialization is
     * complete. Replay_mutex lock is acquired on initialization, because it
     * must be held when configuring icount_mode.
     *
     * On MacOS, qemu main event loop runs in a background thread, as main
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
