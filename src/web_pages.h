#pragma once

#include <ESP8266WebServer.h>

#define UI_TEXT(locale, polish, english) ((locale) == web_pages::Language::Polish ? F(polish) : F(english))

namespace web_pages {

enum class Language { English, Polish };

inline Language language(const ESP8266WebServer &server) {
    const String preferences = server.header("Accept-Language");
    Language result = Language::English;
    float best_quality = 0;
    for (unsigned int start = 0; start < preferences.length();) {
        int comma = preferences.indexOf(',', start);
        if (comma < 0) comma = preferences.length();
        String item = preferences.substring(start, comma);
        start = comma + 1;
        const int separator = item.indexOf(';');
        String tag = separator < 0 ? item : item.substring(0, separator);
        tag.trim();
        tag.toLowerCase();
        const bool polish = tag == "pl" || tag.startsWith("pl-");
        if (!polish && tag != "en" && !tag.startsWith("en-")) continue;
        float quality = 1;
        if (separator >= 0) {
            String parameter = item.substring(separator + 1);
            parameter.trim();
            if (parameter.startsWith("q=")) quality = parameter.substring(2).toFloat();
        }
        if (quality > best_quality && quality <= 1) {
            best_quality = quality;
            result = polish ? Language::Polish : Language::English;
        }
    }
    return result;
}

inline void localized_headers(ESP8266WebServer &server, Language locale) {
    server.sendHeader("Content-Language", locale == Language::Polish ? "pl" : "en");
    server.sendHeader("Vary", "Accept-Language");
    server.sendHeader("Cache-Control", "no-store");
}

inline String document_start(Language locale, const __FlashStringHelper *title) {
    String page;
    page += UI_TEXT(locale, "<!doctype html><html lang=\"pl\">", "<!doctype html><html lang=\"en\">");
    page += F("<meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
              "<link rel=\"stylesheet\" href=\"/ui.css\"><title>");
    page += title;
    page += F(" | FYSETC</title>");
    return page;
}

static const char styles[] PROGMEM = R"CSS(
:root{color-scheme:dark;--bg:#111817;--panel:#1b2826;--line:#354845;--text:#f0f8f6;--muted:#b3cbc5;--mint:#9aefcc;--warn:#ffd28a;--error:#ffb5a8;font:16px/1.5 system-ui,sans-serif}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--text)}
.wrap{width:min(54rem,100%);margin:auto;padding:0 clamp(1rem,5vw,3rem)}
header{border-bottom:1px solid var(--line);background:#15201e}
header .wrap{width:100%;padding-inline:clamp(1rem,3vw,2rem);min-height:4rem;display:flex;align-items:center;justify-content:space-between;gap:.75rem;flex-wrap:wrap}
.brand{font-weight:750;letter-spacing:-.02em;color:var(--text)}.header-label{font-weight:650;color:var(--muted);text-align:right}
a{color:var(--mint);text-underline-offset:.2em}a:focus-visible,button:focus-visible,input:focus-visible{outline:2px solid var(--mint);outline-offset:3px}
main{padding-top:2.5rem!important;padding-bottom:3rem!important}h1,h2,p{margin:0}h1{font-size:clamp(2rem,7vw,3.2rem);line-height:1;letter-spacing:-.05em}h2{font-size:.95rem}p+ p{margin-top:.8rem}
.intro{margin:.75rem 0 1.5rem;color:var(--muted)}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,16rem),1fr));gap:.9rem}
.card{background:var(--panel);border:1px solid var(--line);border-radius:1rem;padding:1.15rem;min-width:0}
.error{color:var(--error)}
.muted{color:var(--muted)}code{font:0.88em ui-monospace,monospace;overflow-wrap:anywhere}dl{margin:.4rem 0 0}
dl div{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1.3fr);gap:.6rem;padding:.45rem 0;border-bottom:1px solid var(--line)}dl div:last-child{border-bottom:0}dt{color:var(--muted)}dd{margin:0;overflow-wrap:anywhere}
.actions{display:flex;gap:.65rem;flex-wrap:wrap;margin-top:1.1rem}.button,button{background:var(--mint);color:#142421;border:1px solid var(--mint);padding:.52rem .9rem;border-radius:.5rem;font:inherit;font-weight:650;text-decoration:none;cursor:pointer}
.secondary{background:transparent;color:var(--mint)}.wide{margin-top:.9rem}form{margin-top:.8rem}input[type=file]{font:inherit;width:100%;margin:.5rem 0 .9rem}
.actions form{margin:0}
.file-panel{padding:.45rem}.file-frame{display:block;width:100%;height:clamp(16rem,48vh,28rem);border:1px solid var(--line);border-radius:.7rem;background:var(--bg)}
.files{padding:.85rem}.file-heading{display:flex;align-items:baseline;justify-content:space-between;gap:.8rem;margin-bottom:.75rem}
.file-meta{text-align:right;color:var(--muted);font-size:.875rem}.file-path{overflow-wrap:anywhere;margin-bottom:.55rem}
.file-list{list-style:none;padding:0;margin:0}.file-list li{display:flex;gap:.75rem;align-items:baseline;justify-content:space-between;border-top:1px solid var(--line);padding:.55rem .1rem}
.file-list a{min-width:0;overflow-wrap:anywhere}.file-list small{white-space:nowrap;color:var(--muted)}
)CSS";

inline void send(ESP8266WebServer &server, Language locale, const __FlashStringHelper *title,
                 const String &content, int code = 200, bool with_browser = false) {
    String page = document_start(locale, title);
    page.reserve(content.length() + 560);
    page += F("<body><header><div class=\"wrap\"><a class=\"brand\" href=\"/\">FYSETC SD WiFi</a>"
              "<span class=\"header-label\">");
    page += UI_TEXT(locale, "Serwer plików SD", "SD File Server");
    page += F("</span></div></header><main class=\"wrap\">");
    page += content;
    page += F("</main></body></html>");
    localized_headers(server, locale);
    server.sendHeader("Referrer-Policy", "no-referrer");
    server.sendHeader("Content-Security-Policy", with_browser
        ? "default-src 'none'; style-src 'self'; form-action 'self'; frame-src 'self'; frame-ancestors 'none'; base-uri 'none'"
        : "default-src 'none'; style-src 'self'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'");
    server.send(code, "text/html; charset=utf-8", page);
}

}  // namespace web_pages
