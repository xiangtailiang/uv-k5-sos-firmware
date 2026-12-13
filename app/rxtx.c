/* Copyright 2026 Custom RXTX Auto-Reply Ambient Beacon Extension
 * Based on kamilsss655 / DualTachyon UV-K5 firmware (Apache 2.0)
 *
 * Manual-entry auto-reply ambient audio beacon (status bar: RXTX).
 * Entry: Short-press F, then long-press 8 on main screen.
 * Exit:  Press EXIT.
 *
 * When armed on the current VFO/channel, receiving a matching signal
 * (same frequency + matching RX CTCSS/DCS if configured) for >= 400ms
 * triggers an automatic microphone TX reply once the caller releases PTT
 * (+ 400ms turnaround delay). Target speaker, Roger beep, and auto-backlight
 * are suppressed while armed.
 */

#ifdef ENABLE_RXTX_BEACON

#include "app/rxtx.h"
#include "app/app.h"
#include "app/chFrScanner.h"
#ifdef ENABLE_FMRADIO
	#include "app/fm.h"
#endif
#ifdef ENABLE_SOS_BEACON
	#include "app/sos.h"
#endif
#include "audio.h"
#include "driver/bk4819.h"
#include "driver/system.h"
#include "frequencies.h"
#include "functions.h"
#include "helper/battery.h"
#include "misc.h"
#include "radio.h"
#include "settings.h"
#include "ui/inputbox.h"
#include "ui/ui.h"

#define RXTX_DEBOUNCE_10MS     40u    // 400ms valid RX required to trigger
#define RXTX_MAX_WAIT_10MS     1000u  // 10s max wait for caller to unkey
#define RXTX_TURNAROUND_10MS   40u    // 400ms delay after caller unkeys
#define RXTX_COOLDOWN_10MS     150u   // 1.5s quiet cooldown after TX

typedef enum {
	RXTX_STATE_IDLE = 0,
	RXTX_STATE_TRIGGER_CHECK,
	RXTX_STATE_WAIT_CLEAR,
	RXTX_STATE_TURNAROUND,
	RXTX_STATE_TX,
	RXTX_STATE_COOLDOWN
} RXTX_State_t;

bool gRxtxActive = false;

static RXTX_State_t rxtxState        = RXTX_STATE_IDLE;
static uint16_t     rxtxTimer10ms    = 0;
static uint16_t     rxtxTxLeft10ms   = 0;

// Saved radio states restored cleanly upon exit
static uint8_t savedDualWatch = DUAL_WATCH_OFF;
static uint8_t savedCrossBand = CROSS_BAND_OFF;
#ifdef ENABLE_VOX
static bool    savedVoxSwitch = false;
#endif

static uint16_t RXTX_GetTxDurationSeconds(void)
{
	switch (gEeprom.RXTX_TX_TIME)
	{
		case 0:  return 10u;
		case 1:  return 15u;
		case 2:  return 30u;
		case 3:  return 60u;
		default: return 0u; // Follow system TOT
	}
}

static VfoState_t RXTX_CheckTxAllowed(void)
{
	const VFO_Info_t *pVfo = gTxVfo;

	#ifndef ENABLE_TX_WHEN_AM
		if (pVfo->Modulation != MODULATION_FM)
			return VFO_STATE_TX_DISABLE;
	#endif

	if (gSerialConfigCountDown_500ms > 0 || gEeprom.RX_OFFSET != 0)
		return VFO_STATE_TX_DISABLE;

	if (TX_freq_check(pVfo->pTX->Frequency) != 0)
		return VFO_STATE_TX_DISABLE;

	if (gBatteryDisplayLevel == 0)
		return VFO_STATE_BAT_LOW;

	if (gBatteryDisplayLevel > 6)
		return VFO_STATE_VOLTAGE_HIGH;

	return VFO_STATE_NORMAL;
}

bool RXTX_AllowPowerSave(void)
{
	return !gRxtxActive || (rxtxState == RXTX_STATE_IDLE);
}

static void RXTX_BeginTx(void)
{
	if (gCurrentFunction == FUNCTION_POWER_SAVE)
		FUNCTION_Select(FUNCTION_FOREGROUND);

	if (RXTX_CheckTxAllowed() != VFO_STATE_NORMAL)
	{
		rxtxState     = RXTX_STATE_COOLDOWN;
		rxtxTimer10ms = RXTX_COOLDOWN_10MS;
		return;
	}

	gMuteMic = false;
	RADIO_PrepareTX();

	if (gCurrentFunction != FUNCTION_TRANSMIT)
	{
		rxtxState     = RXTX_STATE_COOLDOWN;
		rxtxTimer10ms = RXTX_COOLDOWN_10MS;
		return;
	}

	const uint16_t txSecs = RXTX_GetTxDurationSeconds();
	if (txSecs > 0)
	{
		rxtxTxLeft10ms          = txSecs * 100u;
		gTxTimerCountdown_500ms = (txSecs * 2u) + 4u; // +2s safety watchdog
	}
	else
	{
		// Follow system TOT configured by RADIO_PrepareTX()
		rxtxTxLeft10ms = 0;
	}

	rxtxState      = RXTX_STATE_TX;
	gUpdateDisplay = true;
	gUpdateStatus  = true;
}

void RXTX_EndTx(void)
{
	if (gCurrentFunction == FUNCTION_TRANSMIT)
	{
		// Silent TX teardown: mute TX, send CxCSS tail (no Roger beep / DTMF), return to RX
		BK4819_ExitDTMF_TX(true);
		RADIO_EnableCxCSS();
		BK4819_SetupPowerAmplifier(0, 0);
		BK4819_ToggleGpioOut(BK4819_GPIO1_PIN29_PA_ENABLE, false);
		BK4819_ToggleGpioOut(BK4819_GPIO5_PIN1_RED, false);
		SYSTEM_DelayMs(5);

		RADIO_SetupRegisters(true);
	}

	gFlagEndTransmission = false;
	gTxTimeoutReached    = false;
	rxtxTxLeft10ms       = 0;

	if (gRxtxActive)
	{
		rxtxState     = RXTX_STATE_COOLDOWN;
		rxtxTimer10ms = RXTX_COOLDOWN_10MS;
	}

	gUpdateDisplay = true;
	gUpdateStatus  = true;
}

void RXTX_Start(void)
{
	if (gRxtxActive)
		return;

	#ifdef ENABLE_SOS_BEACON
		if (gSosActive)
			return;
	#endif

	#ifdef ENABLE_FMRADIO
		if (gFmRadioMode)
			FM_TurnOff();
	#endif

	if (gScanStateDir != SCAN_OFF)
		CHFRSCANNER_Stop();

	gMonitor        = false;
	gWasFKeyPressed = false;
	gInputBoxIndex  = 0;

	// Validate TX eligibility on the current main VFO before arming
	const VfoState_t txState = RXTX_CheckTxAllowed();
	if (txState != VFO_STATE_NORMAL)
	{
		RADIO_SetVfoState(txState);
		gBeepToPlay   = BEEP_500HZ_60MS_DOUBLE_BEEP_OPTIONAL;
		gUpdateStatus = true;
		return;
	}

	// Backup and temporarily isolate conflicting modes (do not persist to EEPROM)
	savedDualWatch = gEeprom.DUAL_WATCH;
	savedCrossBand = gEeprom.CROSS_BAND_RX_TX;
	#ifdef ENABLE_VOX
		savedVoxSwitch     = gEeprom.VOX_SWITCH;
		gEeprom.VOX_SWITCH = false;
	#endif

	gEeprom.DUAL_WATCH       = DUAL_WATCH_OFF;
	gEeprom.CROSS_BAND_RX_TX = CROSS_BAND_OFF;
	gEeprom.RX_VFO           = gEeprom.TX_VFO;

	gRxtxActive    = true;
	rxtxState      = RXTX_STATE_IDLE;
	rxtxTimer10ms  = 0;
	rxtxTxLeft10ms = 0;

	RADIO_SelectVfos();
	RADIO_SetupRegisters(true);
	AUDIO_AudioPathOff();
	gEnableSpeaker = false;

	gBeepToPlay    = BEEP_1KHZ_60MS_OPTIONAL;
	gUpdateStatus  = true;
	gUpdateDisplay = true;
}

void RXTX_Stop(void)
{
	if (!gRxtxActive)
		return;

	gRxtxActive = false;

	if (gCurrentFunction == FUNCTION_TRANSMIT)
		RXTX_EndTx();

	rxtxState      = RXTX_STATE_IDLE;
	rxtxTimer10ms  = 0;
	rxtxTxLeft10ms = 0;

	// Restore backed-up radio modes
	gEeprom.DUAL_WATCH       = savedDualWatch;
	gEeprom.CROSS_BAND_RX_TX = savedCrossBand;
	#ifdef ENABLE_VOX
		gEeprom.VOX_SWITCH = savedVoxSwitch;
	#endif

	RADIO_SelectVfos();
	RADIO_SetupRegisters(true);

	gUpdateStatus  = true;
	gUpdateDisplay = true;
}

void RXTX_TimeSlice10ms(void)
{
	if (!gRxtxActive)
		return;

	switch (rxtxState)
	{
		case RXTX_STATE_IDLE:
			if (gCurrentFunction == FUNCTION_RECEIVE)
			{
				rxtxState     = RXTX_STATE_TRIGGER_CHECK;
				rxtxTimer10ms = 0;
			}
			break;

		case RXTX_STATE_TRIGGER_CHECK:
			if (gCurrentFunction != FUNCTION_RECEIVE)
			{
				rxtxState = RXTX_STATE_IDLE;
				break;
			}
			if (++rxtxTimer10ms >= RXTX_DEBOUNCE_10MS)
			{
				rxtxState     = RXTX_STATE_WAIT_CLEAR;
				rxtxTimer10ms = 0;
			}
			break;

		case RXTX_STATE_WAIT_CLEAR:
			if (gCurrentFunction != FUNCTION_RECEIVE && gCurrentFunction != FUNCTION_INCOMING)
			{
				rxtxState     = RXTX_STATE_TURNAROUND;
				rxtxTimer10ms = RXTX_TURNAROUND_10MS;
				break;
			}
			if (++rxtxTimer10ms >= RXTX_MAX_WAIT_10MS)
			{
				// Carrier held continuously too long; wait for quiet channel before re-arming
				rxtxState     = RXTX_STATE_COOLDOWN;
				rxtxTimer10ms = RXTX_COOLDOWN_10MS;
			}
			break;

		case RXTX_STATE_TURNAROUND:
			if (gCurrentFunction == FUNCTION_RECEIVE || gCurrentFunction == FUNCTION_INCOMING)
			{
				// Caller keyed again before turnaround elapsed; wait for release
				rxtxState     = RXTX_STATE_WAIT_CLEAR;
				rxtxTimer10ms = 0;
				break;
			}
			if (rxtxTimer10ms > 0)
			{
				rxtxTimer10ms--;
				if (rxtxTimer10ms == 0)
					RXTX_BeginTx();
			}
			break;

		case RXTX_STATE_TX:
			if (gCurrentFunction != FUNCTION_TRANSMIT)
			{
				rxtxState      = RXTX_STATE_COOLDOWN;
				rxtxTimer10ms  = RXTX_COOLDOWN_10MS;
				rxtxTxLeft10ms = 0;
				break;
			}
			if (rxtxTxLeft10ms > 0)
			{
				rxtxTxLeft10ms--;
				if (rxtxTxLeft10ms == 0)
					RXTX_EndTx();
			}
			break;

		case RXTX_STATE_COOLDOWN:
			if (gCurrentFunction == FUNCTION_RECEIVE || gCurrentFunction == FUNCTION_INCOMING)
			{
				// Require continuous quiet channel for cooldown duration
				rxtxTimer10ms = RXTX_COOLDOWN_10MS;
				break;
			}
			if (rxtxTimer10ms > 0)
			{
				rxtxTimer10ms--;
				if (rxtxTimer10ms == 0)
					rxtxState = RXTX_STATE_IDLE;
			}
			break;
	}
}

void RXTX_ProcessKeys(KEY_Code_t Key, bool bKeyPressed, bool bKeyHeld)
{
	if (!bKeyPressed || bKeyHeld)
		return;

	if (Key == KEY_EXIT)
	{
		gBeepToPlay = BEEP_500HZ_60MS_DOUBLE_BEEP_OPTIONAL;
		RXTX_Stop();
	}
}

#endif
