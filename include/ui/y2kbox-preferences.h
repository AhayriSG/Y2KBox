#ifndef Y2KBOX_PREFERENCES_H
#define Y2KBOX_PREFERENCES_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Returned string is allocated with g_malloc() and must be freed with g_free(). */
char *y2kbox_preferences_get_hdd_image(void);
bool y2kbox_preferences_set_hdd_image(const char *path);
char *y2kbox_preferences_get_floppy_image(void);
bool y2kbox_preferences_set_floppy_image(const char *path);
/*
 * Optional second VirtIO hard disk (hdd2) and second floppy drive (fd2, B:).
 * Both default to off with an empty path when the keys are absent from
 * preferences.ini. Changes take effect on the next launch.
 */
bool y2kbox_preferences_get_hdd2_enabled(void);
bool y2kbox_preferences_set_hdd2_enabled(bool enabled);
char *y2kbox_preferences_get_hdd2_image(void);
bool y2kbox_preferences_set_hdd2_image(const char *path);
bool y2kbox_preferences_get_floppy2_enabled(void);
bool y2kbox_preferences_set_floppy2_enabled(bool enabled);
char *y2kbox_preferences_get_floppy2_image(void);
bool y2kbox_preferences_set_floppy2_image(const char *path);
/* Result of validating a secondary drive image before it is attached. */
typedef enum {
    Y2KBOX_SECONDARY_IMAGE_OK = 0,
    Y2KBOX_SECONDARY_IMAGE_NO_PATH,        /* path is NULL or empty */
    Y2KBOX_SECONDARY_IMAGE_MISSING,        /* not an existing regular file */
    Y2KBOX_SECONDARY_IMAGE_SAME_AS_PRIMARY /* would open the primary's file twice */
} Y2KBoxSecondaryImageStatus;
/*
 * QEMU write-locks image files, so attaching one file to two drives aborts
 * startup. @primary may be NULL or empty (nothing to conflict with).
 */
Y2KBoxSecondaryImageStatus
y2kbox_preferences_check_secondary_image(const char *primary,
                                         const char *secondary);
char *y2kbox_preferences_get_cdrom_image(void);
bool y2kbox_preferences_set_cdrom_image(const char *path);
char *y2kbox_preferences_get_cdrom_favorite_directory(void);
bool y2kbox_preferences_set_cdrom_favorite_directory(const char *path);
char *y2kbox_preferences_get_floppy_favorite_directory(void);
/* Host-Guest Transfer modes persisted under [System] HostTransferMode. */
enum {
    Y2KBOX_HOST_TRANSFER_OFF        = 0,
    Y2KBOX_HOST_TRANSFER_READ_ONLY  = 1,
    Y2KBOX_HOST_TRANSFER_READ_WRITE = 2,
};
char *y2kbox_preferences_get_host_transfer_directory(void);
bool y2kbox_preferences_set_host_transfer_directory(const char *path);
int y2kbox_preferences_get_host_transfer_mode(void);
bool y2kbox_preferences_set_host_transfer_mode(int mode);
bool y2kbox_preferences_set_floppy_favorite_directory(const char *path);
/* Boot priority values persisted in preferences.ini. */
enum {
    Y2KBOX_BOOT_PRIORITY_HDD_CDROM_FLOPPY = 0,
    Y2KBOX_BOOT_PRIORITY_CDROM_HDD_FLOPPY = 1,
    Y2KBOX_BOOT_PRIORITY_FLOPPY_CDROM_HDD = 2,
};
int y2kbox_preferences_get_boot_priority(void);
bool y2kbox_preferences_set_boot_priority(int priority);
int y2kbox_preferences_get_diagnostic_mode(void);
bool y2kbox_preferences_set_diagnostic_mode(int mode);
/* Process-local startup overrides; these never write preferences.ini. */
void y2kbox_preferences_set_diagnostic_mode_override(int mode);
void y2kbox_preferences_set_start_fullscreen_override(bool enabled);
bool y2kbox_preferences_get_hide_usage_guide(void);
bool y2kbox_preferences_set_hide_usage_guide(bool hide);
bool y2kbox_preferences_get_start_fullscreen(void);
bool y2kbox_preferences_set_start_fullscreen(bool enabled);

/*
 * GPU compatibility identity presets persisted under [Display] GPUIdentity.
 * Legacy value 1 (retired ATI Radeon X1300) migrates to NVIDIA GeForce 6800 GT.
 */
enum {
    Y2KBOX_GPU_IDENTITY_NVIDIA_6800GT = 0,
    Y2KBOX_GPU_IDENTITY_NATIVE        = 2,
};
int y2kbox_preferences_get_gpu_identity(void);
bool y2kbox_preferences_set_gpu_identity(int profile);
const char *y2kbox_preferences_gpu_identity_key(int profile);

#ifdef __cplusplus
}
#endif

#endif /* Y2KBOX_PREFERENCES_H */
