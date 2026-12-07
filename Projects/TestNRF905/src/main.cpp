#include <Arduino.h>
#include <cerrno>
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
//RGBLED BuiltinLED(LED_BUILTIN);
ESPWebServer WebServer(80); // Default HTTP port
WiFiNTP TimeServer;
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

time_t currentTime = 0;


void onTimeServerSynced()
{
}


void onWiFiInitialized()
{
}


void handleHttpEventLogRequest()
{
    Tracer tracer("handleHttpEventLogRequest");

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

    WebServer.send(200, ContentTypeHtml, HttpResponse.c_str());
}


void handleHttpConfigFormRequest()
{
    Tracer tracer("handleHttpConfigFormRequest");

    Html.writeHeader("Settings", Nav);

    Html.writeFormStart("/config", "grid");
    PersistentData.writeHtmlForm(Html);
    Html.writeSubmitButton("Save");
    Html.writeFormEnd();

    if (WiFiSM.shouldPerformAction("reset"))
    {
        Html.writeParagraph("Resetting...");
        WiFiSM.reset();
    }
    else
        Html.writeActionLink("reset", "Reset ESP", currentTime, ButtonClass);

    Html.writeFooter();

    WebServer.send(200, ContentTypeHtml, HttpResponse.c_str());
}


void handleHttpConfigFormPost()
{
    Tracer tracer("handleHttpConfigFormPost");

    PersistentData.parseHtmlFormData([](const String& id) -> String { return WebServer.arg(id); });
    PersistentData.validate();
    PersistentData.writeToEEPROM();

    handleHttpConfigFormRequest();
}


bool parseUnsignedValue(const String& input, int base, uint32_t maxValue, uint32_t& value)
{
    String trimmedInput = input;
    trimmedInput.trim();
    if (input.isEmpty() || trimmedInput != input
        || input.charAt(0) == '+' || input.charAt(0) == '-')
        return false;

    const char* inputPtr = input.c_str();
    char* endPtr;
    errno = 0;
    unsigned long parsedValue = std::strtoul(inputPtr, &endPtr, base);
    if (endPtr == inputPtr || *endPtr != '\0' || errno == ERANGE || parsedValue > maxValue)
        return false;

    value = static_cast<uint32_t>(parsedValue);
    return true;
}


void handleHttpRootRequest()
{
    Tracer tracer("handleHttpRootRequest");

    if (WiFiSM.isInAccessPointMode())
    {
        handleHttpConfigFormRequest();
        return;
    }
    
    String networkIdInput = String("0x") + String(ZehnderDev.getNetworkId(), HEX);
    String fanIdInput = String(ZehnderDev.getFanId());
    String networkSetupMessage;
    String fanSpeedMessage;
    String fanSettingsMessage;
    bool fanSettingsAvailable = false;
    if (WebServer.hasArg("networkId") || WebServer.hasArg("fanId"))
    {
        if (WebServer.hasArg("networkId") && WebServer.hasArg("fanId"))
        {
            networkIdInput = WebServer.arg("networkId");
            fanIdInput = WebServer.arg("fanId");

            uint32_t networkId;
            uint32_t fanId;
            if (parseUnsignedValue(networkIdInput, 16, UINT32_MAX, networkId)
                && parseUnsignedValue(fanIdInput, 10, UINT8_MAX, fanId))
            {
                if (ZehnderDev.setNetwork(networkId, static_cast<uint8_t>(fanId)))
                    networkSetupMessage = "Network settings updated.";
                else
                    networkSetupMessage = "Unable to update network settings.";
            }
            else
                networkSetupMessage = "Invalid network ID or Fan ID.";
        }
        else
            networkSetupMessage = "Enter both a network ID and Fan ID.";
    }

    if (WebServer.hasArg("fanSpeed"))
    {
        uint32_t requestedFanSpeed;
        if (parseUnsignedValue(WebServer.arg("fanSpeed"), 10, 100, requestedFanSpeed))
        {
            if (ZehnderDev.setFanSpeed(static_cast<uint8_t>(requestedFanSpeed)))
            {
                fanSpeedMessage = "Fan speed set.";
                fanSettingsAvailable = true;
            }
            else
                fanSpeedMessage = String("Setting fan speed failed: ") + ZehnderDev.getLastError();
        }
        else
            fanSpeedMessage = "Fan speed must be between 0 and 100.";
    }
    else if (WebServer.hasArg("speedPreset"))
    {
        uint32_t requestedSpeedPreset;
        if (!parseUnsignedValue(WebServer.arg("speedPreset"), 10, 4, requestedSpeedPreset))
            fanSpeedMessage = "Speed preset must be between 0 and 4.";
        else
        {
            String timerInput = WebServer.arg("timer");
            uint32_t requestedTimer = 0;
            if (!timerInput.isEmpty()
                && !parseUnsignedValue(timerInput, 10, UINT8_MAX, requestedTimer))
                fanSpeedMessage = "Timer must be between 0 and 255.";
            else if (requestedTimer == 0)
            {
                if (ZehnderDev.setFanSpeed(static_cast<FanSpeedPreset>(requestedSpeedPreset)))
                {
                    fanSpeedMessage = "Fan speed preset set.";
                    fanSettingsAvailable = true;
                }
                else
                    fanSpeedMessage = String("Setting fan speed preset failed: ") + ZehnderDev.getLastError();
            }
            else
            {
                if (ZehnderDev.setFanSpeed(static_cast<FanSpeedPreset>(requestedSpeedPreset), static_cast<uint8_t>(requestedTimer)))
                {
                    fanSpeedMessage = "Fan speed preset and timer set.";
                    fanSettingsAvailable = true;
                }
                else
                    fanSpeedMessage = String("Setting fan speed preset and timer failed: ") + ZehnderDev.getLastError();
            }
        }
    }

    if (WiFiSM.shouldPerformAction("FanSettings"))
    {
        if (ZehnderDev.getFanSettings())
            fanSettingsAvailable = true;
        else
            fanSettingsMessage = String("Get fan settings failed: ") + ZehnderDev.getLastError();
    }

    Html.writeHeader("Home", Nav);

    if (!networkSetupMessage.isEmpty())
        Html.writeParagraph("%s", networkSetupMessage.c_str());
    if (!fanSpeedMessage.isEmpty())
        Html.writeParagraph("%s", fanSpeedMessage.c_str());

    Html.writeDivStart("flex-container");

    Html.writeSectionStart("Status");
    Html.writeTableStart();
    Html.writeRow("WiFi RSSI", "%d dBm", static_cast<int>(WiFi.RSSI()));
    Html.writeRow("Free Heap", "%0.1f kB", float(ESP.getFreeHeap()) / 1024);
    Html.writeRow("Uptime", "%0.1f days", float(WiFiSM.getUptime()) / SECONDS_PER_DAY);
    Html.writeTableEnd();
    Html.writeSectionEnd();

    Html.writeSectionStart("Network");
    Html.writeFormStart("/", "grid");
    Html.writeTextBox("networkId", "Network ID (hex)", networkIdInput, 10);
    Html.writeTextBox("fanId", "Fan ID", fanIdInput, 3, "number");
    Html.writeSubmitButton("Set network");
    Html.writeFormEnd();
    Html.writeSectionEnd();

    Html.writeSectionStart("Fan settings");
    Html.writeFormStart("/", "grid");
    Html.writeNumberBox("fanSpeed", "Fan speed (%)", ZehnderDev.fanSettings.percentage, 0, 100);
    Html.writeSubmitButton("Set fan speed (%)");
    Html.writeFormEnd();

    Html.writeFormStart("/", "grid");
    Html.writeNumberBox("speedPreset", "Speed preset", static_cast<uint8_t>(ZehnderDev.fanSettings.speedPreset), 0, 4);
    Html.writeTextBox("timer", "Timer (optional)", String(ZehnderDev.fanSettings.timer), 3, "number");
    Html.writeSubmitButton("Set speed preset");
    Html.writeFormEnd();
    if (!fanSettingsMessage.isEmpty())
        Html.writeParagraph("%s", fanSettingsMessage.c_str());
    if (fanSettingsAvailable)
    {
        Html.writeTableStart();
        Html.writeRow("Estimated power", "%0.1f W", ZehnderDev.fanSettings.getPowerEstimate());
        Html.writeTableEnd();
    }
    Html.writeActionLink("FanSettings", "Get fan settings", currentTime, ButtonClass);
    Html.writeSectionEnd();

    Html.writeSectionStart("Test");

    if (WiFiSM.shouldPerformAction("Advertise"))
    {
        // Simulate a fan advertisement
        ZehnderFrame frame
        {
            .rxType = ZehnderDeviceType::RemoteControl,
            .rxId = 0x12,
            .txType = ZehnderDeviceType::Fan,
            .txId = 0x34,
            .frameType = ZehnderFrameType::NetworkJoinOpen,
            .paramCount = 0,
            .params = {}
        };
        frame.setNetworkId(0x12345678);

        NRF905Radio.writeTxAddress(ZEHNDER_DISCOVERY_ADDRESS);
        NRF905Radio.writeTxPayload(&frame, sizeof(frame));
        if (NRF905Radio.transmit(1000))
            Html.writeParagraph("Transmit OK");
        else
            Html.writeParagraph("Transmit timeout");
    }
    Html.writeActionLink("Advertise", "Advertise", currentTime, ButtonClass);

    if (WiFiSM.shouldPerformAction("Discover"))
    {
        if (ZehnderDev.discoverNetwork())
            Html.writeParagraph("Discovered network %u", ZehnderDev.getNetworkId());
        else
            Html.writeParagraph("Discovery failed: %s", ZehnderDev.getLastError().c_str());
    }
    Html.writeActionLink("Discover", "Discover", currentTime, ButtonClass);

    if (WiFiSM.shouldPerformAction("Register"))
    {
        if (ZehnderDev.registerDevice())
            Html.writeParagraph("Device registered.");
        else
            Html.writeParagraph("Registration failed: %s", ZehnderDev.getLastError().c_str());
    }
    Html.writeActionLink("Register", "Register", currentTime, ButtonClass);

    Html.writeSectionEnd();

    Html.writeDivEnd();
    Html.writeFooter();

    WebServer.send(200, ContentTypeHtml, HttpResponse.c_str());
}


void handleSerialRequest()
{
    Tracer tracer("handleSerialRequest");

    String cmd = Serial.readStringUntil('\n');
    cmd.trim();
    Serial.println(cmd);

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

    PersistentData.begin();
    TimeServer.begin(PersistentData.ntpServer);
    Html.setTitlePrefix(PersistentData.hostName);
    
    Nav.menuItems =
    {
        MenuItem
        {
            .icon = Files[HomeIcon],
            .label = "Home",
            .handler = handleHttpRootRequest,
            .postHandler = handleHttpRootRequest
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
            .icon = Files[SettingsIcon],
            .label = "Settings",
            .urlPath ="config",
            .handler = handleHttpConfigFormRequest,
            .postHandler = handleHttpConfigFormPost
        },
    };
    Nav.registerHttpHandlers(WebServer);

    WiFiSM.registerStaticFiles(Files, _LastFile);
    WiFiSM.on(WiFiInitState::TimeServerSynced, onTimeServerSynced);
    WiFiSM.on(WiFiInitState::Initialized, onWiFiInitialized);
    WiFiSM.begin(PersistentData.wifiSSID, PersistentData.wifiKey, PersistentData.hostName);

    if (SPI.begin(SPI_SCK_PIN, SPI_MISO_PIN, SPI_MOSI_PIN))
    {
        if (!ZehnderDev.begin(ZehnderDeviceType::RemoteControl, 1))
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
