/* Copyright 2026 Custom SOS Beacon Extension
 * Based on kamilsss655 / DualTachyon UV-K5 firmware (Apache 2.0)
 *
 * Intermittent CW SOS rescue beacon with configurable interval (30/60/120s),
 * configurable synchronized SOS flashlight blinking, and selectable single-freq
 * (CUR, default) or multi-frequency round-robin (MULTI) transmission.
 * Always keeps microphone muted during beacon TX and returns to RX listening
 * on the last transmitted frequency between bursts to protect the PA, maximize
 * battery life, and never miss a rescuer's reply.
 */

#ifdef ENABLE_SOS_BEACON

#include <string.h>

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
#include "frequencies.h"
#include "functions.h"
#include "misc.h"
#include "radio.h"
#include "settings.h"
#include "ui/inputbox.h"
#include "ui/ui.h"

#define SOS_TONE_HZ       800u
#define SOS_DOT_TICKS     10u   // 100ms per Morse dot unit (12 WPM)
#define SOS_REPEATS       2u    // 2x "... --- ..." per TX burst (~5.8s)
#define SOS_MAX_SLOTS     4u

// Built-in VHF/UHF emergency frequencies (10 Hz units, within stock antenna bands)
static const uint32_t sosEmergencyFreqs[] = {
	14500000u, // 145.00000 MHz (VHF 2m FM calling / emergency)
	43850000u, // 438.50000 MHz (UHF 70cm FM calling / emergency)
	40975000u  // 409.75000 MHz (Public walkie-talkie CH1)
};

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
uint8_t  gSosSlotIndex       = 0;
uint8_t  gSosSlotCount       = 1;

static uint8_t  sosStepIndex = 0;
static uint8_t  sosRepeat    = 0;
static uint16_t sosTickLeft  = 0;

// Frequency slots: 0 means "use savedVfo (user's original channel)", >0 is bare FM emergency freq
static uint32_t   sosSlots[SOS_MAX_SLOTS];
static VFO_Info_t savedVfo;
static uint8_t    savedDualWatch = DUAL_WATCH_OFF;
static uint8_t    savedCrossBand = CROSS_BAND_OFF;
#ifdef ENABLE_VOX
static bool       savedVoxSwitch = false;
#endif

static uint32_t SOS_GetSavedTxFreq(void)
{
	return savedVfo.FrequencyReverse
		? savedVfo.freq_config_RX.Frequency
		: savedVfo.freq_config_TX.Frequency;
}

static void SOS_RestoreSavedVfoToRam(void)
{
	*gTxVfo = savedVfo;
	if (gTxVfo->FrequencyReverse)
	{
		gTxVfo->pRX = &gTxVfo->freq_config_TX;
		gTxVfo->pTX = &gTxVfo->freq_config_RX;
	}
	else
	{
		gTxVfo->pRX = &gTxVfo->freq_config_RX;
		gTxVfo->pTX = &gTxVfo->freq_config_TX;
	}
}

static void SOS_TuneEmergencyFreq(uint32_t freq)
{
	gTxVfo->Band                          = FREQUENCY_GetBand(freq);
	gTxVfo->FrequencyReverse              = false;
	gTxVfo->TX_OFFSET_FREQUENCY_DIRECTION = TX_OFFSET_FREQUENCY_DIRECTION_OFF;
	gTxVfo->TX_OFFSET_FREQUENCY           = 0;
	gTxVfo->freq_config_RX.Frequency      = freq;
	gTxVfo->freq_config_TX.Frequency      = freq;
	gTxVfo->freq_config_RX.CodeType       = CODE_TYPE_OFF;
	gTxVfo->freq_config_TX.CodeType       = CODE_TYPE_OFF;
	gTxVfo->pRX                           = &gTxVfo->freq_config_RX;
	gTxVfo->pTX                           = &gTxVfo->freq_config_TX;
	gTxVfo->Modulation                    = MODULATION_FM;
	gTxVfo->CHANNEL_BANDWIDTH             = BANDWIDTH_WIDE;
	gTxVfo->SCRAMBLING_TYPE               = 0;
	gTxVfo->OUTPUT_POWER                  = savedVfo.OUTPUT_POWER;
	RADIO_ConfigureSquelchAndOutputPower(gTxVfo);
}

static void SOS_ApplyCurrentSlot(void)
{
	const uint32_t slotFreq = sosSlots[gSosSlotIndex];

	if (slotFreq == 0u)
		SOS_RestoreSavedVfoToRam();
	else
		SOS_TuneEmergencyFreq(slotFreq);

	RADIO_SelectVfos();
	RADIO_SetupRegisters(true);
}

static void SOS_BuildSlotList(void)
{
	uint8_t count = 0;
	const uint32_t origTxFreq = SOS_GetSavedTxFreq();

	if (!gEeprom.SOS_MULTI_FREQ)
	{
		sosSlots[0]   = 0u;
		gSosSlotCount = 1u;
		gSosSlotIndex = 0u;
		return;
	}

	// Include user's current channel first if it is TX-capable
	bool origCanTx = (TX_freq_check(origTxFreq) == 0);
	#ifndef ENABLE_TX_WHEN_AM
		if (savedVfo.Modulation != MODULATION_FM)
			origCanTx = false;
	#endif

	if (origCanTx)
		sosSlots[count++] = 0u;

	for (uint8_t i = 0; i < ARRAY_SIZE(sosEmergencyFreqs) && count < SOS_MAX_SLOTS; i++)
	{
		const uint32_t f = sosEmergencyFreqs[i];
		if (origCanTx && f == origTxFreq)
			continue; // deduplicate against current channel
		if (TX_freq_check(f) != 0)
			continue; // respect F_LOCK
		sosSlots[count++] = f;
	}

	if (count == 0u)
	{
		sosSlots[0] = 0u;
		count       = 1u;
	}

	gSosSlotCount = count;
	if (gSosSlotIndex >= gSosSlotCount)
		gSosSlotIndex = 0u;
}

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

	// Stay on the frequency we just transmitted on so we hear any rescuer reply
	// (If user switched to CUR mid-burst, restore Slot 0 now)
	if (!gEeprom.SOS_MULTI_FREQ && gSosSlotIndex != 0u)
	{
		gSosSlotIndex = 0u;
		SOS_ApplyCurrentSlot();
	}
	else
	{
		RADIO_SetupRegisters(true);
		FUNCTION_Select(FUNCTION_FOREGROUND);
	}

	gSosCountdown_500ms = SOS_GetIntervalSeconds() * 2u;
	gUpdateDisplay      = true;
	gUpdateStatus       = true;
}

static void SOS_BeginTxBurst(void)
{
	// Never transmit on top of an incoming signal from rescuers (and stay on their frequency)
	if (gCurrentFunction == FUNCTION_RECEIVE || gCurrentFunction == FUNCTION_INCOMING)
	{
		gSosCountdown_500ms = 2u; // retry in 1s once channel clears
		return;
	}

	// Round-robin: after the first burst, advance to the next frequency slot right before TX
	if (gSosTxCount > 0u && gSosSlotCount > 1u)
	{
		gSosSlotIndex = (gSosSlotIndex + 1u) % gSosSlotCount;
		SOS_ApplyCurrentSlot();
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

static void SOS_StopInternal(bool keepCurrentEmergencyFreq)
{
	if (!gSosActive)
		return;

	if (gSosTransmitting)
		SOS_EndTxBurst();

	const uint32_t activeSlotFreq = sosSlots[gSosSlotIndex];

	gSosActive          = false;
	gSosTxBlocked       = false;
	gSosCountdown_500ms = 0;

	gFlashLightState = FLASHLIGHT_OFF;
	GPIO_ClearBit(&GPIOC->DATA, GPIOC_PIN_FLASHLIGHT);

	// Restore backed-up radio modes
	gEeprom.DUAL_WATCH       = savedDualWatch;
	gEeprom.CROSS_BAND_RX_TX = savedCrossBand;
	#ifdef ENABLE_VOX
		gEeprom.VOX_SWITCH = savedVoxSwitch;
	#endif

	if (keepCurrentEmergencyFreq && activeSlotFreq != 0u)
	{
		// User pressed PTT while on a built-in emergency frequency (e.g. rescuer replied):
		// switch main VFO into VFO mode on that frequency without touching any saved MR channel.
		const uint8_t vfo      = gEeprom.TX_VFO;
		const uint8_t freqChan = FREQ_CHANNEL_FIRST + FREQUENCY_GetBand(activeSlotFreq);

		gEeprom.ScreenChannel[vfo] = freqChan;
		gEeprom.FreqChannel[vfo]   = freqChan;
		gTxVfo->CHANNEL_SAVE       = freqChan;
		SOS_TuneEmergencyFreq(activeSlotFreq);
	}
	else
	{
		SOS_RestoreSavedVfoToRam();
	}

	RADIO_SelectVfos();
	RADIO_SetupRegisters(true);

	GUI_SelectNextDisplay(DISPLAY_MAIN);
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

	// Backup current VFO & conflicting modes so exit restores cleanly
	savedVfo       = *gTxVfo;
	savedDualWatch = gEeprom.DUAL_WATCH;
	savedCrossBand = gEeprom.CROSS_BAND_RX_TX;
	#ifdef ENABLE_VOX
		savedVoxSwitch     = gEeprom.VOX_SWITCH;
		gEeprom.VOX_SWITCH = false;
	#endif

	gEeprom.DUAL_WATCH       = DUAL_WATCH_OFF;
	gEeprom.CROSS_BAND_RX_TX = CROSS_BAND_OFF;
	gEeprom.RX_VFO           = gEeprom.TX_VFO;

	gSosActive          = true;
	gSosTransmitting    = false;
	gSosTxBlocked       = false;
	gSosTxCount         = 0;
	gSosSlotIndex       = 0;
	gSosCountdown_500ms = 4u; // 2-second grace period before first burst

	SOS_BuildSlotList();
	SOS_ApplyCurrentSlot();
	SOS_ApplyFlashlight();

	gBeepToPlay = BEEP_1KHZ_60MS_OPTIONAL;
	GUI_SelectNextDisplay(DISPLAY_SOS);
}

void SOS_Stop(void)
{
	SOS_StopInternal(false);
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

static void SOS_SaveSettings(void)
{
	gEeprom.DUAL_WATCH       = savedDualWatch;
	gEeprom.CROSS_BAND_RX_TX = savedCrossBand;
	#ifdef ENABLE_VOX
		gEeprom.VOX_SWITCH = savedVoxSwitch;
	#endif

	SETTINGS_SaveSettings();

	gEeprom.DUAL_WATCH       = DUAL_WATCH_OFF;
	gEeprom.CROSS_BAND_RX_TX = CROSS_BAND_OFF;
	#ifdef ENABLE_VOX
		gEeprom.VOX_SWITCH = false;
	#endif
}

void SOS_ProcessKeys(KEY_Code_t Key, bool bKeyPressed, bool bKeyHeld)
{
	if (!bKeyPressed || bKeyHeld)
		return;

	switch (Key)
	{
		case KEY_EXIT:
			gBeepToPlay = BEEP_500HZ_60MS_DOUBLE_BEEP_OPTIONAL;
			SOS_StopInternal(false);
			break;

		case KEY_PTT:
			gPttWasPressed = true;
			gBeepToPlay    = BEEP_500HZ_60MS_DOUBLE_BEEP_OPTIONAL;
			SOS_StopInternal(true);
			break;

		case KEY_0:
		case KEY_SIDE1:
			gEeprom.SOS_LED_ENABLE = !gEeprom.SOS_LED_ENABLE;
			SOS_ApplyFlashlight();
			SOS_SaveSettings();
			gBeepToPlay    = BEEP_1KHZ_60MS_OPTIONAL;
			gUpdateDisplay = true;
			break;

		case KEY_STAR:
			gEeprom.SOS_MULTI_FREQ = !gEeprom.SOS_MULTI_FREQ;
			gSosSlotIndex          = 0u;
			SOS_BuildSlotList();
			if (!gSosTransmitting)
				SOS_ApplyCurrentSlot();
			SOS_SaveSettings();
			gBeepToPlay    = BEEP_1KHZ_60MS_OPTIONAL;
			gUpdateDisplay = true;
			break;

		case KEY_UP:
			gEeprom.SOS_INTERVAL = (gEeprom.SOS_INTERVAL + 1u) % 3u;
			if (!gSosTransmitting)
				gSosCountdown_500ms = SOS_GetIntervalSeconds() * 2u;
			SOS_SaveSettings();
			gBeepToPlay    = BEEP_1KHZ_60MS_OPTIONAL;
			gUpdateDisplay = true;
			break;

		case KEY_DOWN:
			gEeprom.SOS_INTERVAL = (gEeprom.SOS_INTERVAL + 2u) % 3u;
			if (!gSosTransmitting)
				gSosCountdown_500ms = SOS_GetIntervalSeconds() * 2u;
			SOS_SaveSettings();
			gBeepToPlay    = BEEP_1KHZ_60MS_OPTIONAL;
			gUpdateDisplay = true;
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
