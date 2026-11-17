#include <ESPCoreDump.h>

#ifdef ESP32
bool writeCoreDump(Print& output)
{
    esp_core_dump_summary_t coreDumpSummary;
    esp_err_t err = esp_core_dump_get_summary(&coreDumpSummary);
    if (err != ESP_OK) 
    {
        output.printf("No core dump available. err: %d\n", err);
        return false;
    };
    
#ifndef ARDUINO_LOLIN_C3_MINI
    output.print("Backtrace: ");
    for (int i = 0; i < coreDumpSummary.exc_bt_info.depth; i++)
        output.printf("0x%08lx ", coreDumpSummary.exc_bt_info.bt[i]);
    output.println();
    output.printf("BT depth: %lu\n", static_cast<unsigned long>(coreDumpSummary.exc_bt_info.depth));
    output.printf("BT corrupt: %s\n", coreDumpSummary.exc_bt_info.corrupted ? "yes" : "no");
    output.printf("EXCCAUSE: 0x%08lx\n", coreDumpSummary.ex_info.exc_cause);
    output.printf("EXCVADDR: 0x%08lx\n", coreDumpSummary.ex_info.exc_vaddr);
#endif

    output.printf("Task: %s\n", coreDumpSummary.exc_task);
    output.printf("TCB: 0x%08lx\n", static_cast<unsigned long>(coreDumpSummary.exc_tcb));
    output.printf("PC: 0x%08lx\n", static_cast<unsigned long>(coreDumpSummary.exc_pc));
    output.printf(
        "Version: %lu\n",
        static_cast<unsigned long>(coreDumpSummary.core_dump_version));
    output.printf("ELF SHA: %s\n", coreDumpSummary.app_elf_sha256);

    char panicReason[128] = {};
    err = esp_core_dump_get_panic_reason(panicReason, sizeof(panicReason));
    if (err == ESP_OK)
        output.printf("Panic: %s\n", panicReason);
    else
        output.printf("Panic unavailable: %d\n", err);

    esp_core_dump_image_erase();

    return true;
}
#else
bool writeCoreDump(Print& output)
{
    output.println("Core dump not supported on ESP8266.\n");
    return false;
}
#endif
