#pragma once

#include <ESP8266WebServer.h>

namespace web_pages { enum class Language; }

void web_admin_init(ESP8266WebServer &server);
void web_admin_append_controls(String &page, web_pages::Language locale);
