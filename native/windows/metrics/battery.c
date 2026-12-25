#include <windows.h>
#include <powrprof.h>
#include "battery.h"

#define NOT_KNOWN 255
#define FLAG_CHARGING 8
#define FLAG_NONE 128
#define SECONDS_UNKNOWN ((DWORD)-1)

static void battery_from(const SYSTEM_POWER_STATUS *told, const SYSTEM_BATTERY_STATE *state, BatteryReading *out) {
    *out = (BatteryReading){ .level = NO_READING, .minutes = NO_READING, .missing = 1, .power = POWER_PLUGGED };
    if (told->BatteryFlag == NOT_KNOWN || told->BatteryFlag & FLAG_NONE) return;
    out->missing = 0;
    if (told->BatteryLifePercent <= 100) out->level = (float)told->BatteryLifePercent;
    if (told->BatteryFlag & FLAG_CHARGING) {
        out->power = POWER_CHARGING;
        LONG rate = (LONG)state->Rate;
        if (rate > 0 && state->MaxCapacity > state->RemainingCapacity) out->minutes = 60.0f * (float)(state->MaxCapacity - state->RemainingCapacity) / (float)rate;
    } else if (told->ACLineStatus == 0) {
        out->power = POWER_BATTERY;
        if (told->BatteryLifeTime != SECONDS_UNKNOWN) out->minutes = (float)told->BatteryLifeTime / 60.0f;
    }
}

void battery_read(BatteryReading *out) {
    SYSTEM_POWER_STATUS told;
    SYSTEM_BATTERY_STATE state;
    if (!GetSystemPowerStatus(&told)) told = (SYSTEM_POWER_STATUS){ .BatteryFlag = NOT_KNOWN };
    if (CallNtPowerInformation(SystemBatteryState, NULL, 0, &state, sizeof state)) ZeroMemory(&state, sizeof state);
    battery_from(&told, &state, out);
}
