#include "file_server.h"
#include "sd_card.h"
#include "config.h"
#include "web_admin.h"
#include "web_pages.h"
#include <Arduino.h>

// Port of hms-cpap-fysetc/main/file_server.c
// ezShare-compatible endpoints: /dir, /download, /api/status

static ESP8266WebServer *s_server = nullptr;

static String file_view_header(web_pages::Language locale, const String &card_info) {
    const auto title = UI_TEXT(locale, "Pliki na karcie SD", "Files on the SD card");
    String heading = web_pages::document_start(locale, title);
    heading += F("<body class=\"files\"><div class=\"file-heading\"><h2>");
    heading += title;
    heading += F("</h2>");
    if (!card_info.isEmpty()) {
        heading += F("<span class=\"file-meta\">");
        heading += card_info;
        heading += F("</span>");
    }
    heading += F("</div>");
    return heading;
}

static String file_media_details(const SdFat &sd, web_pages::Language locale) {
    // FAT sectors are 512 bytes. Use cached volume geometry, without another SPI command.
    const uint64_t sectors = uint64_t(sd.clusterCount()) * sd.sectorsPerCluster();
    const bool use_gib = sectors >= 2097152UL;
    const unsigned long unit = use_gib ? 2097152UL : 2048UL;
    const unsigned long scaled = (sectors * 100 + unit / 2) / unit;
    char details[58];
    snprintf(details, sizeof(details), "%lu%c%02lu %s · FAT%u",
             scaled / 100, locale == web_pages::Language::Polish ? ',' : '.',
             scaled % 100, use_gib ? "GiB" : "MiB",
             static_cast<unsigned>(sd.fatType()));
    return String(details);
}

static void file_view_headers(web_pages::Language locale) {
    web_pages::localized_headers(*s_server, locale);
    s_server->sendHeader("Content-Security-Policy",
                        "default-src 'none'; style-src 'self'; frame-ancestors 'self'; base-uri 'none'");
}

static void file_view_notice(web_pages::Language locale, int code, const __FlashStringHelper *message,
                             const String &card_info = String()) {
    String page = file_view_header(locale, card_info);
    page += code >= 400 ? F("<p class=\"error\">") : F("<p>");
    page += message;
    page += F("</p></body></html>");
    file_view_headers(locale);
    s_server->send(code, "text/html; charset=utf-8", page);
}

static String html_text(String value) {
    value.replace("&", "&amp;");
    value.replace("<", "&lt;");
    value.replace(">", "&gt;");
    value.replace("\"", "&quot;");
    value.replace("'", "&#39;");
    return value;
}

static String query_value(const String &value) {
    const char hex[] = "0123456789ABCDEF";
    String encoded;
    encoded.reserve(value.length() * 3);
    for (size_t i = 0; i < value.length(); ++i) {
        const uint8_t c = value[i];
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            encoded += static_cast<char>(c);
        } else {
            encoded += '%';
            encoded += hex[c >> 4];
            encoded += hex[c & 15];
        }
    }
    return encoded;
}

static bool mount_for_read(bool browser = false, web_pages::Language locale = web_pages::Language::English) {
    if (sd_card_mount()) return true;

    if (!sd_card_bus_available()) {
        s_server->sendHeader("Retry-After", "3");
        if (browser) file_view_notice(locale, 503,
            UI_TEXT(locale, "Magistrala SD jest zajęta (sd_busy). Spróbuj ponownie za chwilę.",
                            "The SD bus is busy (sd_busy). Try again in a moment."),
            UI_TEXT(locale, "Karta chwilowo niedostępna", "Card temporarily unavailable"));
        else s_server->send(503, "text/plain", "sd_busy");
    } else {
        if (browser) file_view_notice(locale, 500,
            UI_TEXT(locale, "Nie udało się zamontować karty SD (sd_mount_failed).",
                            "Could not mount the SD card (sd_mount_failed)."),
            UI_TEXT(locale, "Karta niedostępna", "Card unavailable"));
        else s_server->send(500, "text/plain", "sd_mount_failed");
    }
    return false;
}

// ---------------------------------------------------------------------------
// URL-decode %5C and normalize backslashes to forward slashes
// ---------------------------------------------------------------------------
static void normalize_path(String &path, bool legacy) {
    if (legacy) {
        path.replace("%5C", "/");
        path.replace("%5c", "/");
    }
    path.replace("\\", "/");
}

static bool invalid_path(const String &path, bool legacy) {
    if (legacy) return path.indexOf("..") >= 0;
    return path == ".." || path.startsWith("../") || path.endsWith("/..") ||
           path.indexOf("/../") >= 0;
}

// ---------------------------------------------------------------------------
// GET /dir?dir=A:/DATALOG[/YYYYMMDD]
//
// Returns ezShare-style HTML directory listing.
// Format: date/time  size_or_DIR  <a href="...">name</a>
// ---------------------------------------------------------------------------
static void handle_dir(bool browser) {
    const auto locale = browser ? web_pages::language(*s_server) : web_pages::Language::English;
    String dir_param = s_server->arg("dir");
    if (dir_param.isEmpty()) {
        if (!browser) {
            s_server->send(400, "text/plain", "missing dir param");
            return;
        }
        dir_param = F("A:/");
    }

    // Strip "A:" prefix
    if (dir_param.startsWith("A:")) dir_param = dir_param.substring(2);
    normalize_path(dir_param, !browser);

    if (invalid_path(dir_param, !browser)) {
        if (browser) file_view_notice(locale, 400, UI_TEXT(locale, "Nieprawidłowa ścieżka folderu.", "Invalid folder path."));
        else s_server->send(400, "text/plain", "invalid path");
        return;
    }

    // Remove leading slash for SdFat relative path
    if (dir_param.startsWith("/")) dir_param = dir_param.substring(1);
    if (browser && dir_param.endsWith("/")) dir_param.remove(dir_param.length() - 1);

    if (!mount_for_read(browser, locale)) return;

    SdFat &sd = sd_card_get();
    const auto previous_card_error = sd.sdErrorCode();
    const String card_info = browser ? file_media_details(sd, locale) : String();
    FatFile dir;
    const bool opened = dir_param.isEmpty() ? dir.openRoot(&sd) : dir.open(&sd, dir_param.c_str(), O_RDONLY);
    if (!opened || !dir.isDir()) {
        dir.close();
        sd_card_unmount();
        if (browser) file_view_notice(locale, 404,
            UI_TEXT(locale, "Nie udało się otworzyć tego folderu.", "Could not open this folder."), card_info);
        else s_server->send(404, "text/plain", "directory not found");
        return;
    }

    s_server->setContentLength(CONTENT_LENGTH_UNKNOWN);
    if (browser) {
        file_view_headers(locale);
        s_server->send(200, "text/html; charset=utf-8", "");
        s_server->sendContent(file_view_header(locale, card_info));
        String trail(F("<p class=\"file-path\"><strong>/"));
        trail += html_text(dir_param);
        trail += F("</strong>");
        if (!dir_param.isEmpty()) {
            const int slash = dir_param.lastIndexOf('/');
            trail += F(" · <a href=\"/files?dir=A:/");
            if (slash >= 0) trail += query_value(dir_param.substring(0, slash));
            trail += UI_TEXT(locale, "\">Folder wyżej</a>", "\">Up one folder</a>");
        }
        trail += F("</p><ul class=\"file-list\">");
        s_server->sendContent(trail);
    } else {
        s_server->send(200, "text/html", "");
        s_server->sendContent("<html><body><pre>\r\n");
    }

    FatFile entry;
    char name[256];
    bool has_entries = false;

    while (entry.openNext(&dir, O_RDONLY)) {
        yield();
        if (!entry.getName(name, browser ? sizeof(name) : 42) || name[0] == '.') {
            entry.close();
            continue;
        }

        has_entries = true;
        if (browser) {
            const bool folder = entry.isDir();
            const auto size = entry.fileSize();
            entry.close();
            String path = dir_param;
            if (!path.isEmpty()) path += '/';
            path += name;
            String line(folder ? F("<li><a href=\"/files?dir=A:/") : F("<li><a href=\"/download?file="));
            line += query_value(path);
            if (!folder) {
                line += F("&amp;view=files\" download=\"");
                line += html_text(name);
            }
            line += F("\">");
            line += html_text(name);
            line += F("</a><small>");
            if (folder) {
                line += F("Folder");
            } else {
                line += static_cast<unsigned long>(size);
                line += F(" B");
            }
            line += F("</small></li>");
            s_server->sendContent(line);
            continue;
        }

        char line[256];
        if (entry.isDir()) {
            snprintf(line, sizeof(line),
                     "2026- 1- 1    0:00:00         &lt;DIR&gt;   "
                     "<a href=\"dir?dir=A:/%s/%.41s\"> %.41s</a>\r\n",
                     dir_param.c_str(), name, name);
        } else {
            long size_kb = (long)((entry.fileSize() + 1023) / 1024);
            if (size_kb < 1) size_kb = 1;
            snprintf(line, sizeof(line),
                     "2026- 1- 1    0:00:00       %5ldKB  "
                     "<a href=\"download?file=/%s/%.41s\"> %.41s</a>\r\n",
                     size_kb, dir_param.c_str(), name, name);
        }
        entry.close();
        s_server->sendContent(line);
    }

    const bool read_failed = dir.getError() || sd.sdErrorCode() != previous_card_error;
    dir.close();
    if (browser) {
        s_server->sendContent_P(PSTR("</ul>"));
        if (read_failed) s_server->sendContent(String(UI_TEXT(locale,
            "<p class=\"error\">Błąd odczytu listy plików.</p>", "<p class=\"error\">Could not read the file listing.</p>")));
        else if (!has_entries) s_server->sendContent(String(UI_TEXT(locale,
            "<p class=\"muted\">Folder jest pusty.</p>", "<p class=\"muted\">This folder is empty.</p>")));
        s_server->sendContent_P(PSTR("</body></html>"));
    } else {
        s_server->sendContent("</pre></body></html>");
    }
    s_server->sendContent("");  // End chunked
    sd_card_unmount();

    Serial.printf("[file_srv] GET /dir dir=%s\n", dir_param.c_str());
}

// ---------------------------------------------------------------------------
// GET /download?file=DATALOG/YYYYMMDD/filename.edf
//
// Streams raw file bytes in 1460-byte chunks (ESP8266 MTU).
// Supports Range header for delta downloads.
// ---------------------------------------------------------------------------
static void handle_download() {
    const bool legacy = s_server->arg("view") != "files";
    String file_param = s_server->arg("file");
    if (file_param.length() == 0) {
        s_server->send(400, "text/plain", "missing file param");
        return;
    }

    // Strip "A:" prefix
    if (file_param.startsWith("A:")) file_param = file_param.substring(2);
    normalize_path(file_param, legacy);

    if (invalid_path(file_param, legacy)) {
        s_server->send(400, "text/plain", "invalid path");
        return;
    }

    if (file_param.startsWith("/")) file_param = file_param.substring(1);

    // Check for Range header
    long offset = 0;
    if (s_server->hasHeader("Range")) {
        String range = s_server->header("Range");
        int eq = range.indexOf("bytes=");
        if (eq >= 0) {
            offset = range.substring(eq + 6).toInt();
            if (offset < 0) offset = 0;
        }
    }

    if (!mount_for_read()) return;

    SdFat &sd = sd_card_get();
    FatFile file;
    if (!file.open(&sd, file_param.c_str(), O_RDONLY)) {
        sd_card_unmount();
        s_server->send(404, "text/plain", "not found");
        return;
    }

    uint32_t file_size = file.fileSize();
    if (offset > 0) file.seekSet(offset);
    uint32_t remaining = file_size - offset;

    s_server->setContentLength(remaining);
    if (offset > 0) {
        s_server->send(206, "application/octet-stream", "");
    } else {
        s_server->send(200, "application/octet-stream", "");
    }

    uint8_t buf[FILE_CHUNK_BYTES];
    size_t total = 0;
    int n;

            while ((n = file.read(buf, sizeof(buf))) > 0) {

                s_server->client().write(buf, n);

                total += n;

                yield();  // Feed watchdog

            }
    file.close();
    sd_card_unmount();

    Serial.printf("[file_srv] GET /download %s offset=%ld bytes=%zu\n",
                  file_param.c_str(), offset, total);
}

// ---------------------------------------------------------------------------
// GET /api/status
// ---------------------------------------------------------------------------
static void handle_status() {
    char buf[256];
    unsigned long up = millis() / 1000;
    int secs = up % 60, mins = (up / 60) % 60, hrs = up / 3600;
    const String reset_reason = ESP.getResetReason();
    const unsigned reset_code = static_cast<unsigned>(ESP.getResetInfoPtr()->reason);

    snprintf(buf, sizeof(buf),
             "{\"state\":\"FILE_SERVER\",\"wifi\":%s,"
             "\"free_heap\":%u,"
             "\"uptime\":\"%dh%02dm%02ds\","
             "\"fw_version\":\"%s\","
             "\"reset_reason\":\"%s\",\"reset_reason_code\":%u}",
             WiFi.isConnected() ? "true" : "false",
             ESP.getFreeHeap(),
             hrs, mins, secs,
             APP_VERSION, reset_reason.c_str(), reset_code);

    s_server->send(200, "application/json", buf);
}

static void handle_status_page() {
    const auto locale = web_pages::language(*s_server);
    const bool pl = locale == web_pages::Language::Polish;
    const unsigned long uptime = millis() / 1000;
    const String reset = ESP.getResetReason();
    const bool connected = WiFi.isConnected();
    const unsigned reset_code = ESP.getResetInfoPtr()->reason;
    static const char *const reset_pl[] = {
        "Włączenie zasilania", "Watchdog sprzętowy", "Wyjątek", "Watchdog programowy",
        "Restart programowy", "Wybudzenie z uśpienia", "Reset zewnętrzny"
    };
    const char *reason = pl ? (reset_code < sizeof(reset_pl) / sizeof(*reset_pl) ? reset_pl[reset_code] : "Nieznany")
                            : reset.c_str();
    char details[520];
    snprintf(details, sizeof(details),
             "<div><dt>%s</dt><dd>%lu h %02lu min %02lu s</dd></div>"
             "<div><dt>Firmware</dt><dd><code>%s</code></dd></div>"
             "<div><dt>%s</dt><dd>%s (%s %u)</dd></div>"
             "</dl></section>",
             pl ? "Czas pracy" : "Uptime",
             uptime / 3600, (uptime / 60) % 60, uptime % 60, APP_VERSION,
             pl ? "Ostatni reset" : "Last reset", reason, pl ? "kod" : "code", reset_code);

    String page;
    page.reserve(2700);
    page += F("<section class=\"card wide\"><h2>Adapter</h2><dl><div><dt>Wi-Fi</dt><dd>");
    page += connected ? UI_TEXT(locale, "Połączone", "Connected")
                      : UI_TEXT(locale, "Rozłączone", "Disconnected");
    if (connected) {
        const String ssid = WiFi.SSID();
        if (ssid.length()) {
            page += F(" · <bdi>");
            page += html_text(ssid);
            page += F("</bdi>");
        }
    }
    page += F("</dd></div>");
    page += details;
    page += UI_TEXT(locale,
        "<section class=\"card wide file-panel\" aria-label=\"Pliki na karcie SD\">"
        "<iframe class=\"file-frame\" src=\"/files\" title=\"Przeglądarka plików na karcie SD\"",
        "<section class=\"card wide file-panel\" aria-label=\"Files on the SD card\">"
        "<iframe class=\"file-frame\" src=\"/files\" title=\"SD card file browser\"");
    page += F(" sandbox=\"allow-same-origin allow-downloads\"></iframe></section>");
    web_admin_append_controls(page, locale);
    page += UI_TEXT(locale,
        "<div class=\"actions\"><a class=\"button secondary\" href=\"/status\">Odśwież status</a>"
        "<a class=\"button secondary\" href=\"/api/status\">Dane JSON</a></div>",
        "<div class=\"actions\"><a class=\"button secondary\" href=\"/status\">Refresh status</a>"
        "<a class=\"button secondary\" href=\"/api/status\">JSON data</a></div>");
    web_pages::send(*s_server, locale, UI_TEXT(locale, "Serwer plików", "File server"), page, 200, true);
}

void file_server_init(ESP8266WebServer &server) {
    s_server = &server;
    server.on("/", HTTP_GET, handle_status_page);
    server.on("/dir", HTTP_GET, [] { handle_dir(false); });
    server.on("/files", HTTP_GET, [] { handle_dir(true); });
    server.on("/download", HTTP_GET, handle_download);
    server.on("/api/status", HTTP_GET, handle_status);
    server.on("/status", HTTP_GET, handle_status_page);
    server.on("/ui.css", HTTP_GET, [] {
        s_server->send_P(200, PSTR("text/css; charset=utf-8"), web_pages::styles);
    });
    server.collectHeaders("Range", "Origin", "Accept-Language");
    web_admin_init(server);
    Serial.println(F("[file_srv] Registered: / /dir /files /download /status /api/status"));
}
