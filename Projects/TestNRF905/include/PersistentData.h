#include <PersistentDataBase.h>
#include "Constants.h"

struct Settings : public BasicWiFiSettings
{
    Settings() : BasicWiFiSettings(PSTR("TestNRF905"))
    {
    }
};

Settings PersistentData;
