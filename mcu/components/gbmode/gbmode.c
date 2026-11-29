#include "gbmode.h"

#include <string.h>

uint32_t GbMode_Key(uint8_t b4, uint8_t b5, uint8_t b6)
{
    return ((uint32_t)b4 << 16) | ((uint32_t)b5 << 8) | b6;
}

uint8_t GbMode_Opts(GbMode_t Effective, int Logo)
{
    return (uint8_t)((Effective == kGbMode_Gb ? kGbOpt_Gb : 0) | (Logo ? kGbOpt_Logo : 0));
}

int GbModeTable_Get(const GbModeTable_t *T, uint32_t Key, GbMode_t *Own)
{
    for (int i = 0; i < T->N; i++)
        if (T->Key[i] == Key)
        {
            if (Own) *Own = (GbMode_t)T->Mode[i];
            return 1;
        }
    return 0;
}

GbMode_t GbMode_Effective(const GbModeTable_t *T, int HaveKey, uint32_t Key, GbMode_t All)
{
    GbMode_t Own;
    if (HaveKey && GbModeTable_Get(T, Key, &Own)) return Own;
    return All;
}

void GbModeTable_Forget(GbModeTable_t *T, uint32_t Key)
{
    for (int i = 0; i < T->N; i++)
        if (T->Key[i] == Key)
        {
            for (int j = i; j + 1 < T->N; j++) { T->Key[j] = T->Key[j + 1]; T->Mode[j] = T->Mode[j + 1]; }
            T->N--;
            return;
        }
}

void GbModeTable_Set(GbModeTable_t *T, uint32_t Key, GbMode_t Mode)
{
    GbModeTable_Forget(T, Key);
    if (T->N == kGbMode_Slots) T->N--;                    // the oldest goes
    for (int j = T->N; j > 0; j--) { T->Key[j] = T->Key[j - 1]; T->Mode[j] = T->Mode[j - 1]; }
    T->Key[0] = Key & 0xFFFFFF;
    T->Mode[0] = (uint8_t)Mode;
    T->N++;
}

int GbMode_Palette(GbMode_t Effective, int Stored, int StyleDefault, int StyleDmg1, int StyleDmg2, int Hotkey)
{
    if (Hotkey) return Stored;                            // the player held a palette at power on: that one
    if (Effective == kGbMode_Gb) return Stored == StyleDefault ? StyleDmg1 : Stored;
    if (Effective == kGbMode_Gbc) return (Stored == StyleDmg1 || Stored == StyleDmg2) ? StyleDefault : Stored;
    return Stored;
}

GbKind_t GbMode_Kind(uint8_t Flag143)
{
    if (Flag143 & 0x40) return kGbKind_Color;             // $C0 (and any value with bit 6): colour only
    if (Flag143 & 0x80) return kGbKind_Both;
    return kGbKind_Gb;
}

GbAct_t GbMode_OnGame(uint8_t Wanted, uint8_t Applied, uint8_t Flag143)
{
    if (Wanted == Applied) return kGbAct_None;
    if (((Wanted ^ Applied) & kGbOpt_Gb) && GbMode_Kind(Flag143) == kGbKind_Both) return kGbAct_Restart;
    return kGbAct_Resend;
}

size_t GbModeTable_Pack(const GbModeTable_t *T, uint8_t *Out)
{
    memset(Out, 0, kGbMode_PackSize);
    Out[0] = T->N;
    for (int i = 0; i < T->N; i++)
    {
        Out[1 + i * 4] = (uint8_t)(T->Key[i] >> 16);
        Out[2 + i * 4] = (uint8_t)(T->Key[i] >> 8);
        Out[3 + i * 4] = (uint8_t)T->Key[i];
        Out[4 + i * 4] = T->Mode[i];
    }
    return kGbMode_PackSize;
}

int GbModeTable_Unpack(GbModeTable_t *T, const uint8_t *In, size_t Len)
{
    memset(T, 0, sizeof *T);
    if (Len != kGbMode_PackSize || In[0] > kGbMode_Slots) return -1;
    for (int i = 0; i < In[0]; i++)
    {
        if (In[4 + i * 4] >= kGbMode_N) { memset(T, 0, sizeof *T); return -1; }
        T->Key[i] = GbMode_Key(In[1 + i * 4], In[2 + i * 4], In[3 + i * 4]);
        T->Mode[i] = In[4 + i * 4];
    }
    T->N = In[0];
    return 0;
}
