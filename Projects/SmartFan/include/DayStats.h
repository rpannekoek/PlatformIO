#include <stdint.h>
#include <time.h>

struct DayStats
{
    time_t dayStartTime;
    uint32_t powerAboveThresholdDuration = 0; // seconds
    float maxPower = 0; // W
    float energy = 0;  // Wh

    void update(uint32_t duration, float power, float threshold)
    {
        energy += power * duration / 3600.0F;
        if (power >= threshold)
            powerAboveThresholdDuration += duration;
        if (power > maxPower) maxPower = power;
    }

    void writeHtml(HtmlWriter& html) const
    {
        html.writeRowStart();
        html.writeCell(formatTime("%A", dayStartTime));
        html.writeCell(formatTimeSpan(powerAboveThresholdDuration, true, false));
        html.writeCell("%0.1f W", maxPower);
        html.writeCell("%0.1f Wh", energy);
        html.writeRowEnd();
    }

    static void writeHtmlHeader(HtmlWriter& html)
    {
        html.writeRowStart();
        html.writeHeaderCell("Day");
        html.writeHeaderCell("Above Threshold");
        html.writeHeaderCell("Max Power");
        html.writeHeaderCell("Energy");
        html.writeRowEnd();
    }
};