// HTTP server: the web page, the JSON API and the older raw-bitmap routes.
// Each connection runs in its own small task, so a client waiting for a print does not hold up others.
#pragma once

namespace server {

void begin();
void loop();  // accepts new connections

}  // namespace server
