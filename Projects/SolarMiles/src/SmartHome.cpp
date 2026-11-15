#include <Tracer.h>
#include <TimeUtils.h>
#include <ArduinoJson.h>
#include <SPIFFS.h>
#include <algorithm>
#include <cmath>
#include "SmartHome.h"

constexpr char ENERGY_OFFSETS_FILE[] = "/energy-offsets.json";

constexpr size_t NUM_SMARTTHINGS_CAPABILITIES = 4;

const char* _smartThingsCapabilities[] = 
{
    "switch",
    "powerMeter",
    "energyMeter",
    "powerConsumptionReport"
};

const char* _smartHomeStateLabels[] =
{ 
    "Uninitialized",
    "Initialized",
    "Connecting Fritzbox",
    "Discovering Fritz Devices",
    "Discovering SmartThings",
    "Discovering Onecta",
    "Ready"
};

const char* _smartDeviceStateLabels[] = { "Unknown", "Off", "On" };


const char* SmartHomeClass::getStateLabel()
{
    return _smartHomeStateLabels[(int)_state];
}


void SmartHomeClass::setState(SmartHomeState newState)
{
    _state = newState;
    _stateChangeMillis = millis();
    _logger.logEvent("SmartHome: %s", getStateLabel());
}


bool SmartHomeClass::scheduleRetry()
{
    _nextActionMillis = millis() + SH_RETRY_DELAY_MS;
    if (_nextActionMillis < _stateChangeMillis + SH_RETRY_TIMEOUT_MS)
        return true;
    _nextActionMillis = 0;
    _logger.logEvent("SmartHome: %s retry timeout", getStateLabel());
    return false;
}


bool SmartHomeClass::useFritzbox(const char* host, const char* user, const char* password)
{
    Tracer tracer("SmartHomeClass::useFritzbox", host);

    _fritzboxPtr = new TR064(49000, host, user, password, 2048);
    _fritzboxPtr->debug_level = TR064::LoggingLevels::DEBUG_WARNING;
    return true;
}


bool SmartHomeClass::useSmartThings(const char* pat)
{
    Tracer tracer("SmartHomeClass::useSmartThings", pat);

    _smartThingsPtr = new SmartThingsClient(pat, _logger);
    return true;
}


bool SmartHomeClass::useOnecta(
    const char* clientId,
    const char* clientSecret,
    char* refreshToken,
    std::function<void(void)> onTokenRefresh)
{
    Tracer tracer("SmartHomeClass::useOnecta", clientId);

    _onectaPtr = new OnectaClient(clientId, clientSecret, refreshToken, _logger);
    _onectaPtr->onTokenRefresh(onTokenRefresh);

    return true;
}

bool SmartHomeClass::useHomeWizard(const std::vector<HomeWizardDevice>& energySockets)
{
    Tracer tracer("SmartHomeClass::useHomeWizard");

    bool success = true;
    for (const HomeWizardDevice& energySocket : energySockets)
    {
        HomeWizardSmartPlug* smartPlugPtr = new HomeWizardSmartPlug(energySocket, _logger);
        if (!smartPlugPtr->begin())
        {
            _logger.logEvent(
                "HomeWizardSmartPlug '%s': initialization failed",
                energySocket.name.c_str());
            delete smartPlugPtr;
            success = false;
            continue;
        }

        addDevice(smartPlugPtr);
    }

    return success;
}


void SmartHomeClass::addDevice(SmartDevice* devicePtr)
{
    devicePtr->energyOffset = getEnergyOffset(devicePtr->uid);
    devicePtr->energy = devicePtr->energyOffset;
    devices.push_back(devicePtr);
}


float SmartHomeClass::getEnergyOffset(const String& uid) const
{
    std::map<String, float>::const_iterator offset = _energyOffsets.find(uid);
    if (offset != _energyOffsets.end())
        return offset->second;

    return 0;
}


bool SmartHomeClass::loadEnergyOffsets()
{
    Tracer tracer("SmartHomeClass::loadEnergyOffsets");

    if (!SPIFFS.exists(ENERGY_OFFSETS_FILE))
        return true; // No offsets to load, but not an error.

    File file = SPIFFS.open(ENERGY_OFFSETS_FILE, FILE_READ);
    if (!file)
    {
        _logger.logEvent("SmartHome: Cannot open '%s'", ENERGY_OFFSETS_FILE);
        return false;
    }

    TRACE(
        "SmartHome: Loading energy offsets from '%s' (%d bytes)\n",
        ENERGY_OFFSETS_FILE,
        file.size());

    JsonDocument document;
    DeserializationError error = deserializeJson(document, file);
    file.close();
    if (error)
    {
        _logger.logEvent(
            "SmartHome: Invalid JSON '%s': %s",
            ENERGY_OFFSETS_FILE,
            error.c_str());
        return false;
    }

    JsonVariantConst jsonOffsetsValue = document["offsets"];
    if (!jsonOffsetsValue.is<JsonObjectConst>())
    {
        _logger.logEvent("SmartHome: Invalid format in '%s'", ENERGY_OFFSETS_FILE);
        return false;
    }

    JsonObjectConst jsonOffsets = jsonOffsetsValue.as<JsonObjectConst>();
    for (JsonPairConst entry : jsonOffsets)
    {
        String uid = entry.key().c_str();
        JsonVariantConst energyOffsetValue = entry.value();
        float energyOffset = energyOffsetValue.as<float>();
        TRACE("Energy offset '%s' = %0.2f Wh\n", uid.c_str(), energyOffset);

        if (uid.isEmpty()
            || (!energyOffsetValue.is<float>()
                && !energyOffsetValue.is<int>()
                && !energyOffsetValue.is<unsigned int>()))
        {
            _logger.logEvent("SmartHome: Invalid value in '%s'", ENERGY_OFFSETS_FILE);
            return false;
        }

        if (!std::isfinite(energyOffset) || energyOffset < 0)
        {
            _logger.logEvent("SmartHome: Invalid value in '%s'", ENERGY_OFFSETS_FILE);
            return false;
        }

        _energyOffsets[uid] = energyOffset;
    }

    return true;
}


bool SmartHomeClass::saveEnergyOffsets()
{
    Tracer tracer("SmartHomeClass::saveEnergyOffsets");

    JsonDocument document;
    JsonObject jsonOffsets = document["offsets"].to<JsonObject>();
    for (const std::pair<const String, float>& offset : _energyOffsets)
        jsonOffsets[offset.first] = offset.second;

    if (document.overflowed())
    {
        _logger.logEvent("SmartHome: JSON memory exhausted");
        return false;
    }

    File file = SPIFFS.open(ENERGY_OFFSETS_FILE, FILE_WRITE);
    if (!file)
    {
        _logger.logEvent("SmartHome: Cannot open '%s' for writing", ENERGY_OFFSETS_FILE);
        return false;
    }

    size_t writtenBytes = serializeJson(document, file);
    file.flush();
    size_t fileSize = file.size();
    file.close();
    if (writtenBytes == 0 || writtenBytes != fileSize)
    {
        removeEnergyOffsets();
        _logger.logEvent("SmartHome: Incomplete write to '%s'", ENERGY_OFFSETS_FILE);
        return false;
    }

    return true;
}


void SmartHomeClass::removeEnergyOffsets()
{
    Tracer tracer("SmartHomeClass::removeEnergyOffsets");

    _energyOffsets.clear();
    if (SPIFFS.exists(ENERGY_OFFSETS_FILE) && !SPIFFS.remove(ENERGY_OFFSETS_FILE))
        _logger.logEvent("SmartHome: Cannot remove '%s'", ENERGY_OFFSETS_FILE);
}


bool SmartHomeClass::resetEnergy()
{
    Tracer tracer("SmartHomeClass::resetEnergy");

    if (devices.empty())
        return false;

    if (_devicesMutex != nullptr)
        xSemaphoreTake(_devicesMutex, portMAX_DELAY);

    _energyOffsets.clear();
    for (SmartDevice* devicePtr : devices)
    {
        _energyOffsets[devicePtr->uid] = devicePtr->energy;
        devicePtr->energyOffset = devicePtr->energy;
    }

    bool success = saveEnergyOffsets();

    if (_devicesMutex != nullptr)
        xSemaphoreGive(_devicesMutex);

    return success;
}


bool SmartHomeClass::sortDevicesByEnergy()
{
    if (_state != SmartHomeState::Ready  || _devicesMutex == nullptr)
        return false;

    xSemaphoreTake(_devicesMutex, portMAX_DELAY);

    std::stable_sort(
        devices.begin(),
        devices.end(),
        [](const SmartDevice* firstDevicePtr, const SmartDevice* secondDevicePtr)
        {
            return firstDevicePtr->getNetEnergy() > secondDevicePtr->getNetEnergy();
        });
    _currentDeviceIndex = 0;

    xSemaphoreGive(_devicesMutex);
    return true;
}


bool SmartHomeClass::begin(float powerThreshold, uint32_t powerOffDelay, uint32_t pollInterval)
{
    Tracer tracer("SmartHomeClass::begin");

    if (_devicesMutex == nullptr)
    {
        _logger.logEvent("SmartHome: Unable to create device mutex");
        return false;
    }

    _powerThreshold = powerThreshold;
    _powerOffDelay = powerOffDelay;
    _pollInterval = pollInterval;
    _currentDeviceIndex = 0;
    _currentFritzDeviceIndex = 0;
    _nextActionMillis = 0;

    _energyOffsets.clear();
    if (SPIFFS.totalBytes() == 0)
        _logger.logEvent("SmartHome: SPIFFS is unavailable");
    else if (!loadEnergyOffsets())
        removeEnergyOffsets();

    // HomeWizard devices are already added in useHomeWizard(), but they are not configured yet.
    for (SmartDevice* devicePtr : devices)
    {
        devicePtr->energyOffset = getEnergyOffset(devicePtr->uid);
        devicePtr->energy = devicePtr->energyOffset;
        devicePtr->powerThreshold = powerThreshold;
        devicePtr->powerOffDelay = powerOffDelay;
    }

    if (_fritzboxPtr != nullptr)
        setState(SmartHomeState::ConnectingFritzbox);
    else if (_smartThingsPtr != nullptr)
        setState(SmartHomeState::DiscoveringSmartThings);
    else if (_onectaPtr != nullptr)
        setState(SmartHomeState::DiscoveringOnectaDevices);
    else if (!devices.empty())
    {
        // Only HomeWizard devices are used, so we can go directly to Ready state
        setState(SmartHomeState::Ready);
    }
    else
        setState(SmartHomeState::Initialized);

    BaseType_t res = xTaskCreatePinnedToCore(
        run,
        "SmartHome",
        6144, // Stack size
        this,
        3, // Priority
        &_taskHandle,
        PRO_CPU_NUM); // Run on Core #0

    if (res != pdPASS)
    {
        _logger.logEvent("SmartHome: xTaskCreate returned %d\n", res);
        setState(SmartHomeState::Uninitialized);
        return false;
    }

    return true;
}


void SmartHomeClass::writeHtml(HtmlWriter& html)
{
    html.writeDivStart("flex-container");

    html.writeSectionStart("Status");
    html.writeTableStart();
    html.writeRow("State", "%s", getStateLabel());
    if (_fritzboxPtr != nullptr)
        html.writeRow("Fritzbox", "%d ms", _fritzboxPtr->responseTimeMs());
    if (_smartThingsPtr != nullptr)
        html.writeRow("SmartThings", "%d ms", _smartThingsPtr->responseTimeMs());
    if (_onectaPtr != nullptr)
        html.writeRow(
            "Onecta",
            "<div>%d ms</div><div>%d / %d</div><div>%s</div>",
            _onectaPtr->responseTimeMs(),
            _onectaPtr->rateLimitRemaining(),
            _onectaPtr->rateLimitPerDay(),
            formatTime("%H:%M:%S", _onectaPtr->requestAfter()));
    html.writeRow("Free Heap", "%0.1f kB", float(ESP.getMaxAllocHeap()) / 1024);

    html.writeTableEnd();
    html.writeSectionEnd();

    html.writeSectionStart("Devices");
    html.writeTableStart();
    SmartDevice::writeHeader(html);
    if (_devicesMutex != nullptr)
        xSemaphoreTake(_devicesMutex, portMAX_DELAY);
    int i = 0;
    for (SmartDevice* smartDevicePtr : devices)
        smartDevicePtr->writeRow(html, i++ ==_currentDeviceIndex);
    html.writeTableEnd();

    if (_state == SmartHomeState::Ready && !devices.empty())
    {
        html.writeActionLink(sortDevicesByEnergyAction);
        html.writeActionLink(resetEnergyAction);
    }
    if (_devicesMutex != nullptr)
        xSemaphoreGive(_devicesMutex);

    html.writeSectionEnd();

    html.writeSectionStart("Energy log");
    html.writeTableStart();
    SmartDeviceEnergyLogEntry::writeHeader(html);
    for (SmartDeviceEnergyLogEntry& logEntry : energyLog)
        logEntry.writeRow(html);
    html.writeTableEnd();
    html.writeSectionEnd();

    html.writeDivEnd();
    html.writeFooter();
}


void SmartHomeClass::writeEnergyLogCsv(Print& output, bool onlyEntriesToSync)
{
    if (onlyEntriesToSync)
    {
        for (auto i = energyLog.at(-logEntriesToSync); i != energyLog.end(); ++i)
            i->writeCsv(output);
    }
    else
    {
        for (SmartDeviceEnergyLogEntry& logEntry : energyLog)
            logEntry.writeCsv(output);
    }
}


void SmartHomeClass::run(void* taskParam)
{
    SmartHomeClass* instancePtr = static_cast<SmartHomeClass*>(taskParam); 
    while (true)
    {
        instancePtr->runStateMachine();
        delay(100);
    }
}

void SmartHomeClass::runStateMachine()
{
    uint32_t currentMillis = millis();
    if ((currentMillis < _nextActionMillis) || !isHostReady()) return;

    switch (_state)
    {
        case SmartHomeState::ConnectingFritzbox:
            _isAwaiting = true;
            _fritzboxPtr->init();
            _isAwaiting = false;
            if (_fritzboxPtr->state() == TR064_SERVICES_LOADED)
                setState(SmartHomeState::DiscoveringFritzDevices);
            else if (!scheduleRetry())
                setState(SmartHomeState::Initialized);
            break;

        case SmartHomeState::DiscoveringFritzDevices:
            if (discoverFritzSmartPlug(_currentFritzDeviceIndex))
            {
                if (_smartThingsPtr == nullptr)
                {
                    if (_onectaPtr != nullptr)
                        setState(SmartHomeState::DiscoveringOnectaDevices);
                    else
                        setState(SmartHomeState::Ready);
                }
                else
                    setState(SmartHomeState::DiscoveringSmartThings);
            }
            break;

        case SmartHomeState::DiscoveringSmartThings:
            if (discoverSmartThings() || !scheduleRetry())
            {
                if (_onectaPtr == nullptr)
                    setState(SmartHomeState::Ready);
                else
                    setState(SmartHomeState::DiscoveringOnectaDevices);
            }
            break;

        case SmartHomeState::DiscoveringOnectaDevices:
            if (discoverOnectaDevices() || !scheduleRetry())
                setState(SmartHomeState::Ready);
            break;

        case SmartHomeState::Ready:
            if (devices.size() > 0)
            {
                _nextActionMillis = currentMillis + _pollInterval * 1000;
                updateDevice();
            }
            break;

        default:
            // Nothing to do
            break;        
    }
}


bool SmartHomeClass::discoverFritzSmartPlug(int index)
{
    TRACE("Discover FritzSmartPlug #%d...\n", index);

    _isAwaiting = true;
    FritzSmartPlug* fritzSmartPlugPtr = FritzSmartPlug::discover(index, _fritzboxPtr, _logger);
    _isAwaiting = false;
    if (fritzSmartPlugPtr != nullptr)
    {
        fritzSmartPlugPtr->powerThreshold = _powerThreshold;
        fritzSmartPlugPtr->powerOffDelay = _powerOffDelay; 
        addDevice(fritzSmartPlugPtr);
        ++_currentFritzDeviceIndex;
        return false;
    }

    if (_fritzboxPtr->errorCode() == TR064::TR064_CODE_ARRAYINDEXINVALID)
        return true; // Discoved all FritzSmartPlug devices

    _logger.logEvent(
        "FritzSmartPlug discovery error %d '%s'",
        _fritzboxPtr->errorCode(),
        _fritzboxPtr->errorDescription());

    return !scheduleRetry();
}


uint32_t getCapabilityFlags(JsonArray& jsonCapabilities)
{
    uint32_t result  = 0;

    for (JsonVariant jsonCapability : jsonCapabilities)
    {
        uint32_t capabilityFlag = 1;
        for (int i = 0; i < NUM_SMARTTHINGS_CAPABILITIES; i++)
        {
            String capabilityId = jsonCapability["id"];
            if (capabilityId == _smartThingsCapabilities[i])
            {
                result |= capabilityFlag;
                break;
            }
            capabilityFlag <<= 1;
        }
    }

    return result;
}


bool SmartHomeClass::discoverSmartThings()
{
    Tracer tracer("SmartHomeClass::discoverSmartThings");

    _isAwaiting = true;
    bool success = _smartThingsPtr->requestDevices();
    _isAwaiting = false;  
    if (!success) return false;

    JsonArray jsonDevices = _smartThingsPtr->jsonDoc["items"];
    TRACE("%d devices found\n", jsonDevices.size());

    for (JsonVariant jsonDevice : jsonDevices)
    {
        String deviceId = jsonDevice["deviceId"];
        String label = jsonDevice["label"];
        //TRACE("Device '%s'\n", label.c_str());

        JsonArray jsonComponents = jsonDevice["components"];
        for (JsonVariant jsonComponent : jsonComponents)
        {
            String componentId = jsonComponent["id"];
            //TRACE("\tComponent '%s'\n", componentId.c_str());
            if (componentId != "main") continue;

            JsonArray jsonCapabilities = jsonComponent["capabilities"];
            uint32_t capabilityFlags = getCapabilityFlags(jsonCapabilities);
            TRACE("Device '%s' Component 'main' Capabilities: %x\n", label.c_str(), capabilityFlags);

            if ((capabilityFlags & 7) == 7 || (capabilityFlags & 9) == 9)
            {
                SmartThingsDevice* smartThingsDevicePtr = new SmartThingsDevice(
                    deviceId,
                    label,
                    _smartThingsPtr,
                    _logger);
                if (capabilityFlags & 2) // powerMeter
                    smartThingsDevicePtr->powerThreshold = _powerThreshold;
                else
                    smartThingsDevicePtr->powerThreshold = 0;
                smartThingsDevicePtr->powerOffDelay = _powerOffDelay; 
                addDevice(smartThingsDevicePtr);
            }
        }
    }

    _smartThingsPtr->cleanup();
    return true;    
}


bool SmartHomeClass::discoverOnectaDevices()
{
    Tracer tracer("SmartHomeClass::discoverOnectaDevices");

   _isAwaiting = true;
    bool success = _onectaPtr->discoverDevices();
    _isAwaiting = false;  
    if (!success) return false;

    TRACE("%d devices found\n", _onectaPtr->deviceIds.size());

    for (String deviceId : _onectaPtr->deviceIds)
    {
        OnectaDevice* onectaDevicePtr = new OnectaDevice(deviceId, _onectaPtr, _logger);
        addDevice(onectaDevicePtr);
    }

    return true;
}

bool SmartHomeClass::updateDevice()
{
    if (_devicesMutex == nullptr)
    {
        _logger.logEvent("SmartHome: Cannot update devices before initialization");
        return false;
    }
    xSemaphoreTake(_devicesMutex, portMAX_DELAY);

    time_t currentTime = time(nullptr);

    TRACE("Updating device #%d...\n", _currentDeviceIndex);

    SmartDevice* smartDevicePtr = devices[_currentDeviceIndex];
    SmartDeviceState deviceStateBefore = smartDevicePtr->state;

    _isAwaiting = true;
    bool success = smartDevicePtr->update(currentTime);
    _isAwaiting = false;

    if (++_currentDeviceIndex >= devices.size())
        _currentDeviceIndex = 0;

    if (!success)
    {
        xSemaphoreGive(_devicesMutex);
        return false;
    }

    if (smartDevicePtr->energy < smartDevicePtr->energyOffset)
    {
        smartDevicePtr->energyOffset = smartDevicePtr->energy;
        smartDevicePtr->energyLogEntry.reset(currentTime, smartDevicePtr->energy);

        _energyOffsets[smartDevicePtr->uid] = smartDevicePtr->energyOffset;
        saveEnergyOffsets();
    }

    if (deviceStateBefore == SmartDeviceState::On && smartDevicePtr->state == SmartDeviceState::Off)
    {
        // Device switched off; update energy log
        if (smartDevicePtr->energyLogEntry.energyDelta >= 1.0F)
        {
            energyLog.add(&smartDevicePtr->energyLogEntry);
            logEntriesToSync = std::min(logEntriesToSync + 1, energyLog.size());
        }
    }
    xSemaphoreGive(_devicesMutex);
    return true;
}


void SmartDeviceEnergyLogEntry::writeCsv(Print& output)
{
    output.printf("%s;", formatTime("%F %H:%M", start));
    output.printf("%s;", devicePtr->name.c_str());
    output.printf("%0.1f;", float(getDuration()) / SECONDS_PER_HOUR);
    output.printf("%0.0f;", maxPower);
    output.printf("%0.0f", energyDelta);
    output.println();
}


void SmartDeviceEnergyLogEntry::writeRow(HtmlWriter& html)
{
        float avgPower = energyDelta * SECONDS_PER_HOUR / getDuration();

        html.writeRowStart();
        html.writeCell(devicePtr->name);
        html.writeCell(formatTime("%a %H:%M", start));
        html.writeCell(formatTimeSpan(getDuration()));
        html.writeCell(maxPower, F("%0.0f"));
        html.writeCell(avgPower, F("%0.0f"));
        html.writeCell(energyDelta, F("%0.0f"));
        html.writeRowEnd();
}


void SmartDeviceEnergyLogEntry::writeHeader(HtmlWriter& html)
{
    html.writeRowStart();
    html.writeHeaderCell("Device");
    html.writeHeaderCell("Start");
    html.writeHeaderCell("Duration");
    html.writeHeaderCell("P<sub>max</sub> (W)");
    html.writeHeaderCell("P<sub>avg</sub> (W)");
    html.writeHeaderCell("E (Wh)");
    html.writeRowEnd();
}


const char* SmartDevice::getStateLabel()
{
    return _smartDeviceStateLabels[(int)state];
}


const char* SmartDevice::getSwitchStateLabel()
{
    return _smartDeviceStateLabels[(int)switchState];
}


void SmartDevice::writeToggleSwitch(HtmlWriter& html, const char* stateLabel)
{
    html.writeCell(
        "<span class=\"toggle-switch toggle-switch-%s\" title=\"%s\" aria-label=\"%s\" role=\"img\"></span>",
        stateLabel,
        stateLabel,
        stateLabel);
}


bool SmartDevice::update(time_t currentTime)
{
    if (state == SmartDeviceState::Unknown)
        state = SmartDeviceState::Off;

    if (switchState == SmartDeviceState::Off)
    {
        // Switch is off, but we can delay switching the device off so there is some time to update the energy
        // before we commit it to the energy log.
        if ((powerThreshold > 0) || (currentTime > energyLogEntry.end + powerOffDelay))
        {
            if (state == SmartDeviceState::On)
                _logger.logEvent("Smart Device '%s' off", name.c_str());
            state = SmartDeviceState::Off;
        }
        else
            energyLogEntry.energyDelta = energy - energyLogEntry.energyStart;
    }
    else
    {
        // Switch is on, but that doesn't mean the device is on; check the power consumption.
        if (power >= powerThreshold)
        {
            if (state == SmartDeviceState::Off)
            {
                _logger.logEvent("Smart Device '%s' on", name.c_str());
                state = SmartDeviceState::On;
                energyLogEntry.reset(currentTime, energy);
            }
            energyLogEntry.update(currentTime, energy, power);
        }
        else if (currentTime > energyLogEntry.end + powerOffDelay)
        {
            if (state == SmartDeviceState::On)
                _logger.logEvent("Smart Device '%s' idle", name.c_str());
            state = SmartDeviceState::Off;
        }
    }

    return true;
}


void SmartDevice::writeRow(HtmlWriter& html, bool isCurrent)
{
    String label = isCurrent ? "&bull; " : ""; 
    label += name;

    html.writeRowStart();
    html.writeCell(label);
    writeToggleSwitch(html, getStateLabel());
    writeToggleSwitch(html, getSwitchStateLabel());
    html.writeCell(power, F("%0.2f"));
    html.writeCell(getNetEnergy() / 1000, F("%0.3f"));
    html.writeCell(info);
    html.writeCell(formatTime("%a %H:%M", energyLogEntry.start));
    html.writeCell(formatTimeSpan(energyLogEntry.getDuration()));
    html.writeCell(energyLogEntry.energyDelta, F("%0.0f"));
    html.writeRowEnd();
}


void SmartDevice::writeHeader(HtmlWriter& html)
{
    html.writeRowStart();
    html.writeHeaderCell("Name");
    html.writeHeaderCell("State");
    html.writeHeaderCell("Switch");
    html.writeHeaderCell("P (W)");
    html.writeHeaderCell("E (kWh)");
    html.writeHeaderCell("Info");
    html.writeHeaderCell("Last on");
    html.writeHeaderCell("Duration");
    html.writeHeaderCell("ΔE (Wh)");
    html.writeRowEnd();
}


FritzSmartPlug* FritzSmartPlug::discover(int index, TR064* fritzboxPtr, ILogger& logger)
{
    Tracer tracer("FritzSmartPlug::discover");

    String params[][2] = {{"NewIndex", String(index)}};
    String fields[][2] = {{"NewAIN", ""}, {"NewDeviceName", ""}};

    if (fritzboxPtr->action("X_AVM-DE_Homeauto:1", "GetGenericDeviceInfos", params, 1, fields, 2))
        return new FritzSmartPlug(fields[0][1], fields[1][1], fritzboxPtr, logger);
    else
        return nullptr;
}


bool FritzSmartPlug::update(time_t currentTime)
{
    Tracer tracer("FritzSmartPlug::update", id.c_str());

    String params[][2] = {{"NewAIN", id}};
    String fields[][2] = 
    {
        {"NewPresent", ""},
        {"NewSwitchIsValid", ""},
        {"NewSwitchState", ""},
        {"NewMultimeterIsValid", ""},
        {"NewMultimeterPower", ""},
        {"NewMultimeterEnergy", ""},
        {"NewTemperatureCelsius", ""}
    };

    if (!_fritzboxPtr->action("X_AVM-DE_Homeauto:1", "GetSpecificDeviceInfos", params, 1, fields, 7))
    {
        int errorCode = _fritzboxPtr->errorCode(); 
        if (errorCode != _lastErrorCode)
            _logger.logEvent("FritzSmartPlug: %s", _fritzboxPtr->errorDescription());
        _lastErrorCode = errorCode; 
        return false;
    }
    _lastErrorCode = 0;

    if (fields[0][1] != "CONNECTED")
    {
        state = SmartDeviceState::Unknown;
        return false;
    }

    if (fields[1][1] != "VALID")
    {
        _logger.logEvent("FritzSmartPlug: SwitchIsValid='%s'", fields[1][1].c_str());
        return false;
    }

    if (fields[3][1] != "VALID")
    {
        _logger.logEvent("FritzSmartPlug: MultimeterIsValid='%s'", fields[3][1].c_str());
        return false;
    }

    if (fields[2][1] == "OFF")
        switchState = SmartDeviceState::Off;
    else if (fields[2][1] == "ON")
        switchState = SmartDeviceState::On;
    else
    {
        _logger.logEvent("FritzSmartPlug: SwitchState='%s'", fields[2][1].c_str());
        return false;
    }

    power = fields[4][1].toFloat() / 100;
    energy = fields[5][1].toFloat();
    float temperature = fields[6][1].toFloat() / 10;
    info = String(temperature, 1);
    info += " °C";

    return SmartDevice::update(currentTime);
}


bool SmartThingsDevice::update(time_t currentTime)
{
    Tracer tracer("SmartThingsDevice::update", id.c_str());

    if (!_smartThingsPtr->requestDeviceStatus(id))
        return false;

    String switchValue = _smartThingsPtr->jsonDoc["switch"]["switch"]["value"];
    TRACE("switch: '%s'\n", switchValue.c_str());
    switchState = (switchValue == "on") ? SmartDeviceState::On : SmartDeviceState::Off;

    JsonVariant jsonPowerConsumption = _smartThingsPtr->jsonDoc["powerConsumptionReport"]["powerConsumption"];

    JsonVariant jsonPowerMeter = _smartThingsPtr->jsonDoc["powerMeter"];
    if (!jsonPowerMeter.isNull())
        power = jsonPowerMeter["power"]["value"];
    else if (!jsonPowerConsumption.isNull())
        power = jsonPowerConsumption["value"]["power"];
    else
        _logger.logEvent("SmartThingsDevice: No power found");
    
    JsonVariant jsonEnergyMeter = _smartThingsPtr->jsonDoc["energyMeter"];
    if (!jsonEnergyMeter.isNull())
    {
        energy = jsonEnergyMeter["energy"]["value"];
        if (jsonEnergyMeter["energy"]["unit"].as<String>() == "kWh")
            energy *= 1000;
    }
    else if (!jsonPowerConsumption.isNull())
    {
        float energyValue = jsonPowerConsumption["value"]["energy"];
        if (energyValue > 0)
            energy = energyValue;
        else
        {
            String timestamp = jsonPowerConsumption["timestamp"];
            TRACE("Timestamp: '%s'\n", timestamp.c_str());
            if (timestamp != _powerConsumptionTimestamp)
            {
                _powerConsumptionTimestamp = timestamp;
                float deltaEnergy = jsonPowerConsumption["value"]["deltaEnergy"];
                TRACE("deltaEnergy: %0.2f\n", deltaEnergy);
                energy += deltaEnergy; 
            }
        } 
    }
    else
        _logger.logEvent("SmartThingsDevice: No energy found");
    
    JsonVariant jsonWashingCourse = _smartThingsPtr->jsonDoc["samsungce.dishwasherWashingCourse"]["washingCourse"];
    if (!jsonWashingCourse.isNull())
        info = jsonWashingCourse["value"].as<String>();

    JsonVariant jsonRemainingTime = _smartThingsPtr->jsonDoc["samsungce.dishwasherOperation"]["remainingTimeStr"];
    if (!jsonRemainingTime.isNull())
    {
        info += " ";
        info += jsonRemainingTime["value"].as<String>();
    }

    JsonVariant jsonOperatingState = _smartThingsPtr->jsonDoc["samsungce.dishwasherOperation"]["operatingState"];
    if (!jsonOperatingState.isNull())
    {
        info += " ";
        info += jsonOperatingState["value"].as<String>();
    }

    _smartThingsPtr->cleanup();

    return SmartDevice::update(currentTime);
}


bool OnectaDevice::update(time_t currentTime)
{
    Tracer tracer("OnectaDevice::update", id.c_str());

    if (!_onectaPtr->requestDeviceStatus(id, currentTime))
        return false;

    JsonArray mgmtPoints = _onectaPtr->jsonDoc["managementPoints"].as<JsonArray>();
    JsonVariant climateControl;
    for (const JsonVariant mgmtPoint : mgmtPoints)
    {
        String type = mgmtPoint["managementPointType"].as<String>();
        if (type == "climateControl")
        {
            climateControl = mgmtPoint;
            break;
        }
    }

    if (!climateControl.isNull())
    {
        name = climateControl["name"]["value"].as<String>();

        String onOffMode = climateControl["onOffMode"]["value"].as<String>();
        TRACE("onOffMode: '%s'\n", onOffMode.c_str());
        switchState = (onOffMode == "on") ? SmartDeviceState::On : SmartDeviceState::Off;

        String operationMode = climateControl["operationMode"]["value"].as<String>(); 
        info = operationMode;

        //_deviceFilterDoc["managementPoints"][0]["temperatureControl"]["value"]["operationModes"]["heating"]["setpoints"]["roomTemperature"]["value"] = true;
        JsonVariant temperatureControl = climateControl["temperatureControl"]["value"]["operationModes"][operationMode];
        if (!temperatureControl.isNull())
        {
            float tSet = temperatureControl["setpoints"]["roomTemperature"]["value"].as<float>();
            info += " ";
            info += String(tSet, 1);
        }

        JsonVariant sensoryData = climateControl["sensoryData"]["value"];
        if (!sensoryData.isNull())
        {
            float tRoom = sensoryData["roomTemperature"]["value"].as<float>();
            float tOutdoor = sensoryData["outdoorTemperature"]["value"].as<float>();
            info += " / ";
            info += String(tRoom, 1) + " / ";
            info += String(tOutdoor, 1) + " °C";
        }

        JsonVariant consumptionData = climateControl["consumptionData"]["value"]["electrical"];
        if (!consumptionData.isNull())
        {
            energy = 0;
            JsonArray heatingPerMonth = consumptionData["heating"]["m"].as<JsonArray>();
            for (JsonVariant monthKWh : heatingPerMonth)
                energy += monthKWh.as<float>();
            JsonArray coolingPerMonth = consumptionData["cooling"]["m"].as<JsonArray>();
            for (JsonVariant monthKWh : coolingPerMonth)
                energy += monthKWh.as<float>();
            energy *= 1000;
        }
    }

    _onectaPtr->cleanup();

    return SmartDevice::update(currentTime);
}


bool HomeWizardSmartPlug::begin()
{
    return _client.begin(id.c_str());
}


bool HomeWizardSmartPlug::update(time_t currentTime)
{
    Tracer tracer("HomeWizardSmartPlug::update", id.c_str());

    int httpResult = _client.awaitMeasurements();
    if (httpResult != HTTP_OK)
    {
        _logger.logEvent("HomeWizardSmartPlug '%s': %s", name.c_str(), _client.getLastError().c_str());
        return false;
    }

    info = String(_client.getResponseTimeMs()) + " ms";
    httpResult = _client.awaitState();
    if (httpResult != HTTP_OK)
    {
        _logger.logEvent("HomeWizardSmartPlug '%s': %s", name.c_str(), _client.getLastError().c_str());
        return false;
    }

    power = _client.activePowerW;
    energy = _client.totalPowerImportKwh * 1000;
    switchState = _client.powerOn ? SmartDeviceState::On : SmartDeviceState::Off;

    return SmartDevice::update(currentTime);
}
