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
} AirDropState;

typedef enum {
    AirDropAuto,
    AirDropDevice,
    AirDropSdCard,
    AirDropPlayNow,
    AirDropDestinationCount,
} AirDropDestination;

AirDropState NwAirDrop_State(void);
AirDropDestination NwAirDrop_Destination(void);
const char *NwAirDrop_ResultText(void);
int NwAirDrop_Progress(void);
int NwAirDrop_Active(void);
int NwAirDrop_Start(AirDropDestination destination);
void NwAirDrop_Approve(void);
void NwAirDrop_Cancel(void);
void NwAirDrop_MenuClosed(void);

#ifdef __cplusplus
}
#endif
