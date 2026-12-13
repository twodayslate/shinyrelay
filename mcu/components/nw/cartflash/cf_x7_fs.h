/* Create-only FAT32 plan for an exclusively owned EverDrive. No hardware writes
 * occur during planning. The caller durably journals metadata before commit. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C"
{
#endif
    typedef struct
    {
        void *user;
        uint32_t sectors;
        int (*read)(void *, uint32_t lba, uint8_t block[512]);
        int (*write)(void *, uint32_t lba, const uint8_t block[512]);
        int (*source)(void *, uint32_t offset, uint8_t *, uint32_t size);
        int (*journal)(void *, uint32_t index, uint32_t lba, const uint8_t before[512]);
        int (*begin)(void *, uint32_t records);
        void (*progress)(void *, uint32_t done, uint32_t total);
    } cf_x7_io_t;
    typedef struct cf_x7_fs cf_x7_fs_t;
    cf_x7_fs_t *cf_x7_fs_open(const cf_x7_io_t *io);
    /* Names are basenames; collisions select a new version, including the paired
     * .srm name. A save alone is kept under a new name, never substituted for SRAM. */
    int cf_x7_fs_plan(cf_x7_fs_t *, const char *name, uint32_t rom_size, uint32_t save_size,
                      int save_only);
    int cf_x7_fs_commit(cf_x7_fs_t *);
    const char *cf_x7_fs_error(const cf_x7_fs_t *);
    const char *cf_x7_fs_name(const cf_x7_fs_t *);
    void cf_x7_fs_close(cf_x7_fs_t *);
    /* FatFs disk adapter; exposed for the independent host test as well. */
    int cf_x7_fs_read(uint32_t lba, uint8_t *data, unsigned count);
    int cf_x7_fs_write(uint32_t lba, const uint8_t *data, unsigned count);
    uint32_t cf_x7_fs_sectors(void);
#ifdef __cplusplus
}
#endif
