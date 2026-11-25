#ifndef REST_CLIENT_H
#define REST_CLIENT_H

#include <ArduinoJson.h>
#include <StreamUtils.h>
#include <atomic>

#ifdef ESP8266
#include <AsyncHTTPRequest_Generic.hpp>
#else
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#endif

constexpr int HTTP_REQUEST_PENDING = 0;
constexpr int HTTP_OK = 200;
constexpr int HTTP_OPEN_FAILED = -100;
constexpr int HTTP_SEND_FAILED = -101;
constexpr int RESPONSE_PARSING_FAILED = -102;
constexpr int HTTP_REQUEST_TIMEOUT = -103;

enum struct RequestMethod
{
    GET,
    POST,
    PUT,
    DELETE
};

class RESTClient
{
    public:
        static constexpr uint32_t DEFAULT_TLS_IDLE_TIMEOUT = 60 * 60; // 1 hour

        bool isInitialized = false;

        RESTClient(
                uint16_t timeout,
                MemoryType memoryType = MemoryType::Auto,
                uint32_t tlsIdleTimeout = DEFAULT_TLS_IDLE_TIMEOUT)
                : _memoryType(memoryType), _timeout(timeout), _tlsIdleTimeoutMs(tlsIdleTimeout * 1000) {}

        String getBaseUrl() { return _baseUrl; }
        String getLastError() { return _lastError; }
        bool isResponsePending() { return _requestMillis != 0; }
        bool isRequestPending() { return isResponsePending() && !isResponseAvailable(); }
        uint32_t getResponseTimeMs() { return _responseTimeMs; }

        void setBearerToken(const String& bearerToken);
        virtual int requestData(const String& urlSuffix = "");
        int awaitData(const String& urlSuffix = "");
        void resetTLS();

    protected:
        JsonDocument _filterDoc;

        bool begin(const String& baseUrl, const char* certificate = nullptr);
        void setHeader(const String& name, const String& value);
        void setContentType(const String& contentType) { setHeader("Content-Type", contentType); }
        virtual bool parseResponse(const JsonDocument& response) = 0;
        void setLastError(const String& message) { _lastError = message; }
        int request(RequestMethod method, const String& urlSuffix, const String& payload, String& response);
        int request(RequestMethod method, const String& urlSuffix, const String& payload, JsonDocument& response);

    private:
#ifdef ESP8266    
        AsyncHTTPRequest _asyncHttpRequest;
#else
        struct RequestJob
        {
            RESTClient* clientPtr = nullptr;
            String url;
            RequestMethod method = RequestMethod::GET;
            String payload;
            String response;
            int result = HTTP_REQUEST_PENDING;
            bool asynchronous = false;
            std::atomic<bool> completed{false};
        };

        static QueueHandle_t _requestQueue;
        static TaskHandle_t _taskHandle;
        NetworkClientSecure* _tlsClientPtr = nullptr;
        HTTPClient _httpClient;
        std::atomic<int> _httpResult{0};
        RequestJob _asyncRequestJob;

        static bool ensureWorker();
        static void run(void* taskParam);
        bool enqueueRequest(RequestJob& requestJob, TickType_t waitTicks = 0);
        void runRequest(RequestJob& requestJob);
#endif
        const char* _certificate = nullptr;
        String _baseUrl;
        String _bearerToken;
        String _lastError;
        MemoryType _memoryType;
        uint16_t _timeout;
        volatile uint32_t _requestMillis = 0;
        uint32_t _lastTlsRequestMillis = 0;
        uint32_t _tlsIdleTimeoutMs;
        uint32_t _responseTimeMs = 0;
        MemoryStream* _responsePtr = nullptr;

        int startRequest(const String& url);
        bool isResponseAvailable();
        int getResponse();
};

#endif