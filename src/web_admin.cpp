#include "web_admin.h"
#include "web_pages.h"
#include "config.h"
#include <BearSSLHelpers.h>
#include <Updater.h>
#include <cstring>

#if __has_include("ota_public_key.h")
#include "ota_public_key.h"
#else
static const char ota_public_key[] PROGMEM = "";
#endif
static constexpr bool ota_configured = sizeof(ota_public_key) > 1;

#define FYSETC_STRINGIFY_VALUE(value) #value
#define FYSETC_STRINGIFY(value) FYSETC_STRINGIFY_VALUE(value)
static_assert(OTA_RELEASE > 0, "OTA release number must be positive");

enum class UploadState { Idle, Receiving, Ready, Failed };

static constexpr size_t manifest_size = 48;
static constexpr size_t signature_size = 256;
static constexpr size_t envelope_size = manifest_size + signature_size;
static const uint8_t envelope_magic[8] = {'F', 'Y', 'S', 'E', 'T', 'C', '1', 0};
static ESP8266WebServer *s_server = nullptr;
static char s_restart_token[33] = {};
static char s_ota_token[33] = {};
static UploadState s_upload_state = UploadState::Idle;
static uint8_t s_envelope[envelope_size];
static size_t s_envelope_used = 0;
static uint8_t s_image_prefix[4];
static size_t s_prefix_used = 0;
static uint32_t s_expected_image_size = 0;
static size_t s_received = 0;
static BearSSL::HashSHA256 s_image_hash;
static const __FlashStringHelper *s_upload_error = nullptr;
static auto s_upload_language = web_pages::Language::English;

static void generate_token(char (&token)[33]) {
    uint8_t bytes[16];
    static const char digits[] = "0123456789abcdef";
    ESP.random(bytes, sizeof(bytes));
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        token[2 * i] = digits[bytes[i] >> 4];
        token[2 * i + 1] = digits[bytes[i] & 15];
    }
}

static bool restart_is_allowed() {
    if (!s_restart_token[0] || s_server->arg("token") != s_restart_token) return false;
    const String origin = s_server->header("Origin");
    const String host = s_server->hostHeader();
    return origin.isEmpty() || origin == (String(F("http://")) + host) ||
           origin == (String(F("https://")) + host);
}

static bool ota_request_is_allowed() {
    return s_server->arg("token") == s_ota_token;
}

static size_t ota_capacity() {
    const size_t space = ESP.getFreeSketchSpace();
    return space > 4096 ? (space - 4096) & ~size_t(4095) : 0;
}

static void send_result(web_pages::Language locale, const __FlashStringHelper *title,
                        const String &message, int code) {
    String page;
    page += F("<h1>");
    page += title;
    page += F("</h1><p class=\"intro\">");
    page += message;
    page += UI_TEXT(locale,
        "</p><div class=\"actions\"><a class=\"button\" href=\"/\">Strona główna</a></div>",
        "</p><div class=\"actions\"><a class=\"button\" href=\"/\">Home</a></div>");
    web_pages::send(*s_server, locale, title, page, code);
}

void web_admin_append_controls(String &page, web_pages::Language locale) {
    page += F("<section id=\"ota\" class=\"card wide\" data-release=\"FYSETC_OTA_RELEASE["
              FYSETC_STRINGIFY(OTA_RELEASE) "]\">");
    page += UI_TEXT(locale, "<h2>Aktualizacja OTA</h2>", "<h2>OTA update</h2>");
    if (ota_configured) {
        page += UI_TEXT(locale,
            "<p class=\"muted\">Wybierz nowszy obraz podpisany kluczem tego adaptera.</p>"
            "<p class=\"muted\">Maksymalny rozmiar obrazu ",
            "<p class=\"muted\">Choose a newer firmware image signed with this adapter's key.</p>"
            "<p class=\"muted\">Maximum image size ");
        const size_t capacity = ota_capacity();
        page += static_cast<unsigned long>(capacity ? capacity - 1 : 0);
        page += F(" B.</p><form id=\"ota-upload\" method=\"post\" action=\"/admin/update?token=");
        page += s_ota_token;
        page += F("\" enctype=\"multipart/form-data\"><label for=\"firmware\">");
        page += UI_TEXT(locale, "Podpisany plik .bin", "Signed .bin file");
        page += F("</label><input id=\"firmware\" name=\"firmware\" type=\"file\" accept=\".bin\" required></form>");
    } else {
        page += UI_TEXT(locale, "<p class=\"muted\">OTA jest wyłączone. Zainstaluj firmware z kluczem publicznym OTA.</p>",
                                "<p class=\"muted\">OTA is disabled. Install firmware built with an OTA public key.</p>");
    }
    page += F("<div class=\"actions\">");
    if (ota_configured) {
        page += F("<button type=\"submit\" form=\"ota-upload\">");
        page += UI_TEXT(locale, "Wgraj i uruchom ponownie", "Upload and restart");
        page += F("</button>");
    }
    page += F("<form method=\"post\" action=\"/admin/restart\"><input type=\"hidden\" name=\"token\" value=\"");
    page += s_restart_token;
    page += F("\"><button class=\"secondary\">Restart</button></form></div></section>");
}

static void handle_admin() {
    const auto locale = web_pages::language(*s_server);
    String page(UI_TEXT(locale, "<h1>Zarządzanie</h1><p class=\"intro\">Aktualizacja i restart adaptera</p>",
                                "<h1>Administration</h1><p class=\"intro\">Update or restart the adapter</p>"));
    page.reserve(1550);
    web_admin_append_controls(page, locale);
    web_pages::send(*s_server, locale, UI_TEXT(locale, "Zarządzanie", "Administration"), page);
}

static void restart_adapter(web_pages::Language locale, const __FlashStringHelper *title) {
    s_restart_token[0] = '\0';
    send_result(locale, title, UI_TEXT(locale,
        "Adapter uruchamia się ponownie. Po chwili odśwież stronę statusu.",
        "The adapter is restarting. Refresh the status page in a moment."), 200);
    delay(400);
    ESP.restart();
}

static void handle_restart() {
    const auto locale = web_pages::language(*s_server);
    if (!restart_is_allowed()) {
        send_result(locale, UI_TEXT(locale, "Żądanie odrzucone", "Request rejected"),
            UI_TEXT(locale, "Wróć na stronę główną i ponownie wybierz Restart.",
                            "Return to the home page and select Restart again."), 403);
        return;
    }
    restart_adapter(locale, UI_TEXT(locale, "Restart adaptera", "Restart adapter"));
}

static void fail_upload(const __FlashStringHelper *message) {
    // Keep at least one byte unwritten until completion, so end(false) cancels
    // the staged transaction instead of scheduling a partially uploaded image.
    if (Update.isRunning()) Update.end(false);
    s_upload_state = UploadState::Failed;
    s_upload_error = message;
}

static uint32_t read_le32(const uint8_t *bytes) {
    return uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) |
           (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
}

static bool valid_signature() {
    if (!ota_configured) return false;
    BearSSL::PublicKey key(ota_public_key);
    if (!key.isRSA()) return false;
    BearSSL::HashSHA256 hash;
    hash.begin();
    hash.add(s_envelope, manifest_size);
    hash.end();
    BearSSL::SigningVerifier verifier(&key);
    return verifier.length() == signature_size &&
           verifier.verify(&hash, s_envelope + manifest_size, signature_size);
}

static bool begin_signed_update() {
    if (memcmp(s_envelope, envelope_magic, sizeof(envelope_magic)) != 0) {
        fail_upload(UI_TEXT(s_upload_language, "Brak nagłówka podpisanej aktualizacji.", "Signed update header is missing."));
        return false;
    }
    const uint32_t release = read_le32(s_envelope + 8);
    s_expected_image_size = read_le32(s_envelope + 12);
    if (release <= OTA_RELEASE) {
        fail_upload(UI_TEXT(s_upload_language, "Wymagany jest nowszy numer wydania firmware’u.", "This firmware must have a newer release number."));
        return false;
    }
    if (s_expected_image_size <= 4096 || s_expected_image_size >= ota_capacity()) {
        fail_upload(UI_TEXT(s_upload_language, "Nieprawidłowy rozmiar obrazu albo brak miejsca na OTA.", "Invalid image size or insufficient OTA space."));
        return false;
    }
    if (!valid_signature()) {
        fail_upload(UI_TEXT(s_upload_language, "Podpis aktualizacji nie jest prawidłowy.", "The update signature is invalid."));
        return false;
    }

    // The extra byte keeps end(false) from committing after an interrupted request.
    if (!Update.begin(s_expected_image_size + 1, U_FLASH)) {
        fail_upload(UI_TEXT(s_upload_language, "Nie można przygotować pamięci flash do aktualizacji.", "Could not prepare flash memory for the update."));
        return false;
    }
    s_image_hash.begin();
    return true;
}

static bool write_image_bytes(uint8_t *data, size_t size) {
    if (!size) return true;
    if (size > s_expected_image_size - s_received) {
        fail_upload(UI_TEXT(s_upload_language, "Plik zawiera więcej danych niż podpisany obraz.", "The file contains more data than the signed image."));
        return false;
    }
    if (Update.write(data, size) != size) {
        Serial.println(Update.getErrorString());
        fail_upload(UI_TEXT(s_upload_language, "Nie udało się zapisać obrazu w pamięci flash.", "Could not write the image to flash memory."));
        return false;
    }
    s_image_hash.add(data, size);
    s_received += size;
    return true;
}

static void receive_signed_bytes(uint8_t *data, size_t size) {
    if (s_envelope_used < envelope_size) {
        const size_t take = std::min(size, envelope_size - s_envelope_used);
        memcpy(s_envelope + s_envelope_used, data, take);
        s_envelope_used += take;
        if (s_envelope_used < envelope_size || !begin_signed_update()) return;
        data += take;
        size -= take;
    }

    if (s_prefix_used < sizeof(s_image_prefix)) {
        const size_t take = std::min(size, sizeof(s_image_prefix) - s_prefix_used);
        memcpy(s_image_prefix + s_prefix_used, data, take);
        s_prefix_used += take;
        if (s_prefix_used < sizeof(s_image_prefix)) return;
        if (s_image_prefix[0] != 0xE9 || s_image_prefix[2] != 2 || (s_image_prefix[3] & 0xF0) != 0x30) {
            fail_upload(UI_TEXT(s_upload_language, "Wymagany jest obraz ESP8285 w formacie DIO dla pamięci 2 MB.",
                                                   "An ESP8285 DIO image for a 2 MB flash chip is required."));
            return;
        }
        if (!write_image_bytes(s_image_prefix, sizeof(s_image_prefix))) return;
        data += take;
        size -= take;
    }
    write_image_bytes(data, size);
}

static void handle_upload() {
    HTTPUpload &upload = s_server->upload();
    switch (upload.status) {
        case UPLOAD_FILE_START:
            s_upload_language = web_pages::language(*s_server);
            if (s_upload_state != UploadState::Idle || !ota_request_is_allowed()) {
                fail_upload(UI_TEXT(s_upload_language, "Odśwież panel i wybierz pojedynczy podpisany plik.",
                                                       "Refresh the page and select one signed file."));
                return;
            }
            s_envelope_used = 0;
            s_prefix_used = 0;
            s_expected_image_size = 0;
            s_received = 0;
            s_upload_state = UploadState::Receiving;
            break;
        case UPLOAD_FILE_WRITE:
            if (s_upload_state != UploadState::Receiving || upload.currentSize == 0) return;
            receive_signed_bytes(upload.buf, upload.currentSize);
            break;
        case UPLOAD_FILE_END:
            if (s_upload_state != UploadState::Receiving) return;
            if (!Update.isRunning() || s_received != s_expected_image_size ||
                upload.totalSize != envelope_size + s_received) {
                fail_upload(UI_TEXT(s_upload_language, "Odebrano niekompletny obraz firmware’u.", "The firmware image was incomplete."));
                return;
            }
            s_image_hash.end();
            if (memcmp(s_image_hash.hash(), s_envelope + 16, 32) != 0) {
                fail_upload(UI_TEXT(s_upload_language, "Zawartość pliku nie zgadza się z podpisaną aktualizacją.",
                                                       "The file contents do not match the signed update."));
                return;
            }
            s_upload_state = UploadState::Ready;
            break;
        case UPLOAD_FILE_ABORTED:
            fail_upload(UI_TEXT(s_upload_language, "Przesyłanie obrazu zostało przerwane.", "The upload was interrupted."));
            s_upload_state = UploadState::Idle;
            break;
    }
}

static void handle_update() {
    const auto locale = web_pages::language(*s_server);
    const auto failed = UI_TEXT(locale, "Aktualizacja nieudana", "Update failed");
    if (!ota_configured) {
        send_result(locale, failed, UI_TEXT(locale, "W firmware brakuje klucza publicznego OTA.",
                                                    "An OTA public key was not included in this firmware."), 503);
    } else if (!ota_request_is_allowed()) {
        fail_upload(UI_TEXT(locale, "Odśwież panel aktualizacji i ponownie wybierz plik.",
                                    "Refresh the update page and choose the file again."));
        send_result(locale, UI_TEXT(locale, "Żądanie odrzucone", "Request rejected"), s_upload_error, 403);
    } else if (s_upload_state != UploadState::Ready) {
        fail_upload(s_upload_state == UploadState::Failed ? s_upload_error :
                    UI_TEXT(locale, "Wybierz podpisany plik .bin.", "Choose a signed .bin file."));
        send_result(locale, failed, s_upload_error, 400);
    } else if (!Update.end(true)) {
        Serial.println(Update.getErrorString());
        send_result(locale, failed, UI_TEXT(locale, "Kontrola obrazu OTA nie powiodła się.", "OTA image verification failed."), 500);
    } else {
        restart_adapter(locale, UI_TEXT(locale, "Aktualizacja przyjęta", "Update accepted"));
    }
    s_upload_state = UploadState::Idle;
}

void web_admin_init(ESP8266WebServer &server) {
    s_server = &server;
    generate_token(s_restart_token);
    generate_token(s_ota_token);
    server.on("/admin", HTTP_GET, handle_admin);
    server.on("/admin/restart", HTTP_POST, handle_restart);
    server.on("/admin/update", HTTP_POST, handle_update, handle_upload);
}
