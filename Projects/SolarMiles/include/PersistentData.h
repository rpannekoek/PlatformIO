#include <PersistentDataBase.h>
#include "Constants.h"
#include "SerialUtils.h"

struct RegisteredDevice
{
    uint64_t serial;
    char name[MAX_DEVICE_NAME_LENGTH];

    void copy(const RegisteredDevice& other)
    {
        serial = other.serial;
        strncpy(name, other.name, MAX_DEVICE_NAME_LENGTH);
    }
};

struct Settings : public WiFiSettingsWithFTP
{
    char dtuSerial[16];
    int dtuTxLevel;
    int ftpSyncEntries;
    size_t registeredInvertersCount;
    RegisteredDevice registeredInverters[MAX_REGISTERED_INVERTERS];
    bool enableFritzSmartHome;
    char smartThingsPAT[48];
    int powerThreshold;
    int idleDelay;
    char p1MonitorHost[32]; // Not needed anymore (can be discovered)
    uint8_t inverterPhase[MAX_REGISTERED_INVERTERS];
    char onectaClientID[32];
    char onectaClientSecret[96];
    char onectaRefreshToken[256];
    size_t registeredEnergySocketsCount;
    RegisteredDevice registeredEnergySockets[MAX_REGISTERED_ENERGY_SOCKETS];

    Settings() : WiFiSettingsWithFTP(
        PSTR("SolarMiles"),
        sizeof(registeredInvertersCount) + sizeof(registeredInverters) + sizeof(inverterPhase) +
        sizeof(registeredEnergySocketsCount) + sizeof(registeredEnergySockets))
    {
        addStringField(dtuSerial, sizeof(dtuSerial), "DTU serial#", DEFAULT_DTU_SERIAL);
        addIntegerField(dtuTxLevel, "DTU Tx Level", RF24_PA_MIN, RF24_PA_MAX, RF24_PA_MAX);
        addIntegerField(ftpSyncEntries, "FTP sync entries", 0, POWER_LOG_SIZE);
        addBooleanField(enableFritzSmartHome, "Fritz! SmartHome", false, 4);
        addStringField(smartThingsPAT, sizeof(smartThingsPAT), "SmartThings PAT");
        addIntegerField(powerThreshold, "Power threshold", 0, 100, 5);
        addTimeSpanField(idleDelay, "Idle delay", 0, 3600, 5 * 60);
        addStringField(p1MonitorHost, sizeof(p1MonitorHost), "P1 Monitor");
        addStringField(onectaClientID, sizeof(onectaClientID), "Onecta Client ID");
        addStringField(onectaClientSecret, sizeof(onectaClientSecret), "Onecta Secret");
        addStringField(onectaRefreshToken, sizeof(onectaRefreshToken), "Onecta Refresh");
    }

    void initialize() override
    {
        WiFiSettingsWithFTP::initialize();
        registeredInvertersCount = 0;
        registeredEnergySocketsCount = 0;
        memset(inverterPhase, 0, sizeof(inverterPhase));
    }

    void validate() override
    {
        WiFiSettingsWithFTP::validate();
        if (registeredInvertersCount > MAX_REGISTERED_INVERTERS)
            registeredInvertersCount = 0;
        if (registeredEnergySocketsCount > MAX_REGISTERED_ENERGY_SOCKETS)
            registeredEnergySocketsCount = 0;
        if (parseSerial(dtuSerial) == 0)
            strcpy(dtuSerial, DEFAULT_DTU_SERIAL);
    }

    int getRegisteredInverter(uint64_t serial)
    {
        for (int i = 0; i < registeredInvertersCount; i++)
            if (registeredInverters[i].serial == serial)
                return i;
        return -1;
    }

    int getRegisteredEnergySocket(uint64_t serial)
    {
        for (int i = 0; i < registeredEnergySocketsCount; i++)
            if (registeredEnergySockets[i].serial == serial)
                return i;
        return -1;
    }

    void removeRegisteredEnergySocket(int index)
    {
        if (index < 0 || index >= registeredEnergySocketsCount)
            return;

        if (index < --registeredEnergySocketsCount)
        {
            for (int i = index; i < registeredEnergySocketsCount; i++)
                registeredEnergySockets[i].copy(registeredEnergySockets[i + 1]);
        }
    }
};

Settings PersistentData;
