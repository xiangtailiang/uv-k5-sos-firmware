/* Copyright 2026 Custom RXTX Auto-Reply Ambient Beacon Extension
 * Based on kamilsss655 / DualTachyon UV-K5 firmware (Apache 2.0)
 */

#ifndef APP_RXTX_H
#define APP_RXTX_H

#ifdef ENABLE_RXTX_BEACON

#include <stdbool.h>
#include <stdint.h>
#include "driver/keyboard.h"

extern bool gRxtxActive;

void RXTX_Start(void);
void RXTX_Stop(void);
void RXTX_EndTx(void);
bool RXTX_AllowPowerSave(void);
void RXTX_TimeSlice10ms(void);
void RXTX_ProcessKeys(KEY_Code_t Key, bool bKeyPressed, bool bKeyHeld);

#endif

#endif
