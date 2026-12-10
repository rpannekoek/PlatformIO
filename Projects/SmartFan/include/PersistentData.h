#include <PersistentDataBase.h>
#include "Constants.h"

struct Settings : public WiFiSettingsWithFTP
{
    int ftpSyncEntries;
    uint32_t networkId;
    float fanPowerThreshold;

    Settings() : WiFiSettingsWithFTP(PSTR("SmartFan"))
    {
        addIntegerField(ftpSyncEntries, "FTP sync entries", 0, FAN_LOG_SIZE, 50);
        addHexField(networkId, "Network ID", 0, UINT32_MAX, 8, 0);
        addFloatField(fanPowerThreshold, "Fan power threshold (W)", 1, 2.0f, 20.0f, 10.0f);
    }
};

Settings PersistentData;
