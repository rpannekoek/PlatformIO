#pragma once

#include <TimeUtils.h>

constexpr int8_t SPI_SCK_PIN = 18;
constexpr int8_t SPI_MISO_PIN = 19;
constexpr int8_t SPI_MOSI_PIN = 23;
constexpr uint8_t NRF905_CS_PIN = 5;
constexpr uint8_t NRF905_CE_PIN = 33;
constexpr uint8_t NRF905_PWR_PIN = 22;
constexpr uint8_t NRF905_TXEN_PIN = 32;
constexpr uint8_t NRF905_DR_PIN = 21;
constexpr uint8_t NRF905_CD_PIN = 0;

constexpr int DEBUG_BAUDRATE = 115200;
constexpr size_t HTTP_RESPONSE_BUFFER_SIZE = 8 * 1024;

constexpr int DAY_STATS_LOG_SIZE = 7; // one week of daily stats

constexpr int FAN_LOG_SIZE = 150;
constexpr int FAN_LOG_PAGE_SIZE = 50;

constexpr int MAX_EVENT_LOG_SIZE = 50;

constexpr int FTP_RETRY_INTERVAL = 15 * SECONDS_PER_MINUTE;
constexpr int FTP_TIMEOUT_MS = 5000;
constexpr int FTP_FORCE_SYNC_INTERVAL = SECONDS_PER_HOUR;

const char* ContentTypeHtml = "text/html;charset=UTF-8";
const char* ContentTypeText = "text/plain";
const char* ContentTypeJson = "application/json";
const char* ButtonClass = "button";
