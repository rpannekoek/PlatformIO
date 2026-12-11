#include <Arduino.h>
#include <algorithm>
#include <cstring>
#include <Tracer.h>
#include "Zehnder.h"

bool ZehnderDevice::begin(ZehnderDeviceType type, uint8_t id)
{
    Tracer tracer("ZehnderDevice::begin", "%u, %u", type, id);

    _type = type;
    _id = id;

    if (!_nRF905.begin())
    {
        _lastError = "Unable to initialize nRF905";
        return false;
    }

    _nRF905.setFrequencyMHz(868.4);
    _nRF905.setRxReducedPower(false);
    _nRF905.setTxPower(10);
    _nRF905.setAutoRetransmit(true);
    _nRF905.setRxAddressWidth(4);
    _nRF905.setTxAddressWidth(4);
    _nRF905.setRxPayloadWidth(sizeof(ZehnderFrame));
    _nRF905.setTxPayloadWidth(sizeof(ZehnderFrame));
    _nRF905.setCrcEnabled(true);
    _nRF905.setCrcBitSize(16);
    _nRF905.writeConfigRegisters();
    
    uint32_t rxAddress = _nRF905.getRxAddress();
    _networkId = (rxAddress == NRF905_DEFAULT_RX_ADDRESS) ? 0 : rxAddress;
    TRACE("Network ID: %08X\n", _networkId);

    return true;
}


bool ZehnderDevice::setNetwork(uint32_t networkId, uint8_t fanId)
{
    Tracer tracer("ZehnderDevice::setNetwork", "%08X, %u", networkId, fanId);

    _networkId = networkId;
    _fanId = fanId;

    _nRF905.writeTxAddress(networkId);
    _nRF905.setRxAddress(networkId);
    _nRF905.writeConfigRegisters();

    return true;
}


bool ZehnderDevice::discoverNetwork()
{
    Tracer tracer("ZehnderDevice::discoverNetwork");

    // TODO: Strange, but this is what nRF905-API does:
	//uint8_t payload[FAN_FRAMESIZE] = {0x04, 0x00, device_type, device_id, FAN_TTL, FAN_NETWORK_JOIN_ACK, 0x04, 0xa5, 0x5a, 0x5a, 0xa5, 0x00, 0x00, 0x00, 0x00, 0x00};
    ZehnderFrame frame
    {
        .rxType = ZehnderDeviceType::Discovery, // ??
        .rxId = 0, // broadcast
        .txType = _type,
        .txId = _id,
        .frameType = ZehnderFrameType::NetworkJoinStart,
        .paramCount = 0,
        .params = {}
    };
    frame.setNetworkId(ZEHNDER_DISCOVERY_ADDRESS);

    setNetwork(ZEHNDER_DISCOVERY_ADDRESS, 0);

    _nRF905.transmit(ZEHNDER_TRANSMIT_MS);

    if (!receiveFrame(frame, ZehnderFrameType::NetworkJoinOpen))
    {
        _lastError = "No discovery frame received";
        return false;
    }

    setNetwork(frame.getNetworkId(), frame.txId);
    return true;
}


bool ZehnderDevice::registerDevice()
{
    Tracer tracer("ZehnderDevice::registerDevice");
    
    if (!_networkId)
    {
        _lastError = "Network not set";
        return false;
    }

    ZehnderFrame frame 
    {
        .rxType = ZehnderDeviceType::Fan,
        .rxId = _fanId,
        .txType = _type,
        .txId = _id,
        .frameType = ZehnderFrameType::NetworkJoinRequest,
        .paramCount = 0,
        .params = {}
    };
    frame.setNetworkId(_networkId);

    _nRF905.writeTxPayload(&frame, sizeof(frame));
    _nRF905.transmit(ZEHNDER_TRANSMIT_MS);

    ZehnderFrame ackFrame;
    if (!receiveFrame(ackFrame, ZehnderFrameType::NetworkJoinAck))
    {
        _lastError = "No join acknowledge received";
        return false;
    };

    frame.frameType = ZehnderFrameType::NetworkJoinAck;
    frame.paramCount = 0;

    _nRF905.transmit(ZEHNDER_TRANSMIT_MS);

    TRACE("Device registered.\n");
    return true;
}


bool ZehnderDevice::getFanSettings()
{
    Tracer tracer("ZehnderDevice::getFanSettings");

    ZehnderFrame frame 
    {
        .rxType = ZehnderDeviceType::Fan,
        .rxId = _fanId,
        .txType = _type,
        .txId = _id,
        .frameType = ZehnderFrameType::QueryDevice,
        .paramCount = 0,
        .params = {}
    };

    _nRF905.writeTxPayload(&frame, sizeof(frame));
    _nRF905.transmit(ZEHNDER_TRANSMIT_MS);

    if (!receiveFrame(frame, ZehnderFrameType::CurrentFanSettings))
    {
        _lastError = "No fan response";
        return false;
    }

    memcpy(&fanSettings, &(frame.settings), sizeof(fanSettings));
    return true;
}


bool ZehnderDevice::setFanSpeed(uint8_t percentage)
{
    Tracer tracer("ZehnderDevice::setFanSpeed", "%u%%", percentage);

    ZehnderFrame frame 
    {
        .rxType = ZehnderDeviceType::Fan,
        .rxId = _fanId,
        .txType = _type,
        .txId = _id,
        .frameType = ZehnderFrameType::SetFanSpeedPercentage,
        .paramCount = 1,
        .params = { percentage }
    };

    _nRF905.writeTxPayload(&frame, sizeof(frame));
    _nRF905.transmit(ZEHNDER_TRANSMIT_MS);

    if (!receiveFrame(frame, ZehnderFrameType::CurrentFanSettings))
    {
        _lastError = "No fan response";
        return false;
    }

    memcpy(&fanSettings, &(frame.settings), sizeof(fanSettings));
    TRACE("Speed changed to %u%%\n", fanSettings.percentage);
    return true;
}


bool ZehnderDevice::setFanSpeed(FanSpeedPreset preset)
{
    uint8_t presetValue = static_cast<uint8_t>(preset); 
    Tracer tracer("ZehnderDevice::setFanSpeed", "preset:%u", presetValue);

    ZehnderFrame frame 
    {
        .rxType = ZehnderDeviceType::Fan,
        .rxId = _fanId,
        .txType = _type,
        .txId = _id,
        .frameType = ZehnderFrameType::SetFanSpeedPreset,
        .paramCount = 1,
        .params = { presetValue }
    };

    _nRF905.writeTxPayload(&frame, sizeof(frame));
    _nRF905.transmit(ZEHNDER_TRANSMIT_MS);

    if (!receiveFrame(frame, ZehnderFrameType::CurrentFanSettings))
    {
        _lastError = "No fan response";
        return false;
    }

    memcpy(&fanSettings, &(frame.settings), sizeof(fanSettings));
    TRACE("Speed changed to preset %u\n", static_cast<uint8_t>(fanSettings.speedPreset));
    return true;
}


bool ZehnderDevice::setFanSpeed(FanSpeedPreset preset, uint8_t timer)
{
    uint8_t presetValue = static_cast<uint8_t>(preset);
    Tracer tracer("ZehnderDevice::setFanSpeed", "preset:%u, timer:%u", presetValue, timer);

    ZehnderFrame frame
    {
        .rxType = ZehnderDeviceType::Fan,
        .rxId = _fanId,
        .txType = _type,
        .txId = _id,
        .frameType = ZehnderFrameType::SetTimer,
        .paramCount = sizeof(FanSetTimer),
        .setTimer = { preset, timer }
    };

    _nRF905.writeTxPayload(&frame, sizeof(frame));
    _nRF905.transmit(ZEHNDER_TRANSMIT_MS);

    if (!receiveFrame(frame, ZehnderFrameType::CurrentFanSettings))
    {
        _lastError = "No fan response";
        return false;
    }

    memcpy(&fanSettings, &(frame.settings), sizeof(fanSettings));
    TRACE("Speed changed to preset %u with timer %u\n", static_cast<uint8_t>(fanSettings.speedPreset), fanSettings.timer);
    return true;
}


bool ZehnderDevice::receiveFrame(ZehnderFrame& frame, ZehnderFrameType expectedType, uint32_t timeoutMs)
{
    Tracer tracer("ZehnderDevice::receiveFrame", "%u, %u", expectedType, timeoutMs);

    bool packetReceived = false;
    _nRF905.onPacketReceived([&](const nRF905Packet& packet)
    {
        packetReceived = true;
        std::memcpy(&frame, packet.data(), sizeof(frame));
    });

    _nRF905.receivedPackets.clear();
    _nRF905.setModeReceive();

    bool expectedFrameReceived = false;
    uint32_t startMillis = millis();
    do
    {
        _nRF905.loop();

        if (!packetReceived)
        {
            delay(1);
            continue;
        }

        packetReceived = false;
        if (frame.frameType == expectedType)
        {
            expectedFrameReceived = true;
            break;
        }
    }
    while ((millis() - startMillis) < timeoutMs);

    _nRF905.setModeIdle();
    _nRF905.onPacketReceived(nullptr);

    Print* traceOutputPtr = Tracer::getTraceOutput();
    if (traceOutputPtr)
    {
        traceOutputPtr->printf("Received %u packets at address %08X\n", _nRF905.receivedPackets.size(), _nRF905.getRxAddress());
        for (const nRF905Packet& packet : _nRF905.receivedPackets)
            packet.writeHexDump(*traceOutputPtr);
    }

    if (!expectedFrameReceived) return false;

    TRACE(
        "rxType=%u, rxId=%u, txType=%u, txId=%u, ttl=%u, frameType=%u, paramCount=%u\n",
        frame.rxType,
        frame.rxId,
        frame.txType,
        frame.txId,
        frame.ttl,
        frame.frameType,
        frame.paramCount);
    if (frame.paramCount > 0)
    {
        Tracer::hexDump(frame.params, std::min(frame.paramCount, (uint8_t)sizeof(frame.params)));
    }

    return true;
}
