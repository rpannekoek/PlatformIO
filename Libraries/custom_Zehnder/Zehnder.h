#pragma once

#include <cstdint>
#include <LED.h>
#include <TimeUtils.h>
#include <nrf905.h>

const uint32_t ZEHNDER_DISCOVERY_ADDRESS = 0xA55A5AA5;
const uint32_t ZEHNDER_TRANSMIT_MS = 15; // Approx. 4 packets of 22 bytes
const uint8_t ZEHNDER_TTL = 250;

enum struct ZehnderFrameType : uint8_t
{
    SetFanSpeedPercentage = 0x01,
	SetFanSpeedPreset = 0x02,
	SetTimer = 0x03,
	NetworkJoinRequest = 0x04,
	SetFanSpeedPresetReply = 0x05,
	NetworkJoinOpen = 0x06,
	CurrentFanSettings = 0x07, // Sent by fan in reply to 0x01, 0x02, 0x10
	NetworkJoinAck = 0x0B,
    NetworkJoinStart = 0x0C, // "RFZ available for linking"
	QueryNetwork = 0x0D,
	QueryDevice = 0x10,
	SetFanSpeedPercentageReply = 0x1D
};

enum struct ZehnderDeviceType : uint8_t
{
    Broadcast = 0x00,
	Fan = 0x01,
	RemoteControl = 0x03,
    Discovery = 0x04, // ??
    TimerRemote = 0x16,
	Co2Sensor = 0x18
};

enum struct FanSpeedPreset : uint8_t
{
    Auto = 0,
    Low = 1,
    Medium = 2,
    High = 3,
    Max = 4
};

struct __attribute__((packed)) FanSettings
{
    FanSpeedPreset speedPreset;
    uint8_t percentage;
    uint8_t timer;

    const char* getSpeedPresetName() const
    {
        switch (speedPreset)
        {
            case FanSpeedPreset::Auto: return "Auto";
            case FanSpeedPreset::Low: return "Low";
            case FanSpeedPreset::Medium: return "Medium";
            case FanSpeedPreset::High: return "High";
            case FanSpeedPreset::Max: return "Max";
            default: return "Unknown";
        }
    }

    const char* formatTimer() const
    {
        return formatTimeSpan(
            static_cast<uint32_t>(timer) * SECONDS_PER_MINUTE,
            true,
            false);
    }

    float getPowerEstimate() const
    {
        return 1.44 + 77.1 * pow((float)percentage / 100.0, 2.57);
    }
};

struct __attribute__((packed)) FanSetTimer
{
    FanSpeedPreset speedPreset;
    uint8_t timer;
};

struct __attribute__((packed)) ZehnderFrame 
{
	ZehnderDeviceType rxType;
	uint8_t rxId;
	ZehnderDeviceType txType;
	uint8_t	txId;
	uint8_t ttl = ZEHNDER_TTL;
	ZehnderFrameType frameType;
	uint8_t paramCount;
    union __attribute__((packed))
    {
        uint8_t params[9];
        FanSettings settings;
        FanSpeedPreset speedPreset;
        FanSetTimer setTimer;
    };

    uint32_t getNetworkId() { return params[0] | params[1] << 8 | params[2] << 16 | params[3] << 24; }

    void setNetworkId(uint32_t networkId)
    {
        paramCount = 4;
        params[0] = networkId & 0xFF;
        params[1] = (networkId >> 8) & 0xFF;
        params[2] = (networkId >> 16) & 0xFF;
        params[3] = (networkId >> 24) & 0xFF;
    }
};

class ZehnderDevice
{
    public:
        FanSettings fanSettings = {};

        ZehnderDevice(nRF905& nRF905)
            : _nRF905(nRF905)
        {}

        uint32_t getNetworkId() { return _networkId; }
        uint8_t getFanId() { return _fanId; }
        String getLastError() { return _lastError; }

        bool begin(ZehnderDeviceType type, uint8_t id);
        bool setNetwork(uint32_t networkId, uint8_t fanId = 0);
        bool discoverNetwork();
        bool registerDevice();
        bool getFanSettings();
        bool setFanSpeed(uint8_t percentage);
        bool setFanSpeed(FanSpeedPreset preset);
        bool setFanSpeed(FanSpeedPreset preset, uint8_t timer);

    private:
        nRF905& _nRF905;
        ZehnderDeviceType _type;
        uint8_t _id;
        uint8_t _fanId = 0;
        uint32_t _networkId = 0;
        String _lastError;

        bool receiveFrame(ZehnderFrame& frame, ZehnderFrameType expectedType, uint32_t timeoutMs = 1000);
};
