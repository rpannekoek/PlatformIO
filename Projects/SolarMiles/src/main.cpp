#include <Arduino.h>
#include <Hoymiles.h>
#include <WiFiFTP.h>
#include <TimeUtils.h>
#include <Tracer.h>
#include <WiFiStateMachine.h>
#include <HtmlWriter.h>
#include <Navigation.h>
#include <HomeWizardDiscovery.h>
#include <algorithm>
#include "Constants.h"
#include "PersistentData.h"
#include "EnergyLog.h"
#include "PowerLog.h"
#include "SmartHome.h"
#include "P1Monitor.h"

enum FileId
{
    Logo,
    Styles,
    HomeIcon,
    GraphIcon,
    LogFileIcon,
    SettingsIcon,
    UploadIcon,
    ElectricityIcon,
    BinaryIcon,
    _LastFile
};

const char* Files[] =
{
    "Logo.png",
    "styles.css",
    "Home.svg",
    "Graph.svg",
    "LogFile.svg",
    "Settings.svg",
    "Upload.svg",
    "Electricity.svg",
    "Binary.svg"
};

const char* Timeframes[] = 
{
    "today",
    "day",
    "week",
    "month"
};

#ifdef USE_SIMPLE_LED
SimpleLED BuiltinLED(LED_BUILTIN, true);
#else
RGBLED BuiltinLED(LED_BUILTIN);
#endif

ESPWebServer WebServer(80); // Default HTTP port
WiFiNTP TimeServer;
WiFiFTPClient FTPClient(FTP_TIMEOUT_MS);
StringBuilder HttpResponse(HTTP_RESPONSE_BUFFER_SIZE);
HtmlWriter Html(HttpResponse, Files[Logo], Files[Styles]);
StringLog EventLog(MAX_EVENT_LOG_SIZE, 96);
WiFiStateMachine WiFiSM(BuiltinLED, TimeServer, WebServer, EventLog);
Navigation Nav;
SPIClass NRFSPI;
SmartHomeClass SmartHome(WiFiSM, SMARTHOME_ENERGY_LOG_SIZE);
P1MonitorClass P1Monitor(WiFiSM, P1_LOG_SIZE);
HomeWizardDiscovery HomeWizard;

StaticLog<PowerLogEntry> PowerLog(POWER_LOG_SIZE);
PowerLogEntry* lastPowerLogEntryPtr = nullptr;
PowerLogEntry newPowerLogEntry;
int powerLogAggregations = 0;
int powerLogEntriesToSync = 0;
bool ftpSyncEnergy = false;

EnergyLog TotalEnergyLog;
std::vector<InverterLog*> InverterLogPtrs;

uint32_t inverterPollInterval = INV_POLL_INTERVAL_ACTIVE;
time_t currentTime = 0;
time_t pollInvertersTime = 0;
time_t lastSolarStart = 0;
time_t syncFTPTime = 0;
time_t lastFTPSyncTime = 0;

uint32_t loopCount = 0;
uint32_t startMillis = 0;
uint32_t lastMillis = 0;
uint32_t maxMillis = 0;

bool addInverter(const char* name, uint64_t serial)
{
    Tracer tracer("addInverter", name);

    auto inverterPtr = Hoymiles.addInverter(name, serial);
    if (inverterPtr == nullptr)
    {
        WiFiSM.logEvent("Adding inverter '%s' (#%s) failed", name, formatSerial(serial));
        return false;
    }
    inverterPtr->setEnablePolling(true);
    inverterPtr->setZeroYieldDayOnMidnight(true);
    inverterPtr->setReachableThreshold(10);

    InverterLogPtrs.push_back(new InverterLog());
    PowerLog.clear();
    return true;
}


void removeInverter(int index)
{
    Tracer tracer("removeInverter", String(index).c_str());

    Hoymiles.removeInverterBySerial(PersistentData.registeredInverters[index].serial);

    if (index < --PersistentData.registeredInvertersCount)
    {
        for (int i = index; i < PersistentData.registeredInvertersCount; i++)
            PersistentData.registeredInverters[i].copy(PersistentData.registeredInverters[i + 1]);
    }

    delete InverterLogPtrs[index];
    InverterLogPtrs.erase(InverterLogPtrs.begin() + index);
    PowerLog.clear();
}

void handleSerialRequest()
{
    Tracer tracer("handleSerialRequest");
    Serial.setTimeout(100);

    String cmd = Serial.readStringUntil('\n');
    cmd.trim();
    Serial.println(cmd);

    if (cmd.startsWith("testF"))
    {
        for (int i = 0; i < POWER_LOG_SIZE; i++)
        {
            newPowerLogEntry.time = currentTime + i * SECONDS_PER_MINUTE;
            newPowerLogEntry.dcPower[0][0] = i;
            newPowerLogEntry.dcPower[0][1] = (POWER_LOG_SIZE - i);
            lastPowerLogEntryPtr = PowerLog.add(&newPowerLogEntry);
        }
        powerLogEntriesToSync = 10;

        if (InverterLogPtrs.size() > 0)
        {
            InverterLog* inverterLogPtr = InverterLogPtrs[0];
            inverterLogPtr->acEnergyLogPtr->init(currentTime);
            inverterLogPtr->dcEnergyLogPtrs.push_back(new EnergyLog(currentTime));
            inverterLogPtr->dcEnergyLogPtrs.push_back(new EnergyLog(currentTime));
            for (int i = 0; i < 20; i++)
            {
                time_t time = currentTime + i * TODAY_LOG_INTERVAL;
                int power1 = i * 10;
                int power2 = (20 - i) * 20;
                TotalEnergyLog.update(time, (power1 + power2));
                inverterLogPtr->acEnergyLogPtr->update(time, power1);
                if (i < 18)
                    inverterLogPtr->dcEnergyLogPtrs[0]->update(time, power1);
                if (i > 1)
                    inverterLogPtr->dcEnergyLogPtrs[1]->update(time, power2);
            }
        }
    }
    else if (cmd.startsWith("ftp"))
    {
        SmartDeviceEnergyLogEntry testLogEntry;
        testLogEntry.devicePtr = SmartHome.devices[0];
        testLogEntry.start = currentTime - SECONDS_PER_HOUR;
        testLogEntry.end = currentTime;
        testLogEntry.maxPower = 666.1;
        testLogEntry.energyDelta = 6.666;
        SmartHome.energyLog.add(&testLogEntry);
        SmartHome.logEntriesToSync = 1;
        syncFTPTime = currentTime;
    }
    else if (cmd.startsWith("wifi"))
    {
        WiFiSM.traceDiag();
        WiFiSM.forceReconnect();
    }
    else if (cmd.startsWith("evt"))
    {
        for (int i = 0; i < MAX_EVENT_LOG_SIZE; i++)
            WiFiSM.logEvent("Test event to fill event log");
    }
    else if (cmd.startsWith("sp"))
    {
        int phase = cmd.substring(2,3).toInt() - 1;
        int power = cmd.substring(4).toInt();
        P1Monitor.solarPower[phase] = power;
        pollInvertersTime = currentTime + SECONDS_PER_HOUR;
        TRACE("P1Monitor.solarPower[%d]=%d W\n", phase, power);
    }
}


void updatePowerLog(int numInverters)
{
    TRACE("updatePowerLog(%d)\n", numInverters);

    newPowerLogEntry.aggregate(powerLogAggregations, numInverters);
    if ((lastPowerLogEntryPtr == nullptr) || !newPowerLogEntry.equals(lastPowerLogEntryPtr, numInverters))
    {
        newPowerLogEntry.time = currentTime;
        lastPowerLogEntryPtr = PowerLog.add(&newPowerLogEntry);
        powerLogEntriesToSync = std::min(powerLogEntriesToSync + 1, POWER_LOG_SIZE);
        if (PersistentData.isFTPEnabled() && (powerLogEntriesToSync == PersistentData.ftpSyncEntries))
            syncFTPTime = currentTime;
    }
    newPowerLogEntry.reset(numInverters);
}


bool pollInverters()
{
    Tracer tracer("pollInverters");

    for (int i = 0; i < 3; i++) P1Monitor.solarPower[i] = 0;

    int numInverters = Hoymiles.getNumInverters();
    bool isAnyInverterReachable = false;
    float totalPower = 0;
    for (int i = 0; i < numInverters; i++)
    {
        auto inverterPtr = Hoymiles.getInverterByPos(i);
        if (inverterPtr == nullptr)
        {
            TRACE("\tHoymiles.getInverterByPos(%d) returned null.\n", i);
            continue;
        }
        StatisticsParser* inverterStatsPtr = inverterPtr->Statistics();
        InverterLog* inverterLogPtr = InverterLogPtrs[i];
        TRACE("Inverter '%s':\n", inverterPtr->name());

        if (inverterPtr->isReachable())
        {
            inverterLogPtr->isReachable = true;
            isAnyInverterReachable = true;                
        }
        else
        {
            if (inverterLogPtr->isReachable)
            {
                inverterLogPtr->isReachable = false;
                WiFiSM.logEvent("%s is not reachable", inverterPtr->name());
            }
            continue;
        }

        AlarmLogParser* inverterEventLogPtr = inverterPtr->EventLog();
        TRACE(
            "\t%d events in alarm log. Last processed event: %s\n",
            inverterEventLogPtr->getEntryCount(),
            formatTime("%F %H:%M:%S", inverterLogPtr->lastEventTime));
        time_t startOfDay = getStartOfDay(currentTime);
        time_t lastEventTime = 0;
        for (int i = 0; i < inverterEventLogPtr->getEntryCount(); i++)
        {
            AlarmLogEntry_t logEntry;
            inverterEventLogPtr->getLogEntry(i, logEntry);
            time_t startTime = logEntry.StartTime + startOfDay;
            TRACE(
                "\t%s - %u: %s\n",
                formatTime("%F %H:%M:%S", startTime),
                logEntry.MessageId,
                logEntry.Message.c_str());
            if ((startTime > inverterLogPtr->lastEventTime) && (startTime <= currentTime))
            {
                if (logEntry.MessageId == 2)
                    inverterLogPtr->timeCalibrationCount++;
                else
                {
                    WiFiSM.logEvent(
                        "%s @ %s: %s",
                        inverterPtr->name(),
                        formatTime("%H:%M", startTime),
                        logEntry.Message.c_str());
                }
                lastEventTime = std::max(lastEventTime, startTime);
            }
        }
        if (lastEventTime != 0)
            inverterLogPtr->lastEventTime = lastEventTime;

        if (!inverterPtr->isProducing())
        {
            TRACE("\tNot producing.\n");
            continue;
        }

        for (ChannelNum_t channel : inverterStatsPtr->getChannelsByType(TYPE_DC))
        {
            float stringPower = inverterStatsPtr->getChannelFieldValue(TYPE_DC, channel, FLD_PDC);
            TRACE("\tDC channel #%d: %0.1f W\n", channel, stringPower);
            newPowerLogEntry.updateDC(i, channel, stringPower);
            if (inverterLogPtr->dcEnergyLogPtrs.size() <= channel)
            {
                for (int k = inverterLogPtr->dcEnergyLogPtrs.size(); k == channel; k++)
                    inverterLogPtr->dcEnergyLogPtrs.push_back(new EnergyLog(currentTime));
            }
            inverterLogPtr->dcEnergyLogPtrs[channel]->update(currentTime, stringPower);
        }

        float inverterPower = 0;
        float acVoltage = 0;
        std::list<ChannelNum_t> acChannels = inverterStatsPtr->getChannelsByType(TYPE_AC);
        for (ChannelNum_t channel : acChannels)
        {
            float phasePower = inverterStatsPtr->getChannelFieldValue(TYPE_AC, channel, FLD_PAC);
            float phaseVoltage = inverterStatsPtr->getChannelFieldValue(TYPE_AC, channel, FLD_UAC); 
            TRACE("\tAC phase #%d: %0.1f W %0.1f V\n", channel, phasePower, phaseVoltage);
            inverterPower += phasePower;
            totalPower += phasePower;
            acVoltage += phaseVoltage;
        }
        if (acChannels.size() > 0)
            acVoltage /= acChannels.size();
        newPowerLogEntry.updateAC(i, inverterPower, acVoltage);
        inverterLogPtr->acEnergyLogPtr->update(currentTime, inverterPower);

        int phase = PersistentData.inverterPhase[i];
        if (phase < 3)
            P1Monitor.solarPower[phase] += inverterPower;
        else
            TRACE("Invalid inverter phase: %d\n", phase);
    }

    TRACE("Total power: %0.1f W\n", totalPower);
    bool isNewDay = (totalPower == 0) ? false : TotalEnergyLog.update(currentTime, totalPower);
    if (isNewDay && PersistentData.isFTPEnabled())
    {
        syncFTPTime = currentTime;
        ftpSyncEnergy = true;
    }

    if (isAnyInverterReachable)
    {
        if (++powerLogAggregations == POWER_LOG_AGGREGATIONS)
        {
            updatePowerLog(numInverters);
            powerLogAggregations = 0;
        }
    }
    else if (powerLogAggregations != 0)
    {
        newPowerLogEntry.reset(numInverters);
        powerLogAggregations = 0;
    }

    return isAnyInverterReachable;
}


void writePowerLogEntriesCsv(Print& output)
{
    std::vector<size_t> dcChannels;
    for (int i = 0; i < Hoymiles.getNumInverters(); i++)
    {
        auto inverterPtr = Hoymiles.getInverterByPos(i);
        if (inverterPtr == nullptr) continue;
        size_t dcChannelCount = inverterPtr->Statistics()->getChannelsByType(TYPE_DC).size();
        dcChannels.push_back(dcChannelCount);
    }

    if (powerLogEntriesToSync != 0)
    {
        for (auto i = PowerLog.at(-powerLogEntriesToSync); i != PowerLog.end(); ++i)
        {
            PowerLogEntry& powerLogEntry = *i;
            output.print(formatTime("%F %H:%M", powerLogEntry.time));
            for (int inv = 0; inv < dcChannels.size(); inv++)
            {
                int dcChannelCount = dcChannels[inv];
                for (int ch = 0; ch < dcChannelCount; ch++)
                    output.printf(";%0.1f", powerLogEntry.dcPower[inv][ch]);
                output.printf(";%0.1f", powerLogEntry.acPower[inv]);
                output.printf(";%0.1f", powerLogEntry.acVoltage[inv]);
            }
            output.println();
        }
    }
}


bool trySyncFTP(Print* printTo)
{
    Tracer tracer("trySyncFTP");

    FTPClient.beginAsync(
        PersistentData.ftpServer,
        PersistentData.ftpUser,
        PersistentData.ftpPassword,
        FTP_DEFAULT_CONTROL_PORT,
        printTo);

    auto powerLogWriter = [printTo](Print& output)
    {
        if (powerLogEntriesToSync != 0)
        {
            writePowerLogEntriesCsv(output);
            powerLogEntriesToSync = 0;
        }
        else if (printTo != nullptr)
            printTo->println("Nothing to sync.");
    };

    String filename = PersistentData.hostName;
    filename += "_Power.csv";
    FTPClient.appendAsync(filename, powerLogWriter);

    if (ftpSyncEnergy)
    {
        if (TotalEnergyLog.hasYesterdayLogEntry())
        {
            EnergyLogEntry& yesterdayLogEntry = TotalEnergyLog.getYesterdayLogEntry();
            auto energyLogWriter = [yesterdayLogEntry](Print& output)
            {
                output.printf(
                    "\"%s\",%0.1f,%0.0f,%0.2f\r\n",
                    formatTime("%F", yesterdayLogEntry.time),
                    float(yesterdayLogEntry.onDuration) / SECONDS_PER_HOUR,
                    yesterdayLogEntry.maxPower,
                    yesterdayLogEntry.energy / 1000
                    );
                ftpSyncEnergy = false;
            };

            filename = PersistentData.hostName;
            filename += "_TotalEnergy.csv";
            FTPClient.appendAsync(filename, energyLogWriter);
        }
    }

    if (P1Monitor.logEntriesToSync != 0)
    {
        auto p1MonitorLogWriter = [](Print& output)
        {
            P1Monitor.writeLogCsv(output, P1Monitor.logEntriesToSync);
            P1Monitor.logEntriesToSync = 0;
        };

        filename = PersistentData.hostName;
        filename += "_P1.csv";
        FTPClient.appendAsync(filename, p1MonitorLogWriter);
    }

    if (SmartHome.logEntriesToSync != 0)
    {
        auto smartHomeEnergyLogWriter = [](Print& output)
        {
            SmartHome.writeEnergyLogCsv(output);
            SmartHome.logEntriesToSync = 0;
        };

        filename = PersistentData.hostName;
        filename += "_SmartHome.csv";
        FTPClient.appendAsync(filename, smartHomeEnergyLogWriter);
    }

   if (printTo == nullptr) return true; // Run async

    // Run synchronously
    bool success = FTPClient.run();
    if (success) lastFTPSyncTime = currentTime;
    return success;
}


bool canUseWiFi()
{
    return Hoymiles.isAllRadioIdle() && WiFiSM.isConnected();
}


void onTimeServerSynced()
{
    currentTime = TimeServer.getCurrentTime();
    pollInvertersTime = currentTime;

    newPowerLogEntry.reset(Hoymiles.getNumInverters());

    TotalEnergyLog.init(currentTime);
    for (InverterLog* inverterLogPtr : InverterLogPtrs)
        inverterLogPtr->acEnergyLogPtr->init(currentTime);

    if (!WiFiSM.isInAccessPointMode())
    {
        if (PersistentData.enableFritzSmartHome && PersistentData.isFTPEnabled())
            SmartHome.useFritzbox(PersistentData.ftpServer, PersistentData.ftpUser, PersistentData.ftpPassword);

        if (PersistentData.smartThingsPAT[0] != 0)
            SmartHome.useSmartThings(PersistentData.smartThingsPAT);

        if (PersistentData.onectaClientID[0] != 0)
            SmartHome.useOnecta(
                PersistentData.onectaClientID,
                PersistentData.onectaClientSecret,
                PersistentData.onectaRefreshToken,
                [](){ PersistentData.writeToEEPROM(); }
                );

        String p1MonitorHost = PersistentData.p1MonitorHost;
        if (HomeWizard.discover())
        {
            std::vector<HomeWizardDevice> energySockets = HomeWizard.getDevices("HWE-SKT");
            if (!energySockets.empty())
            {
                for (HomeWizardDevice& energySocket : energySockets)
                {
                    int index = PersistentData.getRegisteredEnergySocket(energySocket.serial);
                    if (index >= 0)
                        energySocket.name = PersistentData.registeredEnergySockets[index].name;
                }
                SmartHome.useHomeWizard(energySockets);
            }

            std::vector<HomeWizardDevice> p1Devices = HomeWizard.getDevices("HWE-P1");
            if (!p1Devices.empty())
            {
                p1MonitorHost = p1Devices.front().host;
                WiFiSM.logEvent("Found HomeWizard P1 Meter: %s", p1MonitorHost.c_str());
            }
        }
        else
            WiFiSM.logEvent("HomeWizard: %s", HomeWizard.getLastError().c_str());

        if (!p1MonitorHost.isEmpty())
        {
            if (!P1Monitor.begin(p1MonitorHost.c_str(), P1_POLL_INTERVAL, 10, 1))
                WiFiSM.logEvent("Unable to initialize P1 Monitor");
        }

        SmartHome.isHostReady = []() { return canUseWiFi() && !P1Monitor.isResponsePending(); };
        if (!SmartHome.begin(PersistentData.powerThreshold, PersistentData.idleDelay, SMARTHOME_POLL_INTERVAL))
            WiFiSM.logEvent("Unable to initialize SmartHome");

    }
}


void onWiFiInitialized()
{
    // Run the Hoymiles loop only after we obtained NTP time,
    // because an (Epoch) timestamp is included in the messages.
    Hoymiles.loop();

    if (currentTime >= pollInvertersTime)
    {
        if (pollInverters())
        {
            // At least one inverter is reachable
            inverterPollInterval = INV_POLL_INTERVAL_ACTIVE;
            if ((currentTime / SECONDS_PER_DAY) > (lastSolarStart / SECONDS_PER_DAY))
            {
                // New day
                WiFiSM.logEvent("Solar start");
                lastSolarStart = currentTime;
                for (InverterLog* inverterLogPtr : InverterLogPtrs)
                    inverterLogPtr->timeCalibrationCount = 0;
           }
        }
        else if (inverterPollInterval < INV_POLL_INTERVAL_INACTIVE)
        {
            // None of the inverter is reachable; use exponential backoff
            inverterPollInterval *= 2;
            if (inverterPollInterval >= INV_POLL_INTERVAL_INACTIVE)
            {
                time_t noon = getStartOfDay(currentTime) + 12 * SECONDS_PER_HOUR;
                if (currentTime > noon)
                {
                    if ((PersistentData.ftpSyncEntries != 0) && PersistentData.isFTPEnabled())
                        syncFTPTime = currentTime; // Force FTP sync at end of day

                    // Don't poll during the night to keep the radio stats clean
                    time_t nextPollTime = (lastSolarStart < noon)
                        ? lastSolarStart + 23 * SECONDS_PER_HOUR
                        : noon + 18 * SECONDS_PER_HOUR;
                    inverterPollInterval = nextPollTime - currentTime;
                }
            } 
        }
        else
            inverterPollInterval = INV_POLL_INTERVAL_INACTIVE;
        Hoymiles.setPollInterval(inverterPollInterval);
        pollInvertersTime = currentTime + inverterPollInterval;
    }

    if (canUseWiFi() && !SmartHome.isAwaiting())
        P1Monitor.run(currentTime);

    if (!Hoymiles.isAllRadioIdle())
        BuiltinLED.setColor(LED_YELLOW);
    else if (P1Monitor.isRequestPending())
        BuiltinLED.setColor(LED_GREEN);
    else if (SmartHome.isAwaiting())
        BuiltinLED.setColor(LED_CYAN);
    else if (FTPClient.isAsyncPending())
        BuiltinLED.setColor(LED_MAGENTA);
    else
        BuiltinLED.setOff();

    if (SmartHome.logEntriesToSync != 0 && syncFTPTime == 0 && PersistentData.isFTPEnabled())
        syncFTPTime = currentTime + FTP_RETRY_INTERVAL; // Prevent FTP sync shortly after eachother

    if (P1Monitor.logEntriesToSync == PersistentData.ftpSyncEntries
        && PersistentData.isFTPEnabled()
        && !FTPClient.isAsyncPending())
        syncFTPTime = currentTime;

    if (!WiFiSM.isConnected()) return;

    if ((syncFTPTime != 0) && (currentTime >= syncFTPTime))
    {
        trySyncFTP(nullptr); // Start async FTP
        syncFTPTime = 0;
    }
    else
    {
        if (FTPClient.runAsync())
        {
            if (FTPClient.isAsyncSuccess())
            {
                WiFiSM.logEvent("FTP sync");
                lastFTPSyncTime = currentTime;
            }
            else
            {
                WiFiSM.logEvent("FTP sync failed: %s", FTPClient.getLastError());
                syncFTPTime = currentTime + FTP_RETRY_INTERVAL;
            }
            FTPClient.endAsync();
        }
    }
}


void writeTotalCard(const String& header, int value, const char* unit)
{
    Html.writeDivStart("total-card");
    Html.writeDivStart("card-header");
    HttpResponse.print(header);
    Html.writeDivEnd();
    Html.writeDivStart("card-value");
    HttpResponse.printf(F("%d %s"), value, unit);
    Html.writeDivEnd();
    Html.writeDivEnd();
}


void writeTotals()
{
    float acPower = 0;
    float acEnergyToday = 0;
    float dcEnergyTotal = 0;
    float dcEnergyToday = 0;

    for (int i = 0; i < Hoymiles.getNumInverters(); i++)
    {
        auto inverterPtr = Hoymiles.getInverterByPos(i);
        if (inverterPtr == nullptr) continue;
        StatisticsParser* inverterStatsPtr = inverterPtr->Statistics();
        for (ChannelNum_t channel : inverterStatsPtr->getChannelsByType(TYPE_AC))
            acPower += inverterStatsPtr->getChannelFieldValue(TYPE_AC, channel, FLD_PAC);
        for (ChannelNum_t channel : inverterStatsPtr->getChannelsByType(TYPE_DC))
        {
            dcEnergyTotal += inverterStatsPtr->getChannelFieldValue(TYPE_DC, channel, FLD_YT);
            dcEnergyToday += inverterStatsPtr->getChannelFieldValue(TYPE_DC, channel, FLD_YD);
        }
    }

    for (InverterLog* inverterLogPtr : InverterLogPtrs)
        acEnergyToday += inverterLogPtr->acEnergyLogPtr->getTotalEnergy(EnergyLogType::Today);

    Html.writeSectionStart("Totals");
    Html.writeDivStart("totals");
    writeTotalCard("AC Power", std::round(acPower), "W");
    writeTotalCard("AC Energy Today", std::round(acEnergyToday), "Wh");
    writeTotalCard("DC Energy Today", std::round(dcEnergyToday), "Wh");
    writeTotalCard("DC Energy Total", std::round(dcEnergyTotal), "kWh");
    Html.writeDivEnd();
    Html.writeSectionEnd();
}


void writeInverterDCRow(int inverter, StatisticsParser* inverterStatsPtr, ChannelNum_t channel)
{
    Html.writeRowStart("dc");
    HttpResponse.printf(
        F("<td><a href='/?channel=%d&inverter=%d'>DC #%d</a></td>"),
        TYPE_DC, inverter, channel + 1);
    Html.writeCell("%0.1f V", inverterStatsPtr->getChannelFieldValue(TYPE_DC, channel, FLD_UDC)); 
    Html.writeCell("%0.2f A", inverterStatsPtr->getChannelFieldValue(TYPE_DC, channel, FLD_IDC)); 
    Html.writeCell("%0.1f W", inverterStatsPtr->getChannelFieldValue(TYPE_DC, channel, FLD_PDC)); 
    Html.writeCell("%0.1f Wh", inverterStatsPtr->getChannelFieldValue(TYPE_DC, channel, FLD_YD)); 
    Html.writeCell("%0.1f kWh", inverterStatsPtr->getChannelFieldValue(TYPE_DC, channel, FLD_YT)); 
    Html.writeRowEnd();
}

void writeInverterACRow(int inverter, StatisticsParser* inverterStatsPtr, ChannelNum_t channel)
{
    Html.writeRowStart("ac");
    HttpResponse.printf(
        F("<td><a href='/?channel=%d&inverter=%d'>AC</a></td>"),
        TYPE_AC, inverter);
    Html.writeCell("%0.1f V", inverterStatsPtr->getChannelFieldValue(TYPE_AC, channel, FLD_UAC)); 
    Html.writeCell("%0.2f A", inverterStatsPtr->getChannelFieldValue(TYPE_AC, channel, FLD_IAC)); 
    Html.writeCell("%0.1f W", inverterStatsPtr->getChannelFieldValue(TYPE_AC, channel, FLD_PAC)); 
    Html.writeCell("%0.1f VAr", inverterStatsPtr->getChannelFieldValue(TYPE_AC, channel, FLD_Q));
    Html.writeCell("%0.2f Hz", inverterStatsPtr->getChannelFieldValue(TYPE_AC, channel, FLD_F));
    Html.writeRowEnd();
}


void writeInverterData()
{
    Html.writeSectionStart("Inverter data");
    Html.writeTableStart();

    for (int i = 0; i < Hoymiles.getNumInverters(); i++)
    {
        auto inverterPtr = Hoymiles.getInverterByPos(i);
        if (inverterPtr == nullptr)
        {
            TRACE("Hoymiles.getInverterByPos(%d) returned null.\n", i);
            continue;
        }
 
        const char* status;
        if (inverterPtr->isReachable())
            status = inverterPtr->isProducing() ? "producing" : "online"; 
        else
            status = "offline";
        uint32_t dataAge = (millis() - inverterPtr->Statistics()->getLastUpdate()) / 1000; // TODO: millis() rollover
        time_t lastUpdateTime = currentTime - dataAge;
        StatisticsParser* inverterStatsPtr = inverterPtr->Statistics();

        // Inverter header row
        HttpResponse.printf(F("<tr class='%s'><th colspan='6'><div class='inverter'>"), status, inverterPtr->name());
        HttpResponse.printf(F("<div class='inv-name'>%s</div>"), inverterPtr->name());
        HttpResponse.printf(F("<div class='inv-updated'>%s</div>"), formatTime("%H:%M:%S", lastUpdateTime));
        HttpResponse.printf(
            F("<div><div class='inv-temp'>%0.1f °C</div><div class='inv-eff'>%0.1f %%</div></div>"),
            inverterStatsPtr->getChannelFieldValue(TYPE_INV, CH0, FLD_T),
            inverterStatsPtr->getChannelFieldValue(TYPE_INV, CH0, FLD_EFF));
        HttpResponse.print("</div></th></tr>");

        for (ChannelNum_t channel : inverterStatsPtr->getChannelsByType(TYPE_DC))
            writeInverterDCRow(i, inverterStatsPtr, channel);
        for (ChannelNum_t channel : inverterStatsPtr->getChannelsByType(TYPE_AC))
            writeInverterACRow(i, inverterStatsPtr, channel);
    }

    Html.writeTableEnd();
    Html.writeSectionEnd();
}


void writeGraphRow(
    std::vector<StaticLog<EnergyLogEntry>::iterator> energyLogIterators,
    time_t time,
    const char* timeFormat,
    int energyDivisor,
    float maxValue)
{
    String onDurationHtml;
    String maxPowerHtml;
    String energyHtml;
    char buffer[256];
    for (auto energyLogIterator : energyLogIterators)
    {
        uint32_t onDuration = 0;
        float maxPower = 0;
        float energy = 0;
        if (energyLogIterator.remaining())
        {
            EnergyLogEntry& logEntry = *energyLogIterator; 
            TRACE(F("%c%s, "), (logEntry.time == time) ? '+' : '-', formatTime("%F %H:%M:%S", logEntry.time));
            if (logEntry.time == time)
            {
                onDuration = logEntry.onDuration;
                maxPower = logEntry.maxPower;
                energy = logEntry.energy / energyDivisor;
            }
        }
        else
            TRACE("null, ");
        snprintf(buffer, sizeof(buffer), "<div>%s</div>", formatTimeSpan(onDuration));
        onDurationHtml += buffer;
        snprintf(buffer, sizeof(buffer), "<div>%0.0f</div>", maxPower);
        maxPowerHtml += buffer;
        snprintf(buffer, sizeof(buffer), "<div>%0.2f</div>", energy);
        energyHtml += buffer;
    }
    TRACE("\n");

    Html.writeRowStart();
    Html.writeCell(formatTime(timeFormat, time));
    Html.writeCell(onDurationHtml);
    Html.writeCell(maxPowerHtml);
    Html.writeCell(energyHtml);

    Html.writeCellStart("graph fill");
    for (auto energyLogIterator : energyLogIterators)
    {
        float value = 0;
        if (energyLogIterator.remaining())
        {
            EnergyLogEntry& logEntry = *energyLogIterator;
            if (logEntry.time == time)
                value = logEntry.energy;
        } 
        Html.writeMeterDiv(value, 0, maxValue, "energyBar");
    }
    Html.writeCellEnd();

    Html.writeRowEnd();
}


void writeEnergyLogs(int inverter, ChannelType_t channel,  EnergyLogType logType)
{
    TRACE(F("writeEnergyLogs(%d, %d, %d)\n"), inverter, channel, logType);

    String caption;
    std::vector<EnergyLog*> energyLogPtrs;
    if ((inverter >= 0) && (inverter < Hoymiles.getNumInverters()))
    {
        if (channel == TYPE_DC)
        {
            caption = "DC energy for inverter: ";
            caption += Hoymiles.getInverterByPos(inverter)->name();
            energyLogPtrs = InverterLogPtrs[inverter]->dcEnergyLogPtrs;
        }
        else
        {
            caption = "AC energy for all inverters";
            for (InverterLog* inverterLogPtr : InverterLogPtrs)
                energyLogPtrs.push_back(inverterLogPtr->acEnergyLogPtr);
        }
    }
    else
    {
        caption = "Total AC energy";
        energyLogPtrs.push_back(&TotalEnergyLog);
    }
    TRACE(F("Show %d Energy Logs\n"), energyLogPtrs.size());

    String queryString = "channel=";
    queryString += channel;
    if (inverter >= 0)
    {
        queryString += "&inverter=";
        queryString += inverter;
    }

    String timeframe = Timeframes[logType];
    const char* timeFormat;
    const char* unitOfMeasure = "kWh";
    int energyDivisor = 1000;
    switch (logType)
    {
        case EnergyLogType::PerDay:
            timeFormat = "%a";
            break;

        case EnergyLogType::PerWeek:
            timeFormat = "%d %b";
            break;

        case EnergyLogType::PerMonth:
            timeFormat = "%b";
            break;

        default: // Today
            timeFormat = "%H:%M";
            unitOfMeasure = "Wh";
            energyDivisor = 1;
            break;
    }

    // Auto-ranging: determine max value from the log entries
    float maxValue = 0.1F; // Prevent division by zero
    for (EnergyLog* energyLogPtr : energyLogPtrs)
        maxValue = std::max(maxValue, energyLogPtr->getMaxEnergy(logType));
    TRACE(F("maxValue: %0.1f\n"), maxValue);

    HttpResponse.println("<section>");
    HttpResponse.printf(
        F("<h1>Energy per <span class=\"dropdown\"><span>%s</span>"),
        timeframe.c_str());
    Html.writeDivStart("dropdown-list");
    for (int i = EnergyLogType::Today; i <= EnergyLogType::PerMonth; i++)
    {
        if (i == logType) continue;
        HttpResponse.printf(
            F("<a href=\"?%s=%d&%s\">%s</a>\r\n"),
            TIMEFRAME_PARAM,
            i,
            queryString.c_str(),
            Timeframes[i]);
    }
    Html.writeDivEnd();
    HttpResponse.println("</span></h1>");

    Html.writeTableStart();
    HttpResponse.printf(F("<caption>%s</caption>"), caption.c_str());

    Html.writeRowStart();
    if (logType == EnergyLogType::Today)
        Html.writeHeaderCell("Time");
    else
        Html.writeHeaderCell(timeframe);
    Html.writeHeaderCell("On time");
    Html.writeHeaderCell("P<sub>max</sub> (W)");
    HttpResponse.printf(F("<th>E (%s)</th>"), unitOfMeasure);
    Html.writeRowEnd();

    bool moreEntries = false;
    std::vector<StaticLog<EnergyLogEntry>::iterator> logIterators;
    for (EnergyLog* energyLogPtr : energyLogPtrs)
    {
        auto logIterator = energyLogPtr->getLog(logType).begin();
        logIterators.push_back(logIterator);
        if (logIterator.remaining()) moreEntries = true;
    }

    while (moreEntries)
    {
        // Determine timeslot for the current row
        time_t time = currentTime + 400 * SECONDS_PER_DAY;
        for (auto& logIterator : logIterators)
        {
            if (logIterator.remaining())
                time = std::min(time, logIterator->time);
        }

        writeGraphRow(logIterators, time, timeFormat, energyDivisor, maxValue);

        moreEntries = false;
        for (auto& logIterator : logIterators)
        {
            if (logIterator.remaining() && (logIterator->time == time))
                ++logIterator;
            if (logIterator.remaining()) moreEntries = true;
        }
    }

    Html.writeTableEnd();
    Html.writeSectionEnd();
}


void handleHttpSyncFTPRequest()
{
    Tracer tracer("handleHttpSyncFTPRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    Html.writeHeader("FTP Sync", Nav);

    Html.writePreStart();
    bool success = trySyncFTP(&HttpResponse); 
    Html.writePreEnd();

    if (success)
    {
        Html.writeParagraph("Success! Duration: %u ms", FTPClient.getDurationMs());
        syncFTPTime = 0; // Cancel scheduled sync (if any)
    }
    else
        Html.writeParagraph("Failed: %s", FTPClient.getLastError());

    Html.writeHeading("CSV headers", 2);
    Html.writePreStart();
    HttpResponse.print("Time");
    for (int i = 0; i < Hoymiles.getNumInverters(); i++)
    {
        auto inverterPtr = Hoymiles.getInverterByPos(i);
        if (inverterPtr == nullptr) continue;
        for (ChannelNum_t channel : inverterPtr->Statistics()->getChannelsByType(TYPE_DC))
            HttpResponse.printf(F(";%s Pdc%d (W)"), inverterPtr->name(), channel + 1);
        HttpResponse.printf(F(";%s Pac (W)"), inverterPtr->name());
        HttpResponse.printf(F(";%s Vac (V)"), inverterPtr->name());
    }
    HttpResponse.println();
    HttpResponse.println("Date;On time (h);Max Power (W);Energy (kWh)");
    HttpResponse.println("Time;Device;On time (h);Max Power (W);Energy (kWh)");
    HttpResponse.print("Time;");
    for (int i = 1; i <= 3; i++)
        HttpResponse.printf(F("V%d (V);P%d (W);"), i, i);
    HttpResponse.println("Pgas (W)");
    Html.writePreEnd();

    Html.writeFooter();

}


void handleHttpPowerLogRequest()
{
    Tracer tracer(F("handleHttpOpenThermLogRequest"));
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    std::vector<size_t> dcChannels;

    Html.writeHeader("Power log", Nav);
    
    int currentPage = WebServer.hasArg("page") ? WebServer.arg("page").toInt() : 0;
    int totalPages = ((PowerLog.count() - 1) / POWER_LOG_PAGE_SIZE) + 1;
    Html.writePager(totalPages, currentPage);

    Html.writeTableStart();
    Html.writeRowStart();
    Html.writeHeaderCell("Time", 0, 2);
    for (int i = 0; i < Hoymiles.getNumInverters(); i++)
    {
        auto inverterPtr = Hoymiles.getInverterByPos(i);
        if (inverterPtr == nullptr) continue;
        size_t dcChannelCount = inverterPtr->Statistics()->getChannelsByType(TYPE_DC).size();
        dcChannels.push_back(dcChannelCount);
        Html.writeHeaderCell(inverterPtr->name(), dcChannelCount + 2);
    }
    Html.writeRowEnd();
    Html.writeRowStart();
    for (int dcChannelCount : dcChannels)
    {
        for (int ch = 1; ch <= dcChannelCount; ch++)
            HttpResponse.printf(F("<td>P<sub>dc%d</sub> (W)</td>"), ch);
        Html.writeCell("P<sub>ac</sub> (W)");
        Html.writeCell("V<sub>ac</sub> (V)");
    }
    Html.writeRowEnd();

    int n = 0;
    for (auto i = PowerLog.at(currentPage * POWER_LOG_PAGE_SIZE); i != PowerLog.end(); ++i)
    {
        i->writeRow(Html, dcChannels);
        if (++n == POWER_LOG_PAGE_SIZE) break;
    }

    Html.writeTableEnd();
    Html.writeFooter();
}


void handleHttpEventLogRequest()
{
    Tracer tracer("handleHttpEventLogRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);
    Action clearAction = Action { .name = "clear", .label = "Clear event log" };

    Html.writeHeader("Event log", Nav);

    if (WiFiSM.shouldPerform(clearAction))
    {
        EventLog.clear();
        WiFiSM.logEvent("Event log cleared.");
    }

    for (const char* event : EventLog)
        Html.writeDiv("%s", event);

    Html.writeActionLink(clearAction);

    Html.writeFooter();
}


void handleHttpConfigFormRequest()
{
    Tracer tracer("handleHttpConfigFormRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);
    Action resetAction = Action { .name = "reset", .label = "Reset ESP" };

    Html.writeHeader("Settings", Nav);

    Html.writeFormStart("/config", "grid");
    PersistentData.writeHtmlForm(Html);
    Html.writeSubmitButton("Save");
    Html.writeFormEnd();

    if (WiFiSM.shouldPerform(resetAction))
    {
        Html.writeParagraph("Resetting...");
        WiFiSM.reset();
    }
    else
        Html.writeActionLink(resetAction);

    Html.writeFooter();
}


void handleHttpConfigFormPost()
{
    Tracer tracer("handleHttpConfigFormPost");

    PersistentData.parseHtmlFormData([](const String& id) -> String { return WebServer.arg(id); });
    PersistentData.validate();
    PersistentData.writeToEEPROM();

    handleHttpConfigFormRequest();
}


void handleHttpInvertersFormRequest()
{
    Tracer tracer("handleHttpInvertersFormRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    Html.writeHeader("Inverters", Nav);

    Html.writeFormStart("/inverters");
    Html.writeTableStart();

    Html.writeRowStart();
    Html.writeHeaderCell("Serial#");
    Html.writeHeaderCell("Name");
    Html.writeHeaderCell("Phase");
    Html.writeHeaderCell("Type");
    Html.writeHeaderCell("P<sub>max</sub> (W)");
    Html.writeHeaderCell("Limit (%)");
    Html.writeHeaderCell("Transmit");
    Html.writeHeaderCell("Retransmit");
    Html.writeHeaderCell("Success");
    Html.writeHeaderCell("Partial");
    Html.writeHeaderCell("No answer");
    Html.writeHeaderCell("Corrupt");
    Html.writeHeaderCell("Time cal");
    Html.writeRowEnd();

    const int numDataColumns = 9;
    for (int i = 0; i < PersistentData.registeredInvertersCount; i++)
    {
        RegisteredDevice& registeredInverter = PersistentData.registeredInverters[i];
        const char* inverterSerial = formatSerial(registeredInverter.serial);
        auto inverterPtr = Hoymiles.getInverterBySerial(registeredInverter.serial);

        Html.writeRowStart();
        Html.writeCell(inverterSerial);
        HttpResponse.printf(
            F("<td><input type='text' name='name_%s' value='%s' maxlength='%d'></td>"), 
            inverterSerial,
            registeredInverter.name,
            MAX_DEVICE_NAME_LENGTH - 1);

        HttpResponse.printf(
            F("<td><input type='number' name='phase_%d' value='%d' min='1' max='3'></td>"), 
            i,
            PersistentData.inverterPhase[i] + 1);
    
        if (inverterPtr != nullptr)
        {
            float percent = (inverterPtr->RadioStats.TxRequestData == 0) ? 0.0F : 100.0F / float(inverterPtr->RadioStats.TxRequestData);

            HttpResponse.printf(
                F("<td><a href='/gridprofile?inverter=%d'>%s</a></td>"),
                i, inverterPtr->typeName().c_str());
            Html.writeCell(inverterPtr->DevInfo()->getMaxPower());
            Html.writeCell(inverterPtr->SystemConfigPara()->getLimitPercent());
            Html.writeCell(inverterPtr->RadioStats.TxRequestData);
            Html.writeCell(percent * inverterPtr->RadioStats.TxReRequestFragment,  F("%0.0f %%"));
            Html.writeCell(percent * inverterPtr->RadioStats.RxSuccess, F("%0.0f %%"));
            Html.writeCell(percent * inverterPtr->RadioStats.RxFailPartialAnswer, F("%0.0f %%"));
            Html.writeCell(percent * inverterPtr->RadioStats.RxFailNoAnswer, F("%0.0f %%"));
            Html.writeCell(inverterPtr->RadioStats.RxFailCorruptData);
            Html.writeCell(InverterLogPtrs[i]->timeCalibrationCount);
        }
        else
        {
            Html.writeCell("[Unknown]");
            for (int c = 1; c < numDataColumns; c++)
                Html.writeCell("");
        }

        Html.writeRowEnd();
    }

    if (PersistentData.registeredInvertersCount < MAX_REGISTERED_INVERTERS)
    {
        Html.writeRowStart();
        HttpResponse.printf(
            F("<td><input type='text' name='new_serial' minlenght='%d' maxlength='%d' placeholder='Enter %d digits'></td>"),
            SERIAL_LENGTH, SERIAL_LENGTH, SERIAL_LENGTH);
        HttpResponse.printf(
            F("<td><input type='text' name='new_name' maxlength='%d' placeholder='Enter name'></td>"), 
            MAX_DEVICE_NAME_LENGTH - 1);
        HttpResponse.print(F("<td><input type='number' name='new_phase' value='1' min='1' max='3'></td>"));
                
        for (int c = 0; c < numDataColumns; c++)
            Html.writeCell("");

        Html.writeRowEnd();
    }

    Html.writeTableEnd();
    Html.writeSubmitButton("Save");
    Html.writeFormEnd();
    Html.writeFooter();
}

void handleHttpInvertersFormPost()
{
    Tracer tracer("handleHttpInvertersFormPost");

    // Rename/remove existing registered inverters
    for (int i = 0; i < WebServer.args(); i++)
    {
        String argName = WebServer.argName(i);
        if (argName.startsWith("name_"))
        {
            String serialString = argName.substring(5);
            String name = WebServer.arg(i);
            uint64_t serial = parseSerial(serialString.c_str());
            TRACE(F("serial='%s', name='%s'\n"), formatSerial(serial), name.c_str());
            int n = PersistentData.getRegisteredInverter(serial);
            if (n >= 0)
            {
                if (name.length() == 0)
                    removeInverter(n);
                else
                {
                    // Rename registered inverter
                    strncpy(PersistentData.registeredInverters[n].name, name.c_str(), MAX_DEVICE_NAME_LENGTH);
                }
            }
            else
                TRACE(F("Not found.\n"));
        }
        else if (argName.startsWith("phase_"))
        {
            int n = argName.substring(6).toInt();
            PersistentData.inverterPhase[n] = WebServer.arg(i).toInt() - 1;
        }
    }

    // Register new inverter
    String newSerialString = WebServer.arg("new_serial");
    String newName = WebServer.arg("new_name");
    int newPhase = WebServer.arg("new_phase").toInt() - 1;
    TRACE(F("new_serial='%s', new_name='%s', new_phase=%d\n"), newSerialString.c_str(), newName.c_str(), newPhase);
    if ((newSerialString.length() != 0) && (newName.length() != 0) && (PersistentData.registeredInvertersCount < MAX_REGISTERED_INVERTERS))
    {
        uint64_t newSerial = parseSerial(newSerialString.c_str());
        int i = PersistentData.registeredInvertersCount;        
        if (addInverter(newName.c_str(), newSerial))
        {
            PersistentData.registeredInvertersCount++;
            PersistentData.registeredInverters[i].serial = newSerial;
            strncpy(PersistentData.registeredInverters[i].name, newName.c_str(), MAX_DEVICE_NAME_LENGTH);
        }
        PersistentData.inverterPhase[i] = newPhase;
    }

    PersistentData.writeToEEPROM();
 
    handleHttpInvertersFormRequest();
}

void handleHttpHomeWizardFormRequest()
{
    Tracer tracer("handleHttpHomeWizardFormRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    Html.writeHeader("HomeWizard Energy Sockets", Nav);
    bool discoverySucceeded = HomeWizard.discover();
     if (!discoverySucceeded)
    {
        Html.writeParagraph("Discovery failed: %s", HomeWizard.getLastError().c_str());
        Html.writeFooter();
        return;
    }
   std::vector<HomeWizardDevice> energySockets = HomeWizard.getDevices("HWE-SKT");

    Html.writeFormStart("/homewizard");
    Html.writeTableStart();
    Html.writeRowStart();
    Html.writeHeaderCell("Serial#");
    Html.writeHeaderCell("Host");
    Html.writeHeaderCell("Display name");
    Html.writeHeaderCell("Remove");
    Html.writeRowEnd();

    for (size_t i = 0; i < PersistentData.registeredEnergySocketsCount; i++)
    {
        RegisteredDevice& registeredDevice = PersistentData.registeredEnergySockets[i];
        const char* serial = formatSerial(registeredDevice.serial);
        const HomeWizardDevice* discoveredDevice = nullptr;
        for (const HomeWizardDevice& device : energySockets)
        {
            if (device.serial == registeredDevice.serial)
            {
                discoveredDevice = &device;
                break;
            }
        }

        Html.writeRowStart();
        Html.writeCell(serial);
        Html.writeCell(discoveredDevice == nullptr ? "[Offline]" : discoveredDevice->host.c_str());
        HttpResponse.printf(
            F("<td><input type='text' name='name_%s' value='%s' maxlength='%d'></td>"),
            serial,
            registeredDevice.name,
            MAX_DEVICE_NAME_LENGTH - 1);
        HttpResponse.printf(
            F("<td><input type='checkbox' name='remove_%s' value='1' %s></td>"),
            serial,
            discoveredDevice == nullptr ? "" : "disabled");
        Html.writeRowEnd();
    }

    for (const HomeWizardDevice& energySocket : energySockets)
    {
        if (PersistentData.getRegisteredEnergySocket(energySocket.serial) >= 0)
            continue;

        Html.writeRowStart();
        Html.writeCell(formatSerial(energySocket.serial));
        Html.writeCell(energySocket.host.c_str());
        HttpResponse.printf(
            F("<td><input type='text' name='name_%s' value='' maxlength='%d'></td>"),
            formatSerial(energySocket.serial),
            MAX_DEVICE_NAME_LENGTH - 1);
        Html.writeCell("");
        Html.writeRowEnd();
    }

    Html.writeTableEnd();
    Html.writeParagraph("Select Remove to delete a saved entry for an offline socket.");
    Html.writeSubmitButton("Save");
    Html.writeFormEnd();
    Html.writeFooter();
}

void handleHttpHomeWizardFormPost()
{
    Tracer tracer("handleHttpHomeWizardFormPost");

    std::vector<HomeWizardDevice> energySockets = HomeWizard.getDevices("HWE-SKT");

    for (int i = 0; i < WebServer.args(); i++)
    {
        String argName = WebServer.argName(i);
        if (!argName.startsWith("remove_"))
            continue;

        uint64_t serial = parseSerial(argName.substring(7).c_str());
        int index = PersistentData.getRegisteredEnergySocket(serial);
        if (serial == 0 || index < 0)
            continue;

        PersistentData.removeRegisteredEnergySocket(index);
    }

    for (int i = 0; i < WebServer.args(); i++)
    {
        String argName = WebServer.argName(i);
        if (!argName.startsWith("name_"))
            continue;

        uint64_t serial = parseSerial(argName.substring(5).c_str());
        if (serial == 0)
            continue;

        String removeArgName = "remove_" + argName.substring(5);
        if (WebServer.hasArg(removeArgName))
            continue;

        String name = WebServer.arg(i);
        name.trim();
        int index = PersistentData.getRegisteredEnergySocket(serial);

        if (name.isEmpty())
            continue;
        else if (index >= 0)
        {
            strncpy(
                PersistentData.registeredEnergySockets[index].name,
                name.c_str(),
                MAX_DEVICE_NAME_LENGTH);
            PersistentData.registeredEnergySockets[index].name[MAX_DEVICE_NAME_LENGTH - 1] = 0;
        }
        else if (PersistentData.registeredEnergySocketsCount < MAX_REGISTERED_ENERGY_SOCKETS)
        {
            RegisteredDevice& newDevice =
                PersistentData.registeredEnergySockets[PersistentData.registeredEnergySocketsCount++];
            newDevice.serial = serial;
            strncpy(newDevice.name, name.c_str(), MAX_DEVICE_NAME_LENGTH);
            newDevice.name[MAX_DEVICE_NAME_LENGTH - 1] = 0;
        }
        else
            WiFiSM.logEvent("HomeWizard device name registry is full");
    }

    PersistentData.writeToEEPROM();
    handleHttpHomeWizardFormRequest();
}


void handleHttpGridProfileRequest()
{
    Tracer tracer("handleHttpGridProfileRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    int inverter = WebServer.hasArg("inverter") ? WebServer.arg("inverter").toInt() : 0;

    Html.writeHeader("Grid Profile", Nav);

    auto inverterPtr = Hoymiles.getInverterByPos(inverter);
    if (inverterPtr != nullptr)
    {
        GridProfileParser* gridProfilePtr = inverterPtr->GridProfile();
        Html.writeHeading(gridProfilePtr->getProfileName(), 2);
        Html.writeTableStart();
        for (GridProfileSection_t& section : gridProfilePtr->getProfile())
        {
            Html.writeRowStart("grid-profile-section");
            Html.writeHeaderCell(section.SectionName, 2);
            Html.writeRowEnd();

            for (GridProfileItem_t item : section.items)
            {
                if (item.Unit.equals("bool"))
                    Html.writeRow(item.Name, "%s", (item.Value == 0) ? "no" : "yes");
                else
                    Html.writeRow(item.Name, "%0.1f %s", item.Value, item.Unit.c_str());
            }
        }
        Html.writeTableEnd();
    }

    Html.writeFooter();
}


void handleHttpSmartMeterRequest()
{
    Tracer tracer("handleHttpSmartMeterRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    int currentPage = WebServer.hasArg("page") ? WebServer.arg("page").toInt() : 0;

    Html.writeHeader("Smart Meter", Nav);
    if (P1Monitor.isInitialized())
    {
        Html.writeDivStart("flex-container");
        P1Monitor.writeStatus(Html);
        P1Monitor.writeCurrentValues(Html, 25 * 230);
        Html.writeDivStart("flex-break");
        Html.writeDivEnd();        
        P1Monitor.writeDayStats(Html);
        P1Monitor.writeLog(Html, currentPage, P1_LOG_PAGE_SIZE);
        Html.writeDivEnd();
    }
    else
        Html.writeParagraph("Smart Meter is not initialized.");
    Html.writeFooter();
}


void handleHttpSmartHomeRequest()
{
    Tracer tracer("handleHttpSmartHomeRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    Html.writeHeader("Smart Home", Nav);
    if (WiFiSM.shouldPerform(SmartHome.sortDevicesByEnergyAction))
    {
        if (!SmartHome.sortDevicesByEnergy())
            Html.writeParagraph("Unable to sort devices.");
    }
    if (WiFiSM.shouldPerform(SmartHome.resetEnergyAction))
    {
        if (!SmartHome.resetEnergy())
            Html.writeParagraph("Unable to reset energy.");
    }
    SmartHome.writeHtml(Html);
}


void handleHttpDebugRequest()
{
    Tracer tracer("handleHttpDebugRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    Html.writeHeader("Debug", Nav);

    Html.writeTableStart();
    Html.writeRow("Max", "%u ms", maxMillis);
    Html.writeRow("Avg", "%0.1f ms", float(lastMillis - startMillis) / loopCount);
    Html.writeRow("Period", "%u s", (lastMillis - startMillis) / 1000);
    Html.writeTableEnd();

}


void handleHttpRootRequest()
{
    Tracer tracer("handleHttpRootRequest");

    if (WiFiSM.isInAccessPointMode())
    {
        handleHttpConfigFormRequest();
        return;
    }
    
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);
    Html.writeHeader("Home", Nav);

    String ftpSync;
    if (!PersistentData.isFTPEnabled())
        ftpSync = "Disabled";
    else if (lastFTPSyncTime == 0)
        ftpSync = "Not yet";
    else
        ftpSync = formatTime("%H:%M:%S", lastFTPSyncTime);

    Html.writeDivStart("flex-container");

    Html.writeSectionStart("Status");
    Html.writeTableStart();
    Html.writeRow("WiFi RSSI", "%d dBm", static_cast<int>(WiFi.RSSI()));
    Html.writeRow("Free Heap", "%0.1f kB", float(ESP.getFreeHeap()) / 1024);
    Html.writeRow("Uptime", "%0.1f days", float(WiFiSM.getUptime()) / SECONDS_PER_DAY);
    Html.writeRow("Solar start", "%s", formatTime("%H:%M:%S", lastSolarStart));
    Html.writeRow("Next poll", "%s", formatTime("%H:%M:%S", pollInvertersTime));
    Html.writeRow("FTP Sync", ftpSync.c_str());
    Html.writeRow(
        "Sync Entries", "%d, %d / %d",
        powerLogEntriesToSync,
        P1Monitor.logEntriesToSync,
        PersistentData.ftpSyncEntries);
    Html.writeTableEnd();
    Html.writeSectionEnd();

    writeTotals();
    writeInverterData();

    int inv = WebServer.hasArg(INVERTER_PARAM) ? WebServer.arg(INVERTER_PARAM).toInt() : -1;

    ChannelType_t channel = WebServer.hasArg(CHANNEL_PARAM)
        ? static_cast<ChannelType_t>(WebServer.arg(CHANNEL_PARAM).toInt())
        : TYPE_AC;

    EnergyLogType logType = WebServer.hasArg(TIMEFRAME_PARAM)
        ? static_cast<EnergyLogType>(WebServer.arg(TIMEFRAME_PARAM).toInt())
        : EnergyLogType::Today;

    writeEnergyLogs(inv, channel, logType);

    Html.writeDivEnd();
    Html.writeFooter();
}


// Boot code
void setup() 
{
    Serial.begin(DEBUG_BAUDRATE);
    Serial.setDebugOutput(true);
    Serial.println();

    #ifdef DEBUG_ESP_PORT
    Tracer::traceTo(DEBUG_ESP_PORT);
    Tracer::traceFreeHeap();
    #endif

    BuiltinLED.begin();

    PersistentData.begin();
    TimeServer.begin(PersistentData.ntpServer);
    Html.setTitlePrefix(PersistentData.hostName);
    
    Nav.menuItems =
    {
        MenuItem
        {
            .icon = Files[HomeIcon],
            .label = PSTR("Home"),
            .handler = handleHttpRootRequest            
        },
        MenuItem
        {
            .icon = Files[ElectricityIcon],
            .label = PSTR("Smart Meter"),
            .urlPath =PSTR("dsmr"),
            .handler = handleHttpSmartMeterRequest
        },
        MenuItem
        {
            .icon = Files[HomeIcon],
            .label = PSTR("Smart Home"),
            .urlPath =PSTR("smartHome"),
            .handler = handleHttpSmartHomeRequest
        },
        MenuItem
        {
            .icon = Files[LogFileIcon],
            .label = PSTR("Event log"),
            .urlPath =PSTR("events"),
            .handler = handleHttpEventLogRequest
        },
        MenuItem
        {
            .icon = Files[GraphIcon],
            .label = PSTR("Power log"),
            .urlPath = PSTR("powerlog"),
            .handler = handleHttpPowerLogRequest            
        },
        MenuItem
        {
            .icon = Files[UploadIcon],
            .label = PSTR("FTP Sync"),
            .urlPath = PSTR("sync"),
            .handler= handleHttpSyncFTPRequest
        },
        MenuItem
        {
            .icon = Files[BinaryIcon],
            .label = PSTR("Debug"),
            .urlPath = PSTR("debug"),
            .handler= handleHttpDebugRequest
        },
        MenuItem
        {
            .icon = Files[SettingsIcon],
            .label = PSTR("Inverters"),
            .urlPath =PSTR("inverters"),
            .handler = handleHttpInvertersFormRequest,
            .postHandler = handleHttpInvertersFormPost
        },
        MenuItem
        {
            .icon = Files[SettingsIcon],
            .label = PSTR("HomeWizard"),
            .urlPath = PSTR("homewizard"),
            .handler = handleHttpHomeWizardFormRequest,
            .postHandler = handleHttpHomeWizardFormPost
        },
        MenuItem
        {
            .icon = Files[SettingsIcon],
            .label = PSTR("Settings"),
            .urlPath =PSTR("config"),
            .handler = handleHttpConfigFormRequest,
            .postHandler = handleHttpConfigFormPost
        },
    };
    Nav.registerHttpHandlers(WebServer);

    WebServer.on("/gridprofile",handleHttpGridProfileRequest);

    WiFiSM.registerStaticFiles(Files, _LastFile);
    WiFiSM.on(WiFiInitState::TimeServerSynced, onTimeServerSynced);
    WiFiSM.on(WiFiInitState::Initialized, onWiFiInitialized);
    WiFiSM.scanAccessPoints();
    WiFiSM.begin(PersistentData.wifiSSID, PersistentData.wifiKey, PersistentData.hostName);
    WiFiSM.activeDelay = 1; // Hoymiles hops channels every 4 ms, we have to call Hoymiles.loop more frequently.

    Hoymiles.init();
    Hoymiles.setPollInterval(INV_POLL_INTERVAL_ACTIVE);

#ifdef DISABLE_NRF
    WiFiSM.logEvent("NRF Radio disabled");
#else
    uint64_t dtuSerial = parseSerial(PersistentData.dtuSerial);
    rf24_pa_dbm_e paLevel = static_cast<rf24_pa_dbm_e>(PersistentData.dtuTxLevel);

    NRFSPI.begin(NRF_SCK, NRF_MISO, NRF_MOSI, NRF_CS_PIN);
    Hoymiles.initNRF(&NRFSPI, NRF_CE_PIN, NRF_IRQ_PIN);
    HoymilesRadio_NRF* nrfRadioPtr = Hoymiles.getRadioNrf();
    if (nrfRadioPtr->isConnected())
    {
        nrfRadioPtr->setDtuSerial(dtuSerial);
        nrfRadioPtr->setPALevel(paLevel);
    }
    else
        WiFiSM.logEvent("ERROR: NRF Radio is not connected.");
#endif

    for (int i = 0; i < PersistentData.registeredInvertersCount; i++)
    {
        addInverter(
            PersistentData.registeredInverters[i].name,
            PersistentData.registeredInverters[i].serial);  
    }

    Tracer::traceFreeHeap();

    BuiltinLED.setOff();    
}


// Called repeatedly
void loop() 
{
    currentTime = WiFiSM.getCurrentTime();

    uint32_t currentMillis = millis();
    if ((startMillis == 0) || (currentMillis > startMillis + 300000))
    {
        startMillis = currentMillis;
        maxMillis = 0;
        loopCount = 1;
    }
    else
        loopCount++;

    if (lastMillis != 0) maxMillis = std::max(maxMillis, currentMillis - lastMillis);
    lastMillis = currentMillis;

    if (Serial.available())
        handleSerialRequest();

    // Let WiFi State Machine handle initialization and web requests
    // This also calls the onXXX methods below
    WiFiSM.run();
}
