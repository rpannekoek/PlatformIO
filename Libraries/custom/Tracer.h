#ifndef TRACER_H
#define TRACER_H

#include <Arduino.h>
#include <WString.h>

#define TRACE(...) Tracer::trace(__VA_ARGS__)


class Tracer
{
  public:
    Tracer(const String& name, const char* arg = nullptr);
    Tracer(const String& name, const String& format, ...);
    ~Tracer();

    static void traceTo(Print& dest);
    static Print* getTraceOutput() { return _traceToPtr; }
    static void trace(const String& format, ...);
    static void traceFreeHeap();
    static void hexDump(const uint8_t* data, size_t length);

  private:
    static Print* _traceToPtr;
    String _name;
    unsigned long _startMicros;

    String getCoreID();

    static void traceHeapStats(const char* heapName, uint32_t total, uint32_t free, uint32_t minFree, uint32_t largest);
};

#endif