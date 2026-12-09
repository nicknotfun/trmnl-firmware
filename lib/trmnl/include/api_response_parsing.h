#include "api_types.h"

ApiSetupResponse parseResponse_apiSetup(String &payload);
ApiDisplayResponse parseResponse_apiDisplay(String &payload);

// A local display accepts content and scheduling, never remote maintenance.
// false means an API error, including the legacy JSON 500 reset command.
bool restrictLocalDisplayResponse(ApiDisplayResponse &response);
