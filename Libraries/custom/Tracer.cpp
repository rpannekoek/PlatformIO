#include "Tracer.h"
#include <Arduino.h>

Print* Tracer::_traceToPtr = nullptr;
char _traceMsg[256];

#ifdef ESP32
SemaphoreHandle_t _traceMutex;
#endif



void Tracer::traceTo(Print& dest)
{
    _traceToPtr = &dest;
#ifdef ESP32
    _traceMutex = xSemaphoreCreateMutex();
#endif
}


void Tracer::trace(const String& format, ...)
{
    if (_traceToPtr == nullptr)
        return;

#ifdef ESP32
    xSemaphoreTake(_traceMutex, 1000);
#endif

    va_list args;
    va_start(args, format);
    int length = vsnprintf(_traceMsg, sizeof(_traceMsg) - 1, format.c_str(), args);
    _traceMsg[length] = 0;
    va_end(args);

    _traceToPtr->print(_traceMsg);

#ifdef ESP32
    xSemaphoreGive(_traceMutex);
#endif
}


void Tracer::traceFreeHeap()
{
#ifdef ESP32
    traceHeapStats(
        "Internal",
        ESP.getHeapSize(),
        ESP.getFreeHeap(),
        ESP.getMinFreeHeap(),
        ESP.getMaxAllocHeap()
        );

    traceHeapStats(
        "PSRAM",
        ESP.getPsramSize(),
        ESP.getFreePsram(),
        ESP.getMinFreePsram(),
        ESP.getMaxAllocPsram()
        );
#else
    trace(F("Heap statistics:\n"));
    trace(F("\t%u bytes free\n"), ESP.getFreeHeap());
    trace(F("\tLargest free block: %u\n"), ESP.getMaxFreeBlockSize());
#endif
}


void Tracer::traceHeapStats(const char* heapName, uint32_t total, uint32_t free, uint32_t minFree, uint32_t largest)
{
    total /= 100; // Calculate percentages
    if (total == 0) return;

    trace(F("%s heap statistics:\n"), heapName);
    trace(F("\t%u bytes free (%d %%)\n"), free, free / total);
    trace(F("\t%u bytes free minimal (%d %%)\n"), minFree, minFree / total);
    trace(F("\tLargest free block: %u\n"), largest);
}


void Tracer::hexDump(const uint8_t* data, size_t length)
{
    if (_traceToPtr == nullptr) return;
    
    for (int row = 0; row < length; row += 16)
    {
        // Output hex values
        for (int col = 0; col < 16; col++ )
        {
            int index = row + col;
            if (index < length)
                _traceToPtr->printf("%02X ", data[index]);
            else
                _traceToPtr->print("   ");
            if (col == 7)
                _traceToPtr->print(" ");
        }

        // Output ASCII representation
        for (int col = 0; col < 16; col++ )
        {
            int index = row + col;
            char ascii = ' ';
            if (index < length)
                ascii = data[index];
            if ((ascii < 32) || (ascii > 127)) ascii = '.';
            _traceToPtr->printf("%c ", ascii);
            if (col == 7)
                _traceToPtr->print(" ");
        }

        _traceToPtr->println();
    }
}

String Tracer::getCoreID()
{
#ifdef ESP32
    String result = "[Core ";
    result += xPortGetCoreID();
    result += "]";
    return result;    
#else
    return String();
#endif 
}

//Constructor
Tracer::Tracer(const String& name, const char* arg)
{
    if (arg == nullptr)
        trace(F("%s() entry %s\n"), name.c_str(), getCoreID().c_str());
    else
        trace(F("%s(\"%s\") entry %s\n"), name.c_str(), arg, getCoreID().c_str());

    _name = name;
    _startMicros = micros();
}

Tracer::Tracer(const String& name, const String& format, ...)
{
    char params[96];

    va_list args;
    va_start(args, format);
    vsnprintf(params, sizeof(params), format.c_str(), args);
    _traceMsg[sizeof(params) - 1] = 0;
    va_end(args);

    trace(F("%s(%s) entry %s\n"), name.c_str(), params, getCoreID().c_str());

    _name = name;
    _startMicros = micros();
}

//Destructor
Tracer::~Tracer()
{
    float duration = float(micros() - _startMicros) / 1000;
    trace(F("%s exit. Duration: %0.1f ms.\n"), _name.c_str(), duration);
}
