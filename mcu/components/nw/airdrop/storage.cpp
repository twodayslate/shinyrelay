#include "storage.h"

#include <algorithm>
#include <cstdio>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" {
#include "cf_esp.h"
#include "cf_rc_dev.h"
#include "cf_x7.h"
#include "sd.h"
}

namespace {

using Result = AirDropSaveResult;

void waitForLibrary()
{
    while (CfRc_LibBusy()) vTaskDelay(pdMS_TO_TICKS(50));
}

Result writeToLibrary(const AirDropGame &game)
{
    if (CfRc_LibThere() == 0) return Result::NoLibrary;
    const bool wasHeld = CfRc_LibHeld();
    CfRc_LibHold(1);
    waitForLibrary();
    const auto save = [&]() {
        if (CfRc_LibThere() == 0) return Result::NoLibrary;
        if (CfRc_LibHasGame(game.crc, game.size)) return Result::AlreadyOnDevice;

        cf_lib_tx_t tx;
        const int plan = CfRc_LibPlanRom(game.size, game.saveSize, game.crc, game.title, &tx);
        if (plan == CF_LIB_E_FULL || plan == CF_LIB_E_MANY) return Result::LibraryFull;
        if (plan == CF_LIB_E_NOAREA && CfRc_LibResult() == CF_LIB_E_NOAREA) return Result::NoLibrary;
        if (plan) return Result::Failed;

        uint8_t block[1024];
        for (uint32_t off = 0; off < game.size;) {
            const uint32_t size = std::min<uint32_t>(sizeof block, game.size - off);
            if (CfRc_PsramRead(CF_RC_ROM_BASE + off, block, size) || CfRc_LibTxWrite(&tx, block, size))
                return Result::Failed;
            off += size;
        }
        if (tx.crc != game.crc || CfRc_LibStreamEnd(&tx)) return Result::Failed;
        // The firmware task uses tx until the index commit finishes.
        waitForLibrary();
        return CfRc_LibResult() == 0 ? Result::SavedDevice : Result::Failed;
    };
    const auto result = save();
    if (!wasHeld) CfRc_LibHold(0);
    return result;
}

Result writeToCard(const AirDropGame &game)
{
    const int mount = Sd_Mount();
    if (mount == 1) return Result::NoCard;
    if (mount) return Result::Failed;
    if (!Sd_Writable()) return Result::CardReadOnly;

    // A temporary name keeps incomplete files out of the game list.
    // The final rename fails if a file has appeared at the destination.
    char path[SDC_PATH_MAX], temporary[SDC_PATH_MAX];
    if (Sd_FreeName(SDC_GAMES_DIR, game.file, path, sizeof path) ||
        Sd_FreeName(SDC_SHINY_DIR, "AirDrop.part", temporary, sizeof temporary)) return Result::Failed;
    sd_wr_t writer;
    if (Sd_WriteBegin(&writer, temporary, game.size)) return Result::Failed;

    uint8_t block[1024];
    uint32_t crc = 0;
    for (uint32_t off = 0; off < game.size;) {
        const uint32_t size = std::min<uint32_t>(sizeof block, game.size - off);
        if (CfRc_PsramRead(CF_RC_ROM_BASE + off, block, size) || Sd_WriteAt(&writer, off, block, size)) {
            Sd_WriteAbort(&writer);
            return Result::Failed;
        }
        crc = cf_crc32(crc, block, size);
        off += size;
    }
    if (crc != game.crc) {
        Sd_WriteAbort(&writer);
        return Result::Failed;
    }
    if (Sd_WriteCommit(&writer)) return Result::Failed;
    if (Sd_Rename(temporary, path)) {
        Sd_Delete(temporary);
        return Result::Failed;
    }
    printf("airdrop: saved %s\n", path);
    Sd_RefreshSpace();
    SdLib_Refresh(0);
    return Result::SavedCard;
}

} // namespace

AirDropSaveResult AirDropStore(const AirDropGame &game, AirDropDestination destination)
{
    if (destination == AirDropEverDrive)
        return X7_Save(game.file, game.size, 0, 0, game.crc, game.sha)
            ? Result::Failed : Result::SavedEverDrive;
    if (destination == AirDropPlayNow) {
        CfRc_PlayInRamSave(game.size, game.crc, game.title, 0);
        return Result::PlayRequested;
    }
    if (CfRc_RamReadBegin()) {
        CfRc_RamRelease();
        return Result::Failed;
    }
    if (destination == AirDropSdCard) return writeToCard(game);
    const auto device = writeToLibrary(game);
    if (destination == AirDropAuto && (device == Result::LibraryFull || device == Result::NoLibrary)) {
        const auto card = writeToCard(game);
        if (device == Result::LibraryFull && card == Result::NoCard) return Result::LibraryFullNoCard;
        return card;
    }
    return device;
}
