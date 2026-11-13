#include <PersistentDataBase.h>

struct Settings : public WiFiSettingsWithFTP
{
    int ftpSyncEntries;
    bool ftpSyncPacketLog;
    int maxHeaderBitErrors;
    int maxManchesterBitErrors;
    float onThreshold;

    Settings() : WiFiSettingsWithFTP("EvoHome")
    {
        addIntegerField(ftpSyncEntries, "FTP sync entries", 0, RAMSES_PACKET_LOG_SIZE);
        addBooleanField(ftpSyncPacketLog, "FTP sync Packet Log", false, 4);
        addIntegerField(maxHeaderBitErrors, "Max header bit errors", 0, 5, 0);
        addIntegerField(maxManchesterBitErrors, "Max manchester bit errors", 0, 10, 1);
        addFloatField(onThreshold, "On threshold", 1, 15, 25, 17.5);
    }
};

Settings PersistentData;
