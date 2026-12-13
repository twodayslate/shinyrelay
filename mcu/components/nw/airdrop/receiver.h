#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AirDropIdle,
    AirDropStarting,
    AirDropListening,
    AirDropPending,
    AirDropReceiving,
    AirDropSaving,
    AirDropComplete,
    AirDropFailed,
    AirDropSaveFailed,
    AirDropApproved,
    AirDropConfirmCartridge,
    AirDropWritingCartridge,
    AirDropUnpackingCartridge,
    AirDropCanceling,
} AirDropState;

typedef enum {
    AirDropAuto,
    AirDropDevice,
    AirDropSdCard,
    AirDropPlayNow,
    AirDropCartridge,
    AirDropEverDrive,
    AirDropDestinationCount,
} AirDropDestination;

AirDropState NwAirDrop_State(void);
AirDropDestination NwAirDrop_Destination(void);
const char *NwAirDrop_ResultText(void);
const char *NwAirDrop_CartridgeTitle(void);
int NwAirDrop_Progress(void);
unsigned NwAirDrop_ReceivedBytes(void);
int NwAirDrop_Active(void);
int NwAirDrop_CartridgeSupported(void);
int NwAirDrop_Start(AirDropDestination destination, int local);
int NwAirDrop_Local(void);
const char *NwAirDrop_LocalAddress(void);
const char *NwAirDrop_LocalCode(void);
void NwAirDrop_Approve(void);
void NwAirDrop_ConfirmCartridge(void);
void NwAirDrop_Cancel(void);
void NwAirDrop_MenuClosed(void);

#ifdef __cplusplus
}
#endif
