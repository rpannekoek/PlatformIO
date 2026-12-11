#include <Arduino.h>
#include <ArduinoJson.h>
#include <cstdlib>
#include <ESPWiFi.h>
#include <ESPWebServer.h>
#include <ESPFileSystem.h>
#include <WiFiNTP.h>
#include <WiFiFTP.h>
#include <TimeUtils.h>
#include <Tracer.h>
#include <StringBuilder.h>
#include <LED.h>
#include <Log.h>
#include <WiFiStateMachine.h>
#include <HtmlWriter.h>
#include <Navigation.h>
#include <Zehnder.h>
#include "Constants.h"
#include "PersistentData.h"
#include "FanLogEntry.h"
#include "DayStats.h"

constexpr int HTTP_OK = 200;
constexpr int HTTP_BAD_REQUEST = 400;
constexpr int HTTP_SERVER_ERROR = 500;

enum FileId
{
    Logo,
    Styles,
    HomeIcon,
    GraphIcon,
    LogFileIcon,
    SettingsIcon,
    UploadIcon,
    ToolIcon,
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
    "Tool.svg"
};

SimpleLED BuiltinLED(LED_BUILTIN, true);
ESPWebServer WebServer(80); // Default HTTP port
WiFiNTP TimeServer;
WiFiFTPClient FTPClient(FTP_TIMEOUT_MS);
StringBuilder HttpResponse(HTTP_RESPONSE_BUFFER_SIZE);
HtmlWriter Html(HttpResponse, Files[Logo], Files[Styles]);
StringLog EventLog(MAX_EVENT_LOG_SIZE, 128);
WiFiStateMachine WiFiSM(BuiltinLED, TimeServer, WebServer, EventLog);
Navigation Nav;
nRF905 NRF905Radio(
    BuiltinLED,
    SPI,
    NRF905_CS_PIN,
    NRF905_CE_PIN,
    NRF905_PWR_PIN,
    NRF905_TXEN_PIN,
    NRF905_DR_PIN,
    NRF905_CD_PIN);
ZehnderDevice ZehnderDev(NRF905Radio);

StaticLog<FanLogEntry> FanLog(FAN_LOG_SIZE);
FanLogEntry NewFanLogEntry;
FanLogEntry* lastFanLogEntryPtr = nullptr;
int fanLogEntriesToSync = 0;

StaticLog<DayStats> DayStatsLog(DAY_STATS_LOG_SIZE);
DayStats* lastDayStatsEntryPtr = nullptr;
time_t lastDayStatsUpdateTime = 0;

time_t currentTime = 0;
time_t fanPollTime = 0;
time_t syncFTPTime = 0;
time_t lastFTPSyncTime = 0;

void writeFanLogCsv(Print& output, int entriesFromEnd)
{
    StaticLog<FanLogEntry>::iterator logEntryIterator =
        (entriesFromEnd < 0 || entriesFromEnd > FanLog.count())
            ? FanLog.end()
            : FanLog.at(-entriesFromEnd);

    while (logEntryIterator != FanLog.end())
    {
        logEntryIterator->writeCsv(output);
        ++logEntryIterator;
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

    auto dataWriter = [printTo](Print& output)
    {
        if (fanLogEntriesToSync != 0)
        {
            writeFanLogCsv(output, fanLogEntriesToSync);
            fanLogEntriesToSync = 0;
        }
        else if (printTo != nullptr)
            printTo->println("Nothing to sync.");
        return true;
    };

    String filename = PersistentData.hostName;
    filename += ".csv";
    FTPClient.appendAsync(filename, dataWriter);

   if (printTo == nullptr) return true; // Run async

    // Run synchronously
    bool success = FTPClient.run();
    if (success) lastFTPSyncTime = currentTime;
    return success;
}


void onTimeServerSynced()
{
    currentTime = TimeServer.getCurrentTime();
}


void updateFanLog()
{
    NewFanLogEntry.time = currentTime;
    NewFanLogEntry.fanSettings = ZehnderDev.fanSettings;

    if ((lastFanLogEntryPtr == nullptr) || !NewFanLogEntry.isSimilarTo(*lastFanLogEntryPtr))
    {
        lastFanLogEntryPtr = FanLog.add(NewFanLogEntry);
        fanLogEntriesToSync = std::min(fanLogEntriesToSync + 1, FAN_LOG_SIZE);
        if (PersistentData.isFTPEnabled())
        {
            if (fanLogEntriesToSync == 1)
                syncFTPTime = currentTime + FTP_FORCE_SYNC_INTERVAL;
            else if (fanLogEntriesToSync == PersistentData.ftpSyncEntries)
                syncFTPTime = currentTime;
        }
    }
}


void updateDayStats()
{
    if (lastDayStatsEntryPtr == nullptr || currentTime > lastDayStatsEntryPtr->dayStartTime + SECONDS_PER_DAY)
    {
        DayStats newDayStatsEntry
        {
            .dayStartTime = getStartOfDay(currentTime)
        };
        lastDayStatsEntryPtr = DayStatsLog.add(newDayStatsEntry);
    }
    else
    {
        float power = ZehnderDev.fanSettings.getPowerEstimate();
        uint32_t duration = currentTime - lastDayStatsUpdateTime;
        lastDayStatsEntryPtr->update(duration, power, PersistentData.fanPowerThreshold);
    }

    lastDayStatsUpdateTime = currentTime;
}


void onWiFiInitialized()
{
    if ((currentTime >= fanPollTime) && ZehnderDev.getNetworkId() != 0)
    {
        fanPollTime = currentTime + SECONDS_PER_MINUTE;
        if (ZehnderDev.getFanSettings())
        {
            updateFanLog();
            updateDayStats();
        }
        else
            WiFiSM.logEvent("Zehnder: %s", ZehnderDev.getLastError().c_str());
    }

    if (!WiFiSM.isConnected()) return;

    if ((syncFTPTime != 0) && (currentTime >= syncFTPTime))
    {
        trySyncFTP(nullptr); // Start async FTP
        syncFTPTime = 0;
    }
    else if (FTPClient.runAsync())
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
    FanLogEntry::writeCsvHeader(HttpResponse);
    Html.writePreEnd();

    Html.writeFooter();
}


void handleHttpEventLogRequest()
{
    Tracer tracer("handleHttpEventLogRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    Html.writeHeader("Event log", Nav);

    if (WiFiSM.shouldPerformAction("clear"))
    {
        EventLog.clear();
        WiFiSM.logEvent("Event log cleared.");
    }

    for (const char* event : EventLog)
        Html.writeDiv("%s", event);

    Html.writeActionLink("clear", "Clear event log", currentTime, ButtonClass);
    Html.writeFooter();
}


void handleHttpDebugRequest()
{
    Tracer tracer("handleHttpDebugRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    Html.writeHeader("Debug", Nav);

    Html.writeParagraph("%d packets received", NRF905Radio.receivedPackets.size());
    Html.writePreStart();
    for (const nRF905Packet& packet : NRF905Radio.receivedPackets)
        packet.writeHexDump(HttpResponse);
    Html.writePreEnd();

    Html.writeFooter();
}


void handleHttpFanLogRequest()
{
    Tracer tracer("handleHttpFanLogRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    Html.writeHeader("Fan Log", Nav);

    int currentPage = WebServer.hasArg("page") ? WebServer.arg("page").toInt() : 0;
    int totalPages = (FanLog.count() > 0) ? ((FanLog.count() - 1)/ FAN_LOG_PAGE_SIZE) + 1 : 1;
    Html.writePager(totalPages, currentPage);

    Html.writeTableStart();
    FanLogEntry::writeHtmlHeader(Html);

    StaticLog<FanLogEntry>::iterator logEntryIterator = (currentPage >= totalPages)
        ? FanLog.end()
        : FanLog.at(std::max(currentPage, 0) * FAN_LOG_PAGE_SIZE);

    for (int i = 0; (i < FAN_LOG_PAGE_SIZE) && (logEntryIterator != FanLog.end()); i++, ++logEntryIterator)
    {
        logEntryIterator->writeHtml(Html);
    }

    Html.writeTableEnd();
    Html.writeFooter();
}


bool parseFanSpeedPreset(const String& name, FanSpeedPreset& preset)
{
    if (name.equalsIgnoreCase("Low"))
        preset = FanSpeedPreset::Low;
    else if (name.equalsIgnoreCase("Medium"))
        preset = FanSpeedPreset::Medium;
    else if (name.equalsIgnoreCase("High"))
        preset = FanSpeedPreset::High;
    else if (name.equalsIgnoreCase("Max"))
        preset = FanSpeedPreset::Max;
    else
        return false;

    return true;
}


bool parseUnsignedValue(const String& value, uint8_t maximum, uint8_t& result)
{
    const char* valuePtr = value.c_str();
    if (*valuePtr < '0' || *valuePtr > '9') return false;

    char* endPtr;
    long parsed = std::strtol(valuePtr, &endPtr, 10);
    if (*endPtr != '\0' || parsed > maximum) return false;

    result = static_cast<uint8_t>(parsed);
    return true;
}


int handleSpeedChangeRequest(String& errorMessage)
{
    if (WebServer.args() == 0) return HTTP_OK;

    int percentageCount = 0;
    int presetCount = 0;
    int timerCount = 0;
    for (int i = 0; i < WebServer.args(); i++)
    {
        String argumentName = WebServer.argName(i);
        if (argumentName == "percentage")
            percentageCount++;
        else if (argumentName == "preset")
            presetCount++;
        else if (argumentName == "timer")
            timerCount++;
        else
        {
            errorMessage = "Unsupported query parameter";
            return HTTP_BAD_REQUEST;
        }
    }

    if (percentageCount > 1 || presetCount > 1 || timerCount > 1)
    {
        errorMessage = "Duplicate query parameter";
        return HTTP_BAD_REQUEST;
    }

    if ((!percentageCount && !presetCount)
        || (timerCount && !presetCount)
        || (percentageCount && presetCount))
    {
        errorMessage = "Specify percentage, preset, or preset with timer";
        return HTTP_BAD_REQUEST;
    }

    bool success;
    if (presetCount > 0)
    {
        FanSpeedPreset preset;
        if (!parseFanSpeedPreset(WebServer.arg("preset"), preset))
        {
            errorMessage = "preset must be Low, Medium, High, or Max";
            return HTTP_BAD_REQUEST;
        }

        if (timerCount > 0)
        {
            uint8_t timer;
            if (!parseUnsignedValue(WebServer.arg("timer"), UINT8_MAX, timer))
            {
                errorMessage = "timer must be an integer from 0 to 255";
                return HTTP_BAD_REQUEST;
            }
            success = ZehnderDev.setFanSpeed(preset, timer);
        }
        else
            success = ZehnderDev.setFanSpeed(preset);
    }
    else
    {
        uint8_t percentage;
        if (!parseUnsignedValue(WebServer.arg("percentage"), 100, percentage))
        {
            errorMessage = "percentage must be an integer from 0 to 100";
            return HTTP_BAD_REQUEST;
        }
        success = ZehnderDev.setFanSpeed(percentage);
    }

    if (!success)
    {
        errorMessage = "Zehnder: ";
        errorMessage += ZehnderDev.getLastError();
        return HTTP_SERVER_ERROR;
    }

    WiFiSM.logEvent(
        "Fan speed changed to %s (%u%%)",
        ZehnderDev.fanSettings.getSpeedPresetName(),
        ZehnderDev.fanSettings.percentage);

    return HTTP_OK;
}


void handleHttpFanSettingsJsonRequest()
{
    Tracer tracer("handleHttpFanSettingsJsonRequest");

    JsonDocument document;
    String errorMessage;
    int statusCode = handleSpeedChangeRequest(errorMessage);
    if (statusCode != HTTP_OK)
        document["error"] = errorMessage;
    else
    {
        const FanSettings& fanSettings = ZehnderDev.fanSettings;
        document["percentage"] = fanSettings.percentage;
        document["preset"] = fanSettings.getSpeedPresetName();
        document["timer"] = fanSettings.timer;
    }

    String json;
    serializeJson(document, json);
    WebServer.send(statusCode, ContentTypeJson, json);
}

void handleDiscovery()
{
    Tracer tracer("handleDiscovery");

    if (ZehnderDev.discoverNetwork())
    {
        Html.writeParagraph(
            "Discovered Network ID: %08X. Fan ID: %d",
            ZehnderDev.getNetworkId(),
            ZehnderDev.getFanId());

        PersistentData.networkId = ZehnderDev.getNetworkId();
        PersistentData.writeToEEPROM();

        if (ZehnderDev.registerDevice())
            Html.writeParagraph("Device registered successfully.");
        else
            Html.writeParagraph("Registration failed: %s", ZehnderDev.getLastError().c_str());
    }
    else
        Html.writeParagraph("Discovery failed: %s", ZehnderDev.getLastError().c_str());
}

void handleHttpConfigFormRequest()
{
    Tracer tracer("handleHttpConfigFormRequest");
    ChunkedResponse response(HttpResponse, WebServer, ContentTypeHtml);

    Html.writeHeader("Settings", Nav);

    Html.writeFormStart("/config", "grid");
    PersistentData.writeHtmlForm(Html);
    Html.writeSubmitButton("Save");
    Html.writeFormEnd();

    if (PersistentData.networkId == 0)
    {
        if (WiFiSM.shouldPerformAction("discover"))
            handleDiscovery();
        else
        {
            Html.writeParagraph(
                "To prepare the fan for discovery, unplug it for a few seconds, then plug it back in. "
                "Wait for it to start up, then select the button below to begin discovery.");
            Html.writeActionLink("discover", "Fan is ready", currentTime, ButtonClass);
        }
    }

    if (WiFiSM.shouldPerformAction("reset"))
    {
        Html.writeParagraph("Resetting...");
        WiFiSM.reset();
    }
    else
        Html.writeActionLink("reset", "Reset ESP", currentTime, ButtonClass);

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

    const char* ftpSync;
    if (!PersistentData.isFTPEnabled())
        ftpSync = "Disabled";
    else if (lastFTPSyncTime == 0)
        ftpSync = "Not yet";
    else
        ftpSync = formatTime("%H:%M", lastFTPSyncTime);

    Html.writeDivStart("flex-container");

    Html.writeSectionStart("Status");
    Html.writeTableStart();
    Html.writeRow("WiFi RSSI", "%d dBm", static_cast<int>(WiFi.RSSI()));
    Html.writeRow("Free Heap", "%0.1f kB", float(ESP.getFreeHeap()) / 1024);
    Html.writeRow("Uptime", "%0.1f days", float(WiFiSM.getUptime()) / SECONDS_PER_DAY);
    Html.writeRow("FTP Sync", ftpSync);
    Html.writeRow("Sync entries", "%d / %d", fanLogEntriesToSync, PersistentData.ftpSyncEntries);
    Html.writeTableEnd();
    Html.writeSectionEnd();

    if (ZehnderDev.getNetworkId() != 0)
    {
        Html.writeSectionStart("Fan settings");
        if (WiFiSM.shouldPerformAction("auto"))
        {
            if (ZehnderDev.setFanSpeed(0))
                WiFiSM.logEvent(
                    "Fan speed changed to %s (%u%%)",
                    ZehnderDev.fanSettings.getSpeedPresetName(),
                    ZehnderDev.fanSettings.percentage);
            else
                Html.writeParagraph("Unable to set Auto fan speed: %s", ZehnderDev.getLastError().c_str());
        }
        FanSettings& fanSettings = ZehnderDev.fanSettings;
        Html.writeTableStart();
        Html.writeRow("Speed", "%u%%", fanSettings.percentage);
        Html.writeRow("Preset", "%s", fanSettings.getSpeedPresetName());
        Html.writeRow("Timer", "%s", fanSettings.formatTimer());
        Html.writeRow("Power", "%0.1f W", fanSettings.getPowerEstimate());
        Html.writeTableEnd();
        if (fanSettings.speedPreset != FanSpeedPreset::Auto)
            Html.writeActionLink("auto", "Set Auto", currentTime, ButtonClass);
        Html.writeSectionEnd();
    }

    Html.writeSectionStart("Statistics per day");
    Html.writeTableStart();
    DayStats::writeHtmlHeader(Html);
    for (const DayStats& dayStats : DayStatsLog)
        dayStats.writeHtml(Html);
    Html.writeTableEnd();
    Html.writeSectionEnd();

    Html.writeDivEnd();
    Html.writeFooter();
}


void handleSerialRequest()
{
    Tracer tracer("handleSerialRequest");

    String cmd = Serial.readStringUntil('\n');
    cmd.trim();
    Serial.println(cmd);

    if (cmd.startsWith("testFTP"))
    {
        // Force async FTP
        syncFTPTime = currentTime;
    }
}


// Boot code
void setup() 
{
#ifdef DEBUG_ESP_PORT
    DEBUG_ESP_PORT.begin(DEBUG_BAUDRATE);
    DEBUG_ESP_PORT.setDebugOutput(true);
    DEBUG_ESP_PORT.println();
    Tracer::traceTo(DEBUG_ESP_PORT);
    Tracer::traceFreeHeap();
#endif

    BuiltinLED.begin();
    EventLog.begin();

    PersistentData.begin();
    TimeServer.begin(PersistentData.ntpServer);
    Html.setTitlePrefix(PersistentData.hostName);
    
    Nav.menuItems =
    {
        MenuItem
        {
            .icon = Files[HomeIcon],
            .label = "Home",
            .handler = handleHttpRootRequest            
        },
        MenuItem
        {
            .icon = Files[LogFileIcon],
            .label = "Event log",
            .urlPath ="events",
            .handler = handleHttpEventLogRequest
        },
        MenuItem
        {
            .icon = Files[GraphIcon],
            .label = "Fan log",
            .urlPath ="fanlog",
            .handler = handleHttpFanLogRequest
        },
        MenuItem
        {
            .icon = Files[UploadIcon],
            .label = "FTP Sync",
            .urlPath = "sync",
            .handler= handleHttpSyncFTPRequest
        },
        MenuItem
        {
            .icon = Files[ToolIcon],
            .label = "Debug",
            .urlPath = "debug",
            .handler = handleHttpDebugRequest
        },
        MenuItem
        {
            .icon = Files[SettingsIcon],
            .label = "Settings",
            .urlPath ="config",
            .handler = handleHttpConfigFormRequest,
            .postHandler = handleHttpConfigFormPost
        },
    };
    Nav.registerHttpHandlers(WebServer);
    WebServer.on("/json", handleHttpFanSettingsJsonRequest);

    WiFiSM.registerStaticFiles(Files, _LastFile);
    WiFiSM.on(WiFiInitState::TimeServerSynced, onTimeServerSynced);
    WiFiSM.on(WiFiInitState::Initialized, onWiFiInitialized);
    WiFiSM.scanAccessPoints();
    WiFiSM.begin(PersistentData.wifiSSID, PersistentData.wifiKey, PersistentData.hostName);

    if (SPI.begin(SPI_SCK_PIN, SPI_MISO_PIN, SPI_MOSI_PIN))
    {
        if (ZehnderDev.begin(ZehnderDeviceType::RemoteControl, 1))
        {
            if (PersistentData.networkId != 0)
            {
                ZehnderDev.setNetwork(PersistentData.networkId);
                WiFiSM.logEvent("Zehnder initialized. Network ID: %08X", ZehnderDev.getNetworkId());
            }
            NRF905Radio.setModePowerDown();
        }
        else
            WiFiSM.logEvent("Zehnder: %s", ZehnderDev.getLastError().c_str());
    }
    else
        WiFiSM.logEvent("Unable to initialize SPI");

    Tracer::traceFreeHeap();

    BuiltinLED.setOff();    
}


// Called repeatedly
void loop() 
{
    currentTime = WiFiSM.getCurrentTime();

    WiFiSM.run();

    NRF905Radio.loop();

    if (Serial.available())
        handleSerialRequest();
}
