#include "meters.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define SUPPLIES "/sys/class/power_supply"

typedef struct { double now, full, rate; } Charge;

static bool supply_text(const char *root, const char *name, const char *what, char *out, size_t room) {
    char path[600];
    int len = snprintf(path, sizeof path, "%s/%s/%s", root, name, what);
    return len > 0 && (size_t)len < sizeof path && read_text(path, out, room);
}

static bool supply_number(const char *root, const char *name, const char *what, double *out) {
    char text[64];
    return supply_text(root, name, what, text, sizeof text) && sscanf(text, "%lf", out) == 1;
}

static bool charge_of(const char *root, const char *name, Charge *out) {
    *out = (Charge){ 0 };
    if (supply_number(root, name, "energy_now", &out->now) && supply_number(root, name, "energy_full", &out->full)) {
        supply_number(root, name, "power_now", &out->rate);
    } else if (supply_number(root, name, "charge_now", &out->now) && supply_number(root, name, "charge_full", &out->full)) {
        supply_number(root, name, "current_now", &out->rate);
    } else return false;
    out->rate = fabs(out->rate);
    return out->full > 0.0;
}

static bool is_battery(const char *root, const char *name) {
    char text[64];
    double here;
    if (name[0] == '.' || !supply_text(root, name, "type", text, sizeof text) || strncmp(text, "Battery", 7)) return false;
    if (supply_text(root, name, "scope", text, sizeof text) && !strncmp(text, "Device", 6)) return false;
    return !supply_number(root, name, "present", &here) || here > 0.0;
}

void battery_in(const char *root, BatteryReading *out) {
    Charge all = { 0 };
    double levels = 0.0;
    int count = 0, levelled = 0;
    bool charging = false, draining = false, measured = true;
    DIR *supplies = opendir(root);
    for (struct dirent *one; supplies && (one = readdir(supplies));) {
        char status[32];
        double level;
        Charge c;
        if (!is_battery(root, one->d_name)) continue;
        count++;
        if (supply_number(root, one->d_name, "capacity", &level)) {
            levels += level;
            levelled++;
        }
        if (supply_text(root, one->d_name, "status", status, sizeof status)) {
            charging |= !strncmp(status, "Charging", 8);
            draining |= !strncmp(status, "Discharging", 11);
        }
        measured &= charge_of(root, one->d_name, &c);
        all.now += c.now;
        all.full += c.full;
        all.rate += c.rate;
    }
    if (supplies) closedir(supplies);
    *out = (BatteryReading){ .level = NO_READING, .minutes = NO_READING, .missing = !count, .power = draining ? POWER_BATTERY : charging ? POWER_CHARGING : POWER_PLUGGED };
    if (!count) return;
    if (measured && (count > 1 || !levelled)) out->level = (float)(100.0 * all.now / all.full);
    else if (levelled) out->level = (float)(levels / levelled);
    if (out->level > 100.0f) out->level = 100.0f;
    if (!measured || all.rate <= 0.0 || out->power == POWER_PLUGGED) return;
    double left = out->power == POWER_BATTERY ? all.now : all.full - all.now;
    if (left > 0.0) out->minutes = (float)(60.0 * left / all.rate);
}

void battery_read(BatteryReading *out) { battery_in(SUPPLIES, out); }
