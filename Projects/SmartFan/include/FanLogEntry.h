#include <Arduino.h>
#include <TimeUtils.h>
#include <HtmlWriter.h>
#include <Zehnder.h>

struct FanLogEntry
{
    time_t time;
    FanSettings fanSettings;

    void writeCsv(Print& output) const
    {
        output.printf("%s;", formatTime("%F %T", time));
        output.printf("%u;", fanSettings.percentage);
        output.printf("%s;", fanSettings.getSpeedPresetName());
        output.printf("%u;", fanSettings.timer);
        output.printf("%0.1f;", fanSettings.getPowerEstimate());
        output.println();
    }

    void writeHtml(HtmlWriter& html) const
    {
        html.writeRowStart();
        html.writeCell(formatTime("%H:%M", time));
        html.writeCell("%u", fanSettings.percentage);
        html.writeCell("%s", fanSettings.getSpeedPresetName());
        html.writeCell("%u", fanSettings.timer);
        html.writeCell("%0.1f", fanSettings.getPowerEstimate());
        html.writeRowEnd();
    }

    static void writeHtmlHeader(HtmlWriter& html)
    {
        html.writeRowStart();
        html.writeHeaderCell("Time");
        html.writeHeaderCell("Percentage");
        html.writeHeaderCell("Speed Preset");
        html.writeHeaderCell("Timer (min)");
        html.writeHeaderCell("Power (W)");
        html.writeRowEnd();
    }

    static void writeCsvHeader(Print& output)
    {
        output.println("Time;Percentage;Speed Preset;Timer (min);Power (W)");
    }

    bool isSimilarTo(const FanLogEntry& other) const
    {
        return (abs(fanSettings.percentage - other.fanSettings.percentage) < 2)
            && (fanSettings.speedPreset == other.fanSettings.speedPreset)
            && (fanSettings.timer == other.fanSettings.timer);
    }
};