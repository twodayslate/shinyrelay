#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C"
{
#endif
    /* Receiving finishes in PSRAM before the cartridge starts. The complete file
     * is hashed again after SRAM backup and before SD initialization/writes.
     * Source bytes are linear at CF_RC_ROM_BASE, optional save immediately follows. */
    const char *X7_Save(const char *name, uint32_t rom_size, uint32_t save_size, int save_only,
                        uint32_t crc, const uint8_t sha[32]);
    int X7_Active(void);
    int X7_HostLine(const char *line);
    int X7_Progress(void);
    const char *X7_Stage(void);
    int X7_RecoveryPending(void);
    int X7_DownloadDestination(void);
    void X7_SetDownloadDestination(int enabled);
    int X7_Console(int argc, char **argv);
    /* Device adapters, implemented next to the existing staging bounds/mapper. */
    int CfDev_X7Start(void);
    int CfDev_X7Stopped(void);
    int CfDev_X7StoreBegin(void);
    int CfDev_X7StoreRead(uint32_t offset, void *, uint32_t size);
    int CfDev_X7StoreWrite(uint32_t offset, const void *, uint32_t size);
    int CfDev_X7StoreOwner(void);
#ifdef __cplusplus
}
#endif
