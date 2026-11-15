#include <tr064.h>
#include <freertos/semphr.h>
#include <vector>
#include <map>
#include <Log.h>
#include <Logger.h>
#include <HtmlWriter.h>
#include <HomeWizardDiscovery.h>
#include <HomeWizardEnergySocket.h>
#include <SerialUtils.h>
#include "SmartThings.h"
#include "OnectaClient.h"

constexpr uint32_t SH_RETRY_DELAY_MS = 5 * 1000;
constexpr uint32_t SH_RETRY_TIMEOUT_MS = 60 * 1000;

enum struct SmartDeviceState
{
    Unknown = 0,
    Off = 1,
    On = 2
};

class SmartDevice;

struct SmartDeviceEnergyLogEntry
{
    SmartDevice* devicePtr;
    time_t start = 0;
    time_t end = 0;
    float energyStart = 0; // Wh
    float energyDelta = 0; // Wh
    float maxPower = 0; // W

    uint32_t getDuration() { return end - start; }

    void reset(time_t time, float energy)
    {
        start = time;
        end = time;
        energyStart = energy;
        energyDelta = 0;
        maxPower = 0;
    }

    void update(time_t time, float energy, float power)
    {
        end = time;
        energyDelta = energy - energyStart;
        maxPower = std::max(maxPower, power);
    }

    void writeCsv(Print& output);
    void writeRow(HtmlWriter& html);
    static void writeHeader(HtmlWriter& html);
};

class SmartDevice
{
    public:
        String id;
        String uid;
        String name;
        String info;
        SmartDeviceState state = SmartDeviceState::Unknown;
        SmartDeviceState switchState = SmartDeviceState::Unknown;
        float power = 0; // W
        float energy = 0; // Wh
        float energyOffset = 0; // Wh
        float powerThreshold = 0;
        uint32_t powerOffDelay = 0;
        SmartDeviceEnergyLogEntry energyLogEntry; 

        virtual ~SmartDevice() = default;
        const char* getStateLabel();
        const char* getSwitchStateLabel();
        float getNetEnergy() const { return energy - energyOffset; }
        virtual bool update(time_t currentTime);

        void writeRow(HtmlWriter& html, bool isCurrent);
        static void writeHeader(HtmlWriter& html);

    private:
        static void writeToggleSwitch(HtmlWriter& html, const char* stateLabel);

    protected:
        ILogger& _logger;

        SmartDevice(const String& id, const String& uid, const String& name, ILogger& logger)
            : _logger(logger)
        {
            this->id = id;
            this->uid = uid;
            this->name = name;
            energyLogEntry.devicePtr = this;
        }
};

class FritzSmartPlug : public SmartDevice
{
    public:
        FritzSmartPlug(const String& id, const String& name, TR064* fritzboxPtr, ILogger& logger)
            : SmartDevice(id, String("FB:") + id, name, logger)
        {
            _fritzboxPtr = fritzboxPtr;
        }

        static FritzSmartPlug* discover(int index, TR064* fritzboxPtr, ILogger& logger);

        bool update(time_t currentTime) override;

    private:
        TR064* _fritzboxPtr;
        int _lastErrorCode = 0;
};

class SmartThingsDevice : public SmartDevice
{
    public:
        SmartThingsDevice(
            const String& id,
            const String& name,
            SmartThingsClient* smartThingsPtr,
            ILogger& logger)
            : SmartDevice(id, String("ST:") + id, name, logger)
        {
            _smartThingsPtr = smartThingsPtr;
        }

        bool update(time_t currentTime) override;

    private:
        SmartThingsClient* _smartThingsPtr;
        String _powerConsumptionTimestamp;
};

class OnectaDevice : public SmartDevice
{
    public:
        OnectaDevice(const String& id, OnectaClient* onectaClientPtr, ILogger& logger)
            : SmartDevice(id, String("ON:") + id, "Unknown", logger)
        {
            _onectaPtr = onectaClientPtr;
        }

        bool update(time_t currentTime) override;
        
    private:
        OnectaClient* _onectaPtr;
};

class HomeWizardSmartPlug : public SmartDevice
{
    public:
        HomeWizardSmartPlug(const HomeWizardDevice& device, ILogger& logger)
            : SmartDevice(
                device.host,
                String("HW:") + formatSerial(device.serial),
                device.name,
                logger)
        {
        }

        bool begin();
        bool update(time_t currentTime) override;

    private:
        HomeWizardEnergySocketClient _client;
};

enum struct SmartHomeState
{
    Uninitialized = 0,
    Initialized,
    ConnectingFritzbox,
    DiscoveringFritzDevices,
    DiscoveringSmartThings,
    DiscoveringOnectaDevices,
    Ready
};

class SmartHomeClass
{
    public:
        std::vector<SmartDevice*> devices;
        StaticLog<SmartDeviceEnergyLogEntry> energyLog;
        Action resetEnergyAction = Action { .name = "resetEnergy", .label = "Reset energy" };
        Action sortDevicesByEnergyAction = Action { .name = "sortDevicesByEnergy", .label = "Sort by energy" };
        int logEntriesToSync = 0;

        SmartHomeClass(ILogger& logger, uint16_t energyLogSize)
            : energyLog(energyLogSize), _logger(logger), _devicesMutex(xSemaphoreCreateMutex())
        {}

        SmartHomeState getState() { return _state; }
        bool isAwaiting() { return _isAwaiting; }

        const char* getStateLabel();

        std::function<bool(void)> isHostReady;

        bool begin(float powerThreshold, uint32_t powerOffDelay, uint32_t pollInterval);
        bool useFritzbox(const char* host, const char* user, const char* password);
        bool useSmartThings(const char* pat);
        bool useOnecta(const char* clientId, const char* clientSecret, char* refreshToken, std::function<void(void)> onTokenRefresh);
        bool useHomeWizard(const std::vector<HomeWizardDevice>& devices);
        bool resetEnergy();
        bool sortDevicesByEnergy();
        void writeHtml(HtmlWriter& html);
        void writeEnergyLogCsv(Print& output, bool onlyEntriesToSync = true);

    private:
        ILogger& _logger;
        TaskHandle_t _taskHandle = nullptr;
        SemaphoreHandle_t _devicesMutex = nullptr;
        volatile SmartHomeState _state = SmartHomeState::Uninitialized;
        TR064* _fritzboxPtr = nullptr;
        SmartThingsClient* _smartThingsPtr = nullptr;
        OnectaClient* _onectaPtr = nullptr;
        bool _isAwaiting = false;
        float _powerThreshold;
        uint32_t _powerOffDelay;
        uint32_t _pollInterval;
        uint32_t _stateChangeMillis;
        uint32_t _nextActionMillis;
        std::map<String, float> _energyOffsets;
        int _currentDeviceIndex;
        int _currentFritzDeviceIndex;

        bool loadEnergyOffsets();
        bool saveEnergyOffsets();
        void removeEnergyOffsets();
        float getEnergyOffset(const String& uid) const;
        void setState(SmartHomeState newState);
        void addDevice(SmartDevice* devicePtr);
        bool scheduleRetry();
        bool discoverFritzSmartPlug(int index);
        bool discoverSmartThings();
        bool discoverOnectaDevices();
        bool updateDevice();
        void runStateMachine();
        static void run(void* taskParam);
};
