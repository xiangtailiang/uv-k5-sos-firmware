/* Copyright 2026 Custom SOS Beacon Extension
 * Based on kamilsss655 / DualTachyon UV-K5 firmware (Apache 2.0)
 *
 * Intermittent CW SOS rescue beacon with configurable interval (30/60/120s)
 * and configurable synchronized SOS flashlight blinking.
 * Always keeps microphone muted during beacon TX and returns to RX listening
 * between bursts to protect the PA, maximize battery life, and hear rescuers.
 */

#ifdef ENABLE_SOS_BEACON

#include "app/sos.h"
#include "app/app.h"
#include "app/chFrScanner.h"
#ifdef ENABLE_FMRADIO
	#include "app/fm.h"
#endif
#include "audio.h"
#include "bsp/dp32g030/gpio.h"
#include "driver/backlight.h"
#include "driver/bk4819.h"
#include "driver/gpio.h"
#include "driver/system.h"
#include "functions.h"
#include "misc.h"
#include "radio.h"
#include "settings.h"
#include "ui/inputbox.h"
#include "ui/ui.h"

#define SOS_TONE_HZ       800u
#define SOS_DOT_TICKS     10u   // 100ms per Morse dot unit (12 WPM)
#define SOS_REPEATS       2u    // 2x "... --- ..." per TX burst (~5.8s)

// Single "SOS" pattern in dot units (even indices = tone ON, odd indices = tone OFF)
// S: . . . (1,1,1,1,1) + gap(3) + O: - - - (3,1,3,1,3) + gap(3) + S: . . . (1,1,1,1,1)
static const uint8_t sosPatternUnits[] = {
	1, 1, 1, 1, 1, 3,
	3, 1, 3, 1, 3, 3,
	1, 1, 1, 1, 1
};

bool     gSosActive          = false;
bool     gSosTransmitting    = false;
bool     gSosTxBlocked       = false;
uint16_t gSosCountdown_500ms = 0;
uint16_t gSosTxCount         = 0;

static uint8_t  sosStepIndex = 0;
static uint8_t  sosRepeat    = 0;
static uint16_t sosTickLeft  = 0;

uint16_t SOS_GetIntervalSeconds(void)
{
	switch (gEeprom.SOS_INTERVAL)
	{
		case 0:  return 30u;
		case 2:  return 120u;
		default: return 60u;
	}
}

void SOS_ApplyFlashlight(void)
{
	if (gSosActive && gEeprom.SOS_LED_ENABLE)
	{
		gFlashLightState = FLASHLIGHT_SOS;
	}
	else
	{
		gFlashLightState = FLASHLIGHT_OFF;
		GPIO_ClearBit(&GPIOC->DATA, GPIOC_PIN_FLASHLIGHT);
	}
}

static void SOS_EndTxBurst(void)
{
	if (!gSosTransmitting)
		return;

	gSosTransmitting = false;

	BK4819_EnterTxMute();
	BK4819_WriteRegister(BK4819_REG_70, 0x0000);
	BK4819_WriteRegister(BK4819_REG_30, 0xC1FE);
	BK4819_ExitTxMute();

	gMuteMic = false;

	RADIO_EnableCxCSS();
	BK4819_SetupPowerAmplifier(0, 0);
	BK4819_ToggleGpioOut(BK4819_GPIO1_PIN29_PA_ENABLE, false);
	BK4819_ToggleGpioOut(BK4819_GPIO5_PIN1_RED, false);

	SYSTEM_DelayMs(5);

	RADIO_SetupRegisters(true);
	FUNCTION_Select(FUNCTION_FOREGROUND);

	gSosCountdown_500ms = SOS_GetIntervalSeconds() * 2u;
	gUpdateDisplay      = true;
	gUpdateStatus       = true;
}

static void SOS_BeginTxBurst(void)
{
	// Never transmit on top of an incoming signal from rescuers
	if (gCurrentFunction == FUNCTION_RECEIVE || gCurrentFunction == FUNCTION_INCOMING)
	{
		gSosCountdown_500ms = 2u; // retry in 1s once channel clears
		return;
	}

	gMuteMic = true;
	RADIO_PrepareTX();

	if (gCurrentFunction != FUNCTION_TRANSMIT)
	{
		// TX was rejected (TX disabled on this freq, AM mode, RX offset, or low battery)
		gMuteMic            = false;
		gSosTxBlocked       = true;
		gSosCountdown_500ms = SOS_GetIntervalSeconds() * 2u;
		gUpdateDisplay      = true;
		return;
	}

	gSosTxBlocked    = false;
	gSosTransmitting = true;
	gSosTxCount++;

	BK4819_DisableScramble();
	BK4819_TransmitTone(false, SOS_TONE_HZ);

	sosStepIndex = 0;
	sosRepeat    = 0;
	sosTickLeft  = (uint16_t)sosPatternUnits[0] * SOS_DOT_TICKS;
	// Tone is already unmuted by BK4819_TransmitTone (step 0 is tone ON)

	gUpdateDisplay = true;
	gUpdateStatus  = true;
}

void SOS_Start(void)
{
	#ifdef ENABLE_FMRADIO
		if (gFmRadioMode)
			FM_TurnOff();
	#endif

	if (gScanStateDir != SCAN_OFF)
		CHFRSCANNER_Stop();

	gMonitor        = false;
	gWasFKeyPressed = false;
	gInputBoxIndex  = 0;

	gSosActive          = true;
	gSosTransmitting    = false;
	gSosTxBlocked       = false;
	gSosTxCount         = 0;
	gSosCountdown_500ms = 4u; // 2-second grace period before first burst

	SOS_ApplyFlashlight();

	gBeepToPlay = BEEP_1KHZ_60MS_OPTIONAL;
	GUI_SelectNextDisplay(DISPLAY_SOS);
}

void SOS_Stop(void)
{
	if (!gSosActive)
		return;

	if (gSosTransmitting)
		SOS_EndTxBurst();

	gSosActive          = false;
	gSosTxBlocked       = false;
	gSosCountdown_500ms = 0;

	gFlashLightState = FLASHLIGHT_OFF;
	GPIO_ClearBit(&GPIOC->DATA, GPIOC_PIN_FLASHLIGHT);

	GUI_SelectNextDisplay(DISPLAY_MAIN);
}

void SOS_TimeSlice10ms(void)
{
	if (!gSosActive || !gSosTransmitting)
		return;

	// Safety guard: if TX was ended externally (e.g., TOT), clean up cleanly
	if (gCurrentFunction != FUNCTION_TRANSMIT)
	{
		gSosTransmitting    = false;
		gMuteMic            = false;
		gSosCountdown_500ms = SOS_GetIntervalSeconds() * 2u;
		gUpdateDisplay      = true;
		return;
	}

	if (sosTickLeft > 0)
	{
		sosTickLeft--;
		return;
	}

	sosStepIndex++;

	if (sosStepIndex < ARRAY_SIZE(sosPatternUnits))
	{
		if ((sosStepIndex & 1u) == 0)
			BK4819_ExitTxMute();   // dot/dash ON
		else
			BK4819_EnterTxMute();  // inter-element gap OFF

		sosTickLeft = (uint16_t)sosPatternUnits[sosStepIndex] * SOS_DOT_TICKS;
		return;
	}

	// Finished one "SOS" word
	if (sosStepIndex == ARRAY_SIZE(sosPatternUnits))
	{
		BK4819_EnterTxMute();
		sosRepeat++;
		if (sosRepeat < SOS_REPEATS)
		{
			// Word gap (6 dot units = 600ms) before next "SOS"
			sosTickLeft = 6u * SOS_DOT_TICKS;
			return;
		}
	}
	else
	{
		// Word gap finished -> start next "SOS" repetition
		sosStepIndex = 0;
		BK4819_ExitTxMute();
		sosTickLeft = (uint16_t)sosPatternUnits[0] * SOS_DOT_TICKS;
		return;
	}

	// All repetitions complete -> return to RX listening
	SOS_EndTxBurst();
}

void SOS_TimeSlice500ms(void)
{
	if (!gSosActive)
		return;

	if (gSosTransmitting)
		return;

	if (gSosCountdown_500ms > 0)
	{
		gSosCountdown_500ms--;
		if (gSosCountdown_500ms == 0)
		{
			SOS_BeginTxBurst();
			return;
		}
		// Refresh countdown display once per second
		if ((gSosCountdown_500ms & 1u) == 0)
			gUpdateDisplay = true;
	}
}

void SOS_ProcessKeys(KEY_Code_t Key, bool bKeyPressed, bool bKeyHeld)
{
	if (!bKeyPressed || bKeyHeld)
		return;

	switch (Key)
	{
		case KEY_EXIT:
		case KEY_PTT:
			if (Key == KEY_PTT)
				gPttWasPressed = true;
			gBeepToPlay = BEEP_500HZ_60MS_DOUBLE_BEEP_OPTIONAL;
			SOS_Stop();
			break;

		case KEY_0:
		case KEY_SIDE1:
			gEeprom.SOS_LED_ENABLE = !gEeprom.SOS_LED_ENABLE;
			SOS_ApplyFlashlight();
			gRequestSaveSettings = true;
			gBeepToPlay          = BEEP_1KHZ_60MS_OPTIONAL;
			gUpdateDisplay       = true;
			break;

		case KEY_UP:
			gEeprom.SOS_INTERVAL = (gEeprom.SOS_INTERVAL + 1u) % 3u;
			if (!gSosTransmitting)
				gSosCountdown_500ms = SOS_GetIntervalSeconds() * 2u;
			gRequestSaveSettings = true;
			gBeepToPlay          = BEEP_1KHZ_60MS_OPTIONAL;
			gUpdateDisplay       = true;
			break;

		case KEY_DOWN:
			gEeprom.SOS_INTERVAL = (gEeprom.SOS_INTERVAL + 2u) % 3u;
			if (!gSosTransmitting)
				gSosCountdown_500ms = SOS_GetIntervalSeconds() * 2u;
			gRequestSaveSettings = true;
			gBeepToPlay          = BEEP_1KHZ_60MS_OPTIONAL;
			gUpdateDisplay       = true;
			break;

		case KEY_MENU:
			// Trigger an immediate SOS burst (helpful for testing)
			if (!gSosTransmitting)
			{
				gSosCountdown_500ms = 1u;
				gBeepToPlay         = BEEP_1KHZ_60MS_OPTIONAL;
				gUpdateDisplay      = true;
			}
			break;

		default:
			break;
	}
}

#endif
