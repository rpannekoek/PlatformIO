#include <Arduino.h>
#include <Tracer.h>
#include "nRF905.h"

nRF905* nRF905::_instancePtr = nullptr;
int8_t nRF905::_txPower[] = { -10, -2, 6, 10 };
float nRF905::_clkOutFreqMHz[] = { 4.0, 2.0, 1.0, 0.5 };


void nRF905Packet::writeHexDump(Print& output) const
{
    for (uint8_t byte : *this)
        output.printf("%02X ", byte);
    output.println();
}


nRF905::nRF905(
	LED& led,
	SPIClass& spi,
	uint8_t csPin,
	uint8_t cePin,
	uint8_t pwrPin,
	uint8_t txenPin,
	uint8_t drPin,
	uint8_t cdPin)
	: _led(led), _spi(spi)
{
	_csPin = csPin;
	_cePin = cePin;
	_pwrPin = pwrPin;
	_txenPin = txenPin;
	_drPin = drPin;
	_cdPin = cdPin;

	_instancePtr = this;
}


bool nRF905::begin()
{
	Tracer tracer("nRF905::begin");

	TRACE(
		"CS: %u, CE: %u, PWR: %u, TXEN:%u, DR: %u, CD: %u\n",
		_csPin, _cePin, _pwrPin, _txenPin, _drPin, _cdPin);

	pinMode(_csPin, OUTPUT);
	digitalWrite(_csPin, HIGH);
	pinMode(_cePin, OUTPUT);
	pinMode(_pwrPin, OUTPUT);
	pinMode(_txenPin, OUTPUT);
	pinMode(_drPin, INPUT);
	if (_cdPin != 0) pinMode(_cdPin, INPUT);

	setModeIdle();

	if (!testSPI())
	{
		TRACE("SPI test failed. nRF905 not properly connected?\n");
		return false;
	}

	readConfigRegisters();
	setXtalFrequencyMHz(NRF905_XTAL_FREQ_MHZ);
	setClkOutEnabled(false);
	// Note: we don't write back the config registers here; assuming it will be done later anyway.

	if (_cdPin != 0)
		attachInterrupt(digitalPinToInterrupt(_cdPin), carrierDetectISR, HIGH);
	attachInterrupt(digitalPinToInterrupt(_drPin), dataReadyISR, RISING);

	return true;
}


bool nRF905::testSPI()
{
	Tracer tracer("nRF905::testSPI");

	// Backup current contents of transmit address register
	uint32_t originalTxAddress = readTxAddress();
	TRACE("Status: 0x%02X. Original TX Address: 0x%08X\n", getStatus(), originalTxAddress);

	writeTxAddress(0x55555555);
	if (readTxAddress() != 0x55555555)
		return false;

	writeTxAddress(0xAAAAAAAA);
	if (readTxAddress() != 0xAAAAAAAA)
		return false;

	writeTxAddress(originalTxAddress);
	return true;
}


bool nRF905::setFrequencyMHz(float freqMHz)
{
	if ((freqMHz < 422.4) || (freqMHz > 947.0) || ((freqMHz > 473.5) && (freqMHz < 844.8)))
	{
		TRACE("Invalid frequency: %0.2f MHz\n", freqMHz);
		return false;
	}

	if (freqMHz > 473.5)
	{
		_config.params.HFREQ_PLL = 1;
		_config.params.CH_NO = (int)roundf((freqMHz - 844.8) / 0.2);
	}
	else
	{
		_config.params.HFREQ_PLL = 0;
		_config.params.CH_NO = (int)roundf((freqMHz - 422.4) / 0.1);
	}

	return true;
}


bool nRF905::setTxPower(int8_t power)
{
	for (uint8_t i = 0; i < sizeof(_txPower); i++)
	{
		if (_txPower[i] == power)
		{
			_config.params.PA_PWR = i;
			return true;
		}
	}

	TRACE("Invalid power: %d\n", power);
	return false;
}


bool nRF905::setRxAddressWidth(uint8_t width)
{
	switch (width)
	{
		case 1:
		case 4:
			_config.params.RX_AFW = width;
			return true;

		default:
			TRACE("Invalid address width: %u\n", width);
			return false;
	}
}


bool nRF905::setTxAddressWidth(uint8_t width)
{
	switch (width)
	{
		case 1:
		case 4:
			_config.params.TX_AFW = width;
			return true;

		default:
			TRACE("Invalid address width: %u\n", width);
			return false;
	}
}


bool nRF905::setRxPayloadWidth(uint8_t width)
{
	if ((width < 1) ||(width > 32))
	{
		TRACE("Invalid payload width: %u\n", width);
		return false;
	}

	_config.params.RX_PW = width;
	return true;
}


bool nRF905::setTxPayloadWidth(uint8_t width)
{
	if ((width < 1) ||(width > 32))
	{
		TRACE("Invalid payload width: %u\n", width);
		return false;
	}

	_config.params.TX_PW = width;
	return true;
}


uint32_t nRF905::getRxAddress() 
{
	 return _config.params.RX_ADDRESS[0]
	 	| _config.params.RX_ADDRESS[1] << 8
		| _config.params.RX_ADDRESS[2] << 16
		| _config.params.RX_ADDRESS[3] << 24;
}


void nRF905::setRxAddress(uint32_t address) 
{
	 _config.params.RX_ADDRESS[0] = address & 0xFF;
	 _config.params.RX_ADDRESS[1] = (address >> 8) & 0xFF;
	 _config.params.RX_ADDRESS[2] = (address >> 16) & 0xFF;
	 _config.params.RX_ADDRESS[3] = (address >> 24) & 0xFF;
}


bool nRF905::setCrcBitSize(uint8_t bits)
{
	switch (bits)
	{
		case  8 :
			_config.params.CRC_MODE = 0;
			return true;

		case 16 :
			_config.params.CRC_MODE = 1;
			return true;

		default :
			TRACE("Invalid bit size: %u\n", bits);
			return false;
	}
}


bool nRF905::setXtalFrequencyMHz(uint8_t freqMHz)
{
	switch (freqMHz)
	{
		case 4:
		case 8:
		case 12:
		case 16:
		case 20:
			_config.params.XOF = (freqMHz / 4) - 1;
			return true;

		default:
			TRACE("Invalid Xtal frequency: %u MHz\n", freqMHz);
			return false;
	}
}


bool nRF905::setClkOutFrequencyMHz(float freqMHz)
{
	for (uint8_t i = 0; i < 4; i++)
	{
		if (_clkOutFreqMHz[i] == freqMHz)
		{
			_config.params.UP_CLK_FREQ = i;
			return true;
		}
	}

	TRACE("Invalid CLK OUT frequency: %0.1f MHz\n", freqMHz);
	return false;
}


void nRF905::setMode(nRF905Mode mode)
{
	switch (mode)
	{
		case nRF905Mode::PowerDown :
			setModePowerDown();
			break;

		case nRF905Mode::Idle :
			setModeIdle();
			break;

		case nRF905Mode::Receive :
			setModeReceive();
			break;

		case nRF905Mode::Transmit :
			setModeTransmit();
			break;

		default :
			TRACE("Invalid mode: %u\n", mode);
			break;
	}
}


void nRF905::setModePowerDown()
{
	if (_mode == nRF905Mode::PowerDown) return;

	TRACE("mode:PowerDown\n");
	_mode = nRF905Mode::PowerDown;

	digitalWrite(_pwrPin, LOW);
	digitalWrite(_cePin, LOW);
	digitalWrite(_txenPin, LOW);
}


void nRF905::setModeIdle()
{
	if (_mode == nRF905Mode::Idle) return;

	TRACE("mode:Idle\n");
	_mode = nRF905Mode::Idle;

	digitalWrite(_pwrPin, HIGH);
	digitalWrite(_cePin, LOW);
	digitalWrite(_txenPin, LOW);
}


void nRF905::setModeReceive()
{
	_carrierDetected = false;
	_dataReady = false;

	if (_mode == nRF905Mode::Receive) return;

	TRACE("mode:Receive\n");
	_mode = nRF905Mode::Receive;

	digitalWrite(_pwrPin, HIGH);
	digitalWrite(_cePin, HIGH);
	digitalWrite(_txenPin, LOW);
}


void nRF905::setModeTransmit()
{
	_dataReady = false;

	if (_mode == nRF905Mode::Transmit) return;

	TRACE("mode:Transmit\n");
	_mode = nRF905Mode::Transmit;

	digitalWrite(_pwrPin, HIGH);
	digitalWrite(_cePin, HIGH);
	digitalWrite(_txenPin, HIGH);
}


void nRF905::readConfigRegisters()
{
	Tracer tracer("nRF905::readConfigRegisters");

	nRF905Mode originalMode = getMode();
	setModeIdle();
	_config.instruction = nRF905Instruction::ReadConfig;
	memset(_config.reg, 0, sizeof(_config.reg));
	transferSPI(_config.raw, sizeof(_config.raw));

	Tracer::hexDump(_config.reg, sizeof(_config.reg));

	setMode(originalMode);
}


bool nRF905::writeConfigRegisters()
{
	Tracer tracer("nRF905::writeConfigRegisters");

	Tracer::hexDump(_config.reg, sizeof(_config.reg));

	nRF905Mode originalMode = getMode();
	setModeIdle();
	_config.instruction = nRF905Instruction::WriteConfig;
	transferSPI(_config.raw, sizeof(_config.raw), true);

	setMode(originalMode);
	return true;
}


size_t nRF905::readTxPayload(void* buffer, size_t size)
{
	Tracer tracer("nRF905::readTxPayload", "%u", size);

	_txBuffer.instruction = nRF905Instruction::ReadTxPayload;
	memset(_txBuffer.payload, 0, sizeof(_txBuffer.raw));

	nRF905Mode originalMode = getMode();
	setModeIdle();
	transferSPI(_txBuffer.raw, sizeof(_txBuffer.raw));

	size = std::min(size, (size_t)sizeof(_txBuffer.payload));
	memcpy(buffer, _txBuffer.payload, size);

	setMode(originalMode);
	return size;
}


size_t nRF905::writeTxPayload(const void* buffer, size_t size)
{
	Tracer tracer("nRF905::writeTxPayload", "%u", size);

	_txBuffer.instruction = nRF905Instruction::WriteTxPayload;
	size = std::min(size, (size_t)sizeof(_txBuffer.payload));
	memcpy(_txBuffer.payload, buffer, size);

	Tracer::hexDump(_txBuffer.payload, size);

	nRF905Mode originalMode = getMode();
	setModeIdle();
	transferSPI(_txBuffer.raw, sizeof(_txBuffer.raw));

	setMode(originalMode);
	return size;
}


nRF905Packet nRF905::readRxPayload()
{
	//Tracer tracer("nRF905::readRxPayload");

	_rxBuffer.instruction = nRF905Instruction::ReadRxPayload;
	memset(_rxBuffer.payload, 0, sizeof(_rxBuffer.payload));
	transferSPI(_rxBuffer.raw, sizeof(_rxBuffer.raw));

	size_t payloadWidth = getRxPayloadWidth();
	nRF905Packet packet(payloadWidth);
	memcpy(packet.data(), _rxBuffer.payload, payloadWidth);

	return packet;
}


uint32_t nRF905::readTxAddress()
{
	Tracer tracer("nRF905::readTxAddress");

	nRF905Mode originalMode = getMode();
	setModeIdle();
	nRF905AddressBuffer txAddressBuffer;
	txAddressBuffer.instruction = nRF905Instruction::ReadTxAddress;
	memset(txAddressBuffer.address, 0, sizeof(txAddressBuffer.address));
	transferSPI(txAddressBuffer.raw, sizeof(txAddressBuffer.raw));

	uint32_t result = txAddressBuffer.address[0];
	result |= (txAddressBuffer.address[1] <<  8);
	result |= (txAddressBuffer.address[2] << 16);
	result |= (txAddressBuffer.address[3] << 24);

	setMode(originalMode);
	return result;
}


void nRF905::writeTxAddress(uint32_t address)
{
	Tracer tracer("nRF905::writeTxAddress", "%08X", address);

	nRF905Mode originalMode = getMode();
	setModeIdle();
	nRF905AddressBuffer txAddressBuffer;
	txAddressBuffer.instruction = nRF905Instruction::WriteTxAddress;
	txAddressBuffer.address[3] = (address >> 24) & 0xFF;
	txAddressBuffer.address[2] = (address >> 16) & 0xFF;
	txAddressBuffer.address[1] = (address >>  8) & 0xFF;
	txAddressBuffer.address[0] = (address      ) & 0xFF;
	transferSPI(txAddressBuffer.raw, sizeof(txAddressBuffer.raw));

	setMode(originalMode);
}


bool nRF905::transmit(uint32_t timeoutMs)
{
	Tracer tracer("nRF905::transmit", "%u", timeoutMs);

	uint32_t startTime = millis();
	nRF905Mode originalMode = getMode();
	if (_cdPin != 0)
	{
		// Await a free channel (no carrier detected)
		setModeReceive();
		delay(5); // Give RX some time to detect carrier (if any) 

		while ((digitalRead(_cdPin) == HIGH) && ((millis() - startTime) < timeoutMs))
			delay(1);

		if (digitalRead(_cdPin) == HIGH)
		{
			TRACE("Timeout waiting for free channel\n");
			setMode(originalMode);
			return false;
		}
	}

	_led.setColor(LED_RED);
	setModeTransmit();
	if (getAutoRetransmit())
		delay(timeoutMs);
	else
		while (!_dataReady && ((millis() - startTime) < timeoutMs))
			delay(1);
	setMode(originalMode);
	_led.setOff();

	if (!_dataReady)
	{
		TRACE("Timeout waiting for transmit\n");
		return false;
	}

	return true;
}


bool nRF905::receive(uint32_t timeoutMs)
{
	Tracer tracer("nRF905::receive", "%u", timeoutMs);

	nRF905Mode originalMode = getMode();
    setModeReceive();

    uint32_t waitedMs = 0;
	while (receivedPackets.empty() && waitedMs++ < timeoutMs)
	{
        delay(1);
		loop();
	}

    setMode(originalMode);
	return !receivedPackets.empty();
}


void IRAM_ATTR nRF905::carrierDetectISR()
{
	_instancePtr->_carrierDetected = true;
}

void IRAM_ATTR nRF905::dataReadyISR()
{
	_instancePtr->_dataReady = true;
}

void nRF905::loop()
{
	if (_led.isOn())
	{
		if (_ledOffMillis && (millis() >= _ledOffMillis))
		{
			_led.setOff();
			_ledOffMillis = 0;
		}
	}
	else if (_dataReady || _carrierDetected)
	{
		if (_dataReady)
			_led.setColor(LED_GREEN);
		else 
			_led.setColor(LED_CYAN);
		_ledOffMillis = millis() + 50;
	}

	if (_dataReady && _mode == nRF905Mode::Receive)
	{
		_dataReady = false;
		nRF905Packet packet = readRxPayload();
		receivedPackets.push_back(packet);
		if (_packetReceivedHandler) _packetReceivedHandler(packet);
	}
}

void nRF905::transferSPI(uint8_t* buffer, uint8_t length, bool sendOnly)
{
	uint8_t* resultBufferPtr = sendOnly ? nullptr : buffer;

	digitalWrite(_csPin, LOW);
	_spi.beginTransaction(SPISettings(NRF905_SPI_FREQ, MSBFIRST, SPI_MODE0));
	_spi.transferBytes(buffer, resultBufferPtr, length);
	_spi.endTransaction();
	digitalWrite(_csPin, HIGH);

	// The first byte is the status register, which is returned on every SPI transfer (unless send only).
	if (!sendOnly) _status = buffer[0]; 
}
