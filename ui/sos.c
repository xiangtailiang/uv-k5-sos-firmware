/* Copyright 2026 Custom SOS Beacon Extension
 * Based on kamilsss655 / DualTachyon UV-K5 firmware (Apache 2.0)
 */

#ifdef ENABLE_SOS_BEACON

#include <string.h>

#include "app/sos.h"
#include "driver/st7565.h"
#include "external/printf/printf.h"
#include "functions.h"
#include "misc.h"
#include "radio.h"
#include "settings.h"
#include "ui/helper.h"
#include "ui/sos.h"

void UI_DisplaySOS(void)
{
	char String[24];

	memset(gFrameBuffer, 0, sizeof(gFrameBuffer));

	// Line 0: Title
	UI_PrintString("SOS BEACON", 2, 127, 0, 8);

	// Line 2: Current TX frequency
	const uint32_t freq = gTxVfo->pTX->Frequency;
	sprintf(String, "%3u.%05u MHz", freq / 100000u, freq % 100000u);
	UI_PrintStringSmall(String, 18, 0, 2);

	// Line 3: Status (TX / RX / Blocked / Countdown)
	if (gSosTransmitting)
	{
		sprintf(String, "TX SOS... #%u", gSosTxCount);
	}
	else if (gSosTxBlocked)
	{
		strcpy(String, "TX BLOCKED! CHK FRQ");
	}
	else if (gCurrentFunction == FUNCTION_RECEIVE || gCurrentFunction == FUNCTION_INCOMING)
	{
		strcpy(String, "RX SIGNAL! (WAIT)");
	}
	else
	{
		const uint16_t secs = (gSosCountdown_500ms + 1u) / 2u;
		sprintf(String, "RX  Next:%3us  #%u", secs, gSosTxCount);
	}
	UI_PrintStringSmall(String, 4, 0, 3);

	// Line 5: Configurable interval & LED state
	sprintf(String, "Int:%3us  LED:%s",
		SOS_GetIntervalSeconds(),
		gEeprom.SOS_LED_ENABLE ? "ON " : "OFF");
	UI_PrintStringSmall(String, 4, 0, 5);

	// Line 6: Compact key hint
	UI_PrintStringSmall("^/v:Int 0/F1:LED EX", 2, 0, 6);

	ST7565_BlitFullScreen();
}

#endif
