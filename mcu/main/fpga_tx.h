#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    kFPGA_TxConsts_BufferSize = 1024,    // [bytes]
} FPGA_TxConsts_t;

void FPGA_TxTask(void *arg);
void FPGA_Tx_Resume(void);
void FPGA_Tx_Pause(void);
void FPGA_Tx_SendAll(void);
void FPGA_Tx_WriteBrightness(void);
void FPGA_Tx_SendSysCtl(void);
void FPGA_Tx_PokeButtons(void);
void FPGA_Tx_WritePaletteStyle(void);
void FPGA_Tx_WriteColorTemp(void);
void FPGA_Tx_WriteBootOpts(uint8_t Opts);   // gbmode1 (FPGA 18.34)
void FPGA_Tx_SetCartWriterDisplay(bool Enabled);
