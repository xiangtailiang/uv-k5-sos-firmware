/* Copyright 2026 Custom SOS Beacon Extension
 * Based on kamilsss655 / DualTachyon UV-K5 firmware (Apache 2.0)
 */

#ifndef APP_SOS_H
#define APP_SOS_H

#ifdef ENABLE_SOS_BEACON

#include <stdbool.h>
#include <stdint.h>
#include "driver/keyboard.h"

extern bool     gSosActive;
extern bool     gSosTransmitting;
extern bool     gSosTxBlocked;
extern uint16_t gSosCountdown_500ms;
extern uint16_t gSosTxCount;
extern uint8_t  gSosSlotIndex;
extern uint8_t  gSosSlotCount;

uint16_t SOS_GetIntervalSeconds(void);
void     SOS_ApplyFlashlight(void);
void     SOS_Start(void);
void     SOS_Stop(void);
void     SOS_TimeSlice10ms(void);
void     SOS_TimeSlice500ms(void);
void     SOS_ProcessKeys(KEY_Code_t Key, bool bKeyPressed, bool bKeyHeld);

#endif

#endif
