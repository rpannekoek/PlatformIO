#pragma once

#include <functional>
#include <vector>
#include <Print.h>
#include <SPI.h>
#include <LED.h>

constexpr uint8_t NRF905_XTAL_FREQ_MHZ = 16;
constexpr uint32_t NRF905_SPI_FREQ = 1000000; // 1 MHz
constexpr size_t NRF905_REGISTER_COUNT = 10;
constexpr size_t NRF905_MAX_FRAMESIZE = 32;
constexpr uint32_t NRF905_DEFAULT_RX_ADDRESS = 0xE7E7E7E7;

enum class nRF905Instruction : uint8_t
{
	WriteConfig = 0x00,
	ReadConfig = 0x10,
	WriteTxPayload = 0x20,
	ReadTxPayload = 0x21,
	WriteTxAddress = 0x22,
	ReadTxAddress = 0x23,
	ReadRxPayload = 0x24,
	ChannelConfig = 0x80
};

struct __attribute__((packed)) nRF905ConfigParams
{
	int CH_NO : 9;
	int HFREQ_PLL : 1;
	int PA_PWR : 2;
	int RX_RED_PWR : 1;
	int AUTO_RETRAN : 1;
	int UNUSED : 2;
	int RX_AFW : 4;
	int TX_AFW : 4;
	int RX_PW : 8;
	int TX_PW : 8;
	uint8_t RX_ADDRESS[4];
	int UP_CLK_FREQ : 2;
	int UP_CLK_EN : 1;
	int XOF : 3;
	int CRC_EN : 1;
	int CRC_MODE: 1;
};

typedef union 
{
	uint8_t raw[NRF905_REGISTER_COUNT + 1];
	struct __attribute__((packed)) 
	{
		nRF905Instruction instruction;
		union 
		{
			uint8_t	reg[NRF905_REGISTER_COUNT];
			struct nRF905ConfigParams params;
		};
	};
} nRF905ConfigBuffer;

typedef union 
{
	uint8_t raw[NRF905_MAX_FRAMESIZE + 1];
	struct __attribute__((packed))
	{
		nRF905Instruction instruction;
		uint8_t	payload[NRF905_MAX_FRAMESIZE];
	};
} nRF905Buffer;

typedef union 
{
	uint8_t	raw[5];
	struct __attribute__((packed)) 
	{
		nRF905Instruction instruction;
		uint8_t	address[4];
	};
} nRF905AddressBuffer;

class nRF905Packet : public std::vector<uint8_t>
{
    public:
        using std::vector<uint8_t>::vector;

        void writeHexDump(Print& output) const;
};

enum struct nRF905Mode : uint8_t
{
	PowerDown = 0,
	Idle,
	Receive,
	Transmit
};

class nRF905 
{
	public:
		nRF905(
			LED& led,
			SPIClass& spi,
			uint8_t csPin,
			uint8_t cePin,
			uint8_t pwrPin,
			uint8_t txenPin,
			uint8_t drPin,
			uint8_t cdPin = 0);

		std::vector<nRF905Packet> receivedPackets;

		bool begin();
		void loop();

		uint8_t getStatus() { return _status; }
		nRF905Mode getMode() { return _mode; }
		void setMode(nRF905Mode mode);
		void setModePowerDown();
		void setModeIdle();
		void setModeReceive();
		void setModeTransmit();

		float getFrequencyMHz() { return (422.4 + (float)_config.params.CH_NO / 10) * (_config.params.HFREQ_PLL + 1); }
		bool setFrequencyMHz(float freqMHz);
		int8_t getTxPower() { return _txPower[_config.params.PA_PWR]; }
		bool setTxPower(int8_t power);
		bool getRxReducedPower() { return _config.params.RX_RED_PWR; }
		void setRxReducedPower(bool reduced) { _config.params.RX_RED_PWR = reduced; }
		bool getAutoRetransmit() { return _config.params.AUTO_RETRAN; }
		void setAutoRetransmit(bool enable) { _config.params.AUTO_RETRAN = enable; }
		uint8_t getRxAddressWidth() { return _config.params.RX_AFW; }
		bool setRxAddressWidth(uint8_t width);
		uint8_t getTxAddressWidth() { return _config.params.TX_AFW; }
		bool setTxAddressWidth(uint8_t width);
		uint8_t getTxPayloadWidth() { return _config.params.TX_PW; }
		bool setTxPayloadWidth(uint8_t width);
		uint8_t getRxPayloadWidth() { return _config.params.RX_PW; }
		bool setRxPayloadWidth(uint8_t width);
		uint32_t getRxAddress();
		void setRxAddress(uint32_t address);
		bool getCrcEnabled() { return _config.params.CRC_EN; }
		void setCrcEnabled(bool enable) { _config.params.CRC_EN = enable; }
		uint8_t getCrcBitSize() { return _config.params.CRC_MODE ? 16 : 8; }
		bool setCrcBitSize(uint8_t bits);
		uint32_t getXtalFrequencyMhz() { return (_config.params.XOF + 1) * 4; }
		bool setXtalFrequencyMHz(uint8_t freqMHz);
		bool getClkOutEnabled() { return _config.params.UP_CLK_EN; }
		void setClkOutEnabled(bool enable) { _config.params.UP_CLK_EN = enable; }
		float getClkOutFrequencyMHz() { return _clkOutFreqMHz[_config.params.UP_CLK_FREQ]; }
		bool setClkOutFrequencyMHz(float freqMHz);

		void readConfigRegisters();
		bool writeConfigRegisters();
		uint32_t readTxAddress();
		void writeTxAddress(uint32_t address);
		size_t readTxPayload(void* buffer, size_t size);
		size_t writeTxPayload(const void* buffer, size_t size);
		bool transmit(uint32_t timeoutMs);
		bool receive(uint32_t timeoutMs);
        void onPacketReceived(std::function<void(const nRF905Packet&)> handler) { _packetReceivedHandler = handler; }

	private:
		uint8_t	_cdPin;
		uint8_t	_cePin;
		uint8_t	_csPin;
		uint8_t	_drPin;
		uint8_t	_pwrPin;
		uint8_t	_txenPin;

		LED& _led;
		SPIClass& _spi;

		uint8_t _status = 0;
		nRF905Mode _mode = nRF905Mode::PowerDown;
		uint32_t _ledOffMillis = 0;

		nRF905ConfigBuffer _config;
		nRF905Buffer _rxBuffer;
		nRF905Buffer _txBuffer;

		std::function<void(const nRF905Packet&)> _packetReceivedHandler = nullptr;

		volatile bool _carrierDetected = false;		
		volatile bool _dataReady = false;

		static int8_t _txPower[4];
		static float _clkOutFreqMHz[4];
		static nRF905* _instancePtr;

		bool testSPI();
		void transferSPI(uint8_t* buffer, uint8_t length, bool sendOnly = false);
		nRF905Packet readRxPayload();

		static void IRAM_ATTR dataReadyISR();
		static void IRAM_ATTR carrierDetectISR();
};
