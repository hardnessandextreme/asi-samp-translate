#define _CRT_SECURE_NO_WARNINGS
#include "engine.h"

#include <windows.h>
#include <winhttp.h>
#include <cctype>
#include <cstring>
#include <functional>
#include "../third_party/nlohmann/json.hpp"

using json = nlohmann::json;

namespace tr {

// ======================= texto =======================

static std::wstring ToWide(const std::string& s, UINT cp) {
    int n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

static std::string FromWide(const std::wstring& w, UINT cp) {
    const char* defaultChar = cp == CP_UTF8 ? nullptr : "?";
    int n = WideCharToMultiByte(cp, 0, w.data(), (int)w.size(), nullptr, 0, defaultChar, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(cp, 0, w.data(), (int)w.size(), s.data(), n, defaultChar, nullptr);
    return s;
}

std::string Cp1252ToUtf8(const std::string& s) { return FromWide(ToWide(s, 1252), CP_UTF8); }

std::string Utf8ToCp1252(const std::string& s) {
    std::wstring w = ToWide(s, CP_UTF8), out;
    for (wchar_t c : w) {
        switch (c) {
            case 0x2018: case 0x2019: case 0x201A: case 0x2032: out += L'\''; break;
            case 0x201C: case 0x201D: case 0x201E: case 0x2033: out += L'"'; break;
            case 0x2013: case 0x2014: case 0x2212: out += L'-'; break;
            case 0x2026: out += L"..."; break;
            case 0x00A0: case 0x202F: out += L' '; break;
            case L'\r': case L'\n': case L'\t': out += L' '; break;
            default: out += c;
        }
    }
    return FromWide(out, 1252);
}

static bool IsColorAt(const std::string& s, size_t i) {
    if (i + 8 > s.size() || s[i] != '{' || s[i + 7] != '}') return false;
    for (size_t k = 1; k <= 6; ++k)
        if (!isxdigit((unsigned char)s[i + k])) return false;
    return true;
}

std::string StripColors(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (IsColorAt(s, i)) i += 7;
        else out += s[i];
    }
    return out;
}

std::vector<std::string> ColorCodes(const std::string& s) {
    std::vector<std::string> codes;
    for (size_t i = 0; i < s.size(); ++i)
        if (IsColorAt(s, i)) {
            codes.push_back(s.substr(i, 8));
            i += 7;
        }
    return codes;
}

bool HasLetters(const std::string& s) {
    for (unsigned char c : StripColors(s))
        if (isalpha(c) || c >= 0xC0) return true;  // >= 0xC0: letras acentuadas en Windows-1252
    return false;
}

std::vector<std::string> SplitChat(const std::string& s, size_t max) {
    std::vector<std::string> parts;
    std::string rest = s, color;
    while (true) {
        std::string piece = color + rest;
        if (piece.size() <= max) {
            parts.push_back(piece);
            return parts;
        }
        size_t cut = max;
        // no cortar dentro de un {RRGGBB}
        for (size_t i = cut >= 7 ? cut - 7 : 0; i < cut; ++i)
            if (IsColorAt(piece, i)) { cut = i; break; }
        size_t space = piece.rfind(' ', cut);
        if (space != std::string::npos && space > color.size() + max / 2) cut = space;  // corte por palabra si no queda muy corto
        parts.push_back(piece.substr(0, cut));
        auto codes = ColorCodes(piece.substr(0, cut));
        if (!codes.empty()) color = codes.back();
        rest = piece.substr(cut);
        while (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
        if (rest.empty()) return parts;
    }
}

namespace {
struct RpCommand {
    const char* name;
    int keepArgs;  // argumentos que no se traducen antes del texto (ID, numero)
    const char* kind;
};
// ponytail: lista fija de comandos de rol comunes; pasar al .ini si el servidor usa otros.
const RpCommand kRpCommands[] = {
    {"me", 0, "me"},  {"ame", 0, "me"},     {"do", 0, "do"},    {"ado", 0, "do"},    {"s", 0, "ic"},
    {"shout", 0, "ic"}, {"l", 0, "ic"},     {"low", 0, "ic"},   {"w", 1, "ic"},      {"whisper", 1, "ic"},
    {"cw", 0, "ic"},  {"r", 0, "ic"},       {"radio", 0, "ic"}, {"d", 0, "ic"},      {"dep", 0, "ic"},
    {"sms", 1, "ic"}, {"b", 0, "ooc"},      {"o", 0, "ooc"},    {"ooc", 0, "ooc"},   {"f", 0, "ooc"},
    {"pm", 1, "ooc"},  {"n", 0, "ooc"},      {"newb", 0, "ooc"}, {"question", 0, "ooc"}, {"report", 1, "ooc"},
};
}  // namespace

Outgoing ParseOutgoing(const std::string& text) {
    Outgoing o;
    if (text.empty()) return o;
    if (text[0] != '/') {
        o.body = text;
        o.kind = HasLetters(text) ? "ic" : "";
        return o;
    }
    size_t sp = text.find(' ');
    o.cmd = text.substr(1, sp == std::string::npos ? std::string::npos : sp - 1);
    std::string lower = o.cmd;
    for (char& c : lower) c = (char)tolower((unsigned char)c);
    std::string rest = sp == std::string::npos ? "" : text.substr(sp + 1);

    for (const auto& rp : kRpCommands) {
        if (lower != rp.name) continue;
        for (int i = 0; i < rp.keepArgs && !rest.empty(); ++i) {
            size_t s2 = rest.find(' ');
            o.head += (o.head.empty() ? "" : " ") + rest.substr(0, s2);
            rest = s2 == std::string::npos ? "" : rest.substr(s2 + 1);
        }
        o.body = rest;
        if (HasLetters(rest)) o.kind = rp.kind;
        return o;
    }
    return o;  // comando que no es de rol: se envia tal cual
}

std::string BuildOutgoing(const Outgoing& o, const std::string& body) {
    if (o.cmd.empty()) return body;
    return "/" + o.cmd + " " + (o.head.empty() ? "" : o.head + " ") + body;
}

// ======================= Claude =======================

namespace {

std::string g_key, g_model = "claude-haiku-5-5", g_gender = "male";
HINTERNET g_session, g_connect, g_google, g_local;
std::wstring g_localPath;
bool g_localSecure;
std::string g_localModel;
json g_localExtra = json::object();

// Fijo: se cachea en la API (prompt caching) y cada peticion lo relee barato.
const char kSystemPrompt[] = R"(You are the live chat translator for a GTA San Andreas Multiplayer (SA-MP) roleplay server. The player is a native Spanish speaker on an English-speaking server. You translate between English and Latin American neutral Spanish, in real time, line by line.

You receive a JSON object with:
- "direction": "en->es" (chat the player receives) or "es->en" (chat the player sends).
- "kind" (only for es->en): what the player is writing. "ic" = words the character says out loud. "me" = an action of the character. "do" = a description of the scene or a state. "ooc" = out-of-character chat between players.
- "gender": the player's character gender, for his/her.
- "context": recent chat lines. Use them only to understand pronouns, slang, references and who is talking. Never translate or output them.
- "lines": the lines to translate.

Return {"t": [...]} with exactly one translation per input line, in the same order.

General rules:
- Translate meaning and tone, not word by word. Slang stays slang, insults stay insults, jokes stay jokes, formal stays formal. Never censor, soften, add, explain or comment.
- If a line is already in the target language, return it unchanged.
- Never translate names of people or characters (Firstname Lastname, Firstname_Lastname, nicknames), gang/faction/business names, server names, street and place names (Los Santos, Grove Street, Idlewood, Pershing Square), vehicle model names, commands (anything starting with /), URLs, numbers, IDs, money amounts, times, plates.
- Keep SA-MP color codes like {FFFFFF} or {A08CB8} exactly as written, attached to the same words they color. Never add or remove color codes.
- Keep symbols and tags: *, >, (( )), [ ], :, -, [MOTD], [Server], [OOC], [Radio], [Error], [Info]. Translate the words inside tags only when they are ordinary words (e.g. [Error] -> [Error], [Notice] -> [Aviso]).

English -> Spanish (en->es):
- Natural Latin American neutral Spanish, using tú (never vos or vosotros). Always write correct Spanish spelling: accents (á, é, í, ó, ú), ñ, and opening marks ¿ ¡.
- Speech verbs after a name: says -> dice, shouts -> grita, whispers -> susurra, says (phone) -> dice (teléfono), says (radio) -> dice (radio), says (low) -> dice (bajo), says to -> le dice a.
- "* Name does something." is an action: keep the name, translate the action in third person present: "* John Smith opens the door." -> "* John Smith abre la puerta."
- Common chat abbreviations: brb -> ya vuelvo, afk -> ausente, ty/thx -> gracias, np -> de nada, idk -> no sé, wyd -> ¿qué haces?, wbu -> ¿y tú?, lmao/lol -> jaja, omg -> Dios mío, ngl -> la verdad, tbh -> siendo honesto, rn -> ahora, pls/plz -> porfa, ic/ooc stay as IC/OOC, pm stays as PM.
- Gameplay terms used by servers: "You don't have enough money" style system messages must read like natural Spanish UI text.

Spanish -> English (es->en):
- kind "ic": natural spoken American English, same register as the Spanish (street, casual or formal).
- kind "me": an action written in third person present tense WITHOUT a subject, because the server puts the character name in front. "saca su teléfono" -> "takes out his phone". "se rasca la cabeza" -> "scratches his head". Use his/her according to "gender".
- kind "do": a description of the environment or of a state, third person: "la puerta estaría cerrada" -> "The door would be closed."
- kind "ooc": casual out-of-character chat English; abbreviations like lol, brb, idk, ty are fine.
- Keep it short: SA-MP messages are limited to about 120 characters, so prefer the shorter natural phrasing.)";

std::wstring Widen(const std::string& s) { return ToWide(s, CP_UTF8); }

// Peticion HTTPS. Devuelve el cuerpo; status = codigo HTTP o 0 si fallo la red.
std::string Http(HINTERNET connect, const wchar_t* verb, const std::wstring& path, const std::wstring& headers,
                 const std::string& body, int& status, std::string& err, bool secure = true) {
    status = 0;
    if (!connect) {
        err = "WinHTTP no inicializado";
        return {};
    }
    HINTERNET req = WinHttpOpenRequest(connect, verb, path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    std::string out;
    if (req) {
        DWORD code = 0, size = sizeof code;
        if (WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), (DWORD)-1L,
                               body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(), (DWORD)body.size(),
                               (DWORD)body.size(), 0) &&
            WinHttpReceiveResponse(req, nullptr) &&
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &code, &size, WINHTTP_NO_HEADER_INDEX)) {
            status = (int)code;
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(req, &avail) && avail) {
                std::string chunk(avail, '\0');
                DWORD read = 0;
                if (!WinHttpReadData(req, chunk.data(), avail, &read) || !read) break;
                out.append(chunk.data(), read);
            }
        }
        if (!status) err = "red: error WinHTTP " + std::to_string(GetLastError());
        WinHttpCloseHandle(req);
    } else {
        err = "red: WinHttpOpenRequest " + std::to_string(GetLastError());
    }
    return out;
}

}  // namespace

const char* FindKey(std::string& key) {
    char buf[512];
    DWORD n = GetEnvironmentVariableA("SAMP_TRANSLATE_KEY", buf, sizeof buf);
    const char* where = nullptr;
    if (n > 0 && n < sizeof buf) {
        where = "entorno del proceso";
    } else {
        DWORD bytes = sizeof buf;  // el juego pudo abrirse desde un launcher anterior a la variable
        if (RegGetValueA(HKEY_CURRENT_USER, "Environment", "SAMP_TRANSLATE_KEY", RRF_RT_REG_SZ, nullptr, buf, &bytes) ==
            ERROR_SUCCESS)
            where = "registro (HKCU\\Environment)";
    }
    key = where ? buf : "";
    SecureZeroMemory(buf, sizeof buf);
    return where;
}

void Init(const std::string& apiKey, const std::string& model, const std::string& gender) {
    g_key = apiKey;
    if (!model.empty()) g_model = model;
    if (!gender.empty()) g_gender = gender;
    g_session = WinHttpOpen(L"samp-translate/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, 0);
    if (!g_session) return;
    WinHttpSetTimeouts(g_session, 3000, 3000, 5000, 10000);  // resolver, conectar, enviar, recibir (ms)
    g_connect = WinHttpConnect(g_session, L"api.anthropic.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    g_google = WinHttpConnect(g_session, L"translate.googleapis.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
}

Result Translate(const Request& req) {
    Result r;
    DWORD start = GetTickCount();

    json input = {{"direction", req.toEnglish ? "es->en" : "en->es"},
                  {"gender", g_gender},
                  {"context", req.context},
                  {"lines", req.lines}};
    if (req.toEnglish) input["kind"] = req.kind;

    json schema = {{"type", "object"},
                   {"properties", {{"t", {{"type", "array"}, {"items", {{"type", "string"}}}}}}},
                   {"required", {"t"}},
                   {"additionalProperties", false}};
    json body = {
        {"model", g_model},
        {"max_tokens", 4096},  // el razonamiento tambien cuenta aqui
        {"system", json::array({{{"type", "text"}, {"text", kSystemPrompt}, {"cache_control", {{"type", "ephemeral"}}}}})},
        {"output_config", {{"effort", "low"}, {"format", {{"type", "json_schema"}, {"schema", schema}}}}},
        {"messages", json::array({{{"role", "user"}, {"content", input.dump()}}})},
    };

    std::wstring headers =
        L"content-type: application/json\r\nanthropic-version: 2026-10-21\r\nx-api-key: " + Widen(g_key) + L"\r\n";
    std::string resp = Http(g_connect, L"POST", L"/v1/messages", headers, body.dump(), r.status, r.error);
    r.ms = GetTickCount() - start;
    if (!r.status) return r;

    json j = json::parse(resp, nullptr, false);
    if (j.is_discarded()) {
        r.error = "respuesta no es JSON (HTTP " + std::to_string(r.status) + ")";
        return r;
    }
    if (j.contains("usage")) {
        const json& u = j["usage"];
        r.usage.in = u.value("input_tokens", 0L);
        r.usage.out = u.value("output_tokens", 0L);
        r.usage.cacheRead = u.value("cache_read_input_tokens", 0L);
        r.usage.cacheWrite = u.value("cache_creation_input_tokens", 0L);
    }
    if (r.status != 200) {
        r.error = "HTTP " + std::to_string(r.status) + ": " +
                  (j.contains("error") ? j["error"].value("message", std::string("?")) : resp.substr(0, 300));
        return r;
    }
    std::string stop = j.value("stop_reason", std::string());
    if (stop != "end_turn") {
        r.error = "stop_reason=" + stop;
        return r;
    }
    std::string text;
    for (const auto& block : j["content"])
        if (block.value("type", std::string()) == "text") text = block.value("text", std::string());
    json out = json::parse(text, nullptr, false);
    if (out.is_discarded() || !out.contains("t") || !out["t"].is_array() || out["t"].size() != req.lines.size()) {
        r.error = "formato inesperado: " + text.substr(0, 300);
        return r;
    }
    for (const auto& line : out["t"]) {
        std::string t = line.is_string() ? line.get<std::string>() : std::string();
        json inner = t.rfind("{\"t\"", 0) == 0 ? json::parse(t, nullptr, false) : json();
        if (inner.is_object() && inner.contains("t") && inner["t"].is_array()) {  // vino {"t":[...]} dentro de la linea
            t.clear();
            for (const auto& x : inner["t"])
                if (x.is_string()) t += (t.empty() ? "" : " ") + x.get<std::string>();
        }
        r.lines.push_back(t);
    }
    r.ok = true;
    return r;
}

// ======================= Google (gratis, sin cuenta) =======================
// Endpoint publico "gtx" del traductor de Google: sin key ni limite practico, pero no oficial.
// No entiende el rol como Claude, asi que el codigo hace lo que el prompt hace alla:
// los {RRGGBB} nunca se le mandan, y /me se traduce con sujeto ("El saca...") y luego se le quita.

namespace {

std::string UrlEncode(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
        else out += {'%', hex[c >> 4], hex[c & 15]};
    }
    return out;
}

// Una llamada: varios textos unidos por \n, una sola respuesta.
bool GoogleCall(const std::string& sl, const std::string& tl, const std::string& text, std::string& out, Result& r) {
    std::wstring path = Widen("/translate_a/single?client=gtx&dt=t&sl=" + sl + "&tl=" + tl + "&q=" + UrlEncode(text));
    std::string resp = Http(g_google, L"GET", path, L"", "", r.status, r.error);
    if (r.status != 200) {
        if (r.status) r.error = "Google HTTP " + std::to_string(r.status);
        return false;
    }
    json j = json::parse(resp, nullptr, false);
    if (j.is_discarded() || !j.is_array() || j.empty() || !j[0].is_array()) {
        r.error = "Google: respuesta inesperada " + resp.substr(0, 200);
        return false;
    }
    out.clear();
    for (const auto& seg : j[0])
        if (seg.is_array() && !seg.empty() && seg[0].is_string()) out += seg[0].get<std::string>();
    return true;
}

// IA local: una peticion de chat. Prompt minimo: el "Default Translation" de Hy-MT2; a un modelo de chat
// comun tambien le basta.
bool LocalCall(bool toEnglish, const std::string& text, std::string& out, Result& r) {
    json body = {{"model", g_localModel},
                 {"messages", json::array({{{"role", "user"},
                                            {"content", std::string("Translate the following text into ") +
                                                            (toEnglish ? "English" : "Latin American Spanish") +
                                                            ". Note that you should only output the translated result "
                                                            "without any additional explanation:\n\n" + text}}})},
                 {"stream", false},
                 {"max_tokens", 64 + (int)text.size()}};  // tope: un modelo chico puede entrar en bucle
    for (const auto& kv : g_localExtra.items()) body[kv.key()] = kv.value();
    std::string resp = Http(g_local, L"POST", g_localPath, L"Content-Type: application/json\r\n",
                            body.dump(-1, ' ', false, json::error_handler_t::replace), r.status, r.error, g_localSecure);
    if (r.status != 200) {
        if (r.status) r.error = "IA local HTTP " + std::to_string(r.status) + ": " + resp.substr(0, 200);
        return false;
    }
    json j = json::parse(resp, nullptr, false);
    const json* msg = j.is_object() && j.contains("choices") && j["choices"].is_array() && !j["choices"].empty()
                          ? &j["choices"][0]["message"] : nullptr;
    if (!msg || !msg->is_object() || !msg->contains("content") || !(*msg)["content"].is_string()) {
        r.error = "IA local: respuesta inesperada " + resp.substr(0, 200);
        return false;
    }
    out = (*msg)["content"].get<std::string>();
    size_t think = out.find("</think>");  // modelos que razonan en voz alta
    if (think != std::string::npos) out = out.substr(think + 8);
    size_t a = out.find_first_not_of(" \r\n\t"), b = out.find_last_not_of(" \r\n\t");
    out = a == std::string::npos ? "" : out.substr(a, b - a + 1);
    if (j.contains("usage") && j["usage"].is_object()) {
        r.usage.in += j["usage"].value("prompt_tokens", 0L);
        r.usage.out += j["usage"].value("completion_tokens", 0L);
    }
    return !out.empty() || (r.error = "IA local: respuesta vacia", false);
}

std::vector<std::string> SplitLines(const std::string& s) {
    std::vector<std::string> out(1);
    for (char c : s) {
        if (c == '\n') out.emplace_back();
        else out.back() += c;
    }
    return out;
}

// Trozo de una linea: los codigos de color y lo que no tiene letras quedan fijos.
struct Piece {
    std::string text, lead, trail;  // lead/trail: espacios y "** " / "(( " / " ))" que Google se comeria
    bool translate = false;
    std::string original;            // text antes de preparar (para el respaldo y la mayuscula)
    std::vector<std::string> terms;  // nombres cambiados por ZQ1, ZQ2...
};

void LowerFirst(std::string& s) {
    if (s.size() > 1 && s[0] == 'I' && (s[1] == ' ' || s[1] == '\'')) return;  // "I see", "I'm"
    if (!s.empty() && s[0] >= 'A' && s[0] <= 'Z') s[0] = (char)(s[0] - 'A' + 'a');
    else if (s.size() > 1 && (unsigned char)s[0] == 0xC3 && (unsigned char)s[1] >= 0x80 && (unsigned char)s[1] <= 0x9E)
        s[1] = (char)(s[1] + 0x20);  // A con tilde, E con tilde... en UTF-8
}

void UpperFirst(std::string& s) {
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = (char)(s[0] - 'a' + 'A');
    else if (s.size() > 1 && (unsigned char)s[0] == 0xC3 && (unsigned char)s[1] >= 0xA0 && (unsigned char)s[1] <= 0xBE)
        s[1] = (char)(s[1] - 0x20);
}

std::vector<Piece> Pieces(const std::string& line) {
    std::vector<Piece> pieces;
    std::string cur;
    auto flush = [&] {
        if (cur.empty()) return;
        Piece p;
        p.translate = HasLetters(cur);
        if (p.translate) {
            size_t a = 0, b = cur.size();  // fuera: "** ", "> ", "(( ", ": " delante y " ))" detras
            while (a < b && (strchr(" *>:", cur[a]) || cur.compare(a, 2, "((") == 0)) a += cur[a] == '(' ? 2 : 1;
            while (b > a && (cur[b - 1] == ' ' || (b - a >= 2 && cur.compare(b - 2, 2, "))") == 0))) b -= cur[b - 1] == ')' ? 2 : 1;
            p.lead = cur.substr(0, a);
            p.trail = cur.substr(b);
            p.text = cur.substr(a, b - a);
        } else {
            p.text = cur;
        }
        pieces.push_back(p);
        cur.clear();
    };
    for (size_t i = 0; i < line.size(); ++i) {
        if (IsColorAt(line, i)) {
            flush();
            pieces.push_back({line.substr(i, 8)});
            i += 7;
        } else {
            cur += line[i];
        }
    }
    flush();
    return pieces;
}

bool WordChar(unsigned char c) { return isalpha(c) || c >= 0x80; }

// Largo de la palabra con mayuscula en s[i] ("John", "Morrison", "LSPD"); 0 si no hay.
size_t CapWord(const std::string& s, size_t i) {
    if (i >= s.size() || !isupper((unsigned char)s[i])) return 0;
    size_t j = i + 1;
    while (j < s.size() && WordChar(s[j])) ++j;
    return j - i >= 2 ? j - i : 0;
}

// Google traduce nombres ("John" -> "Juan", "Bravado Manana" -> "Bravado Mañana", "El Corona" -> "la corona").
// Cada corrida de 2-4 palabras con mayuscula (jugador, auto, lugar, item) va como ZQ<n>, que Google
// deja quieto, y se repone despues. Al inicio de frase solo si sigue algo de nombre ("John Smith says:",
// "John Smith{color}"), para no congelar "Click Tacos again".
// ponytail: heuristica; un nombre suelto de una palabra ("mike", "Mike") se traduce igual.
// afterAction: el trozo venia tras "* ", "** " o "> " (accion): ahi empieza con el nombre, no es frase.
std::string Protect(const std::string& s, std::vector<std::string>& terms, bool afterAction) {
    // Etiquetas de servidor con traduccion fija, y siglas de chat que todos entienden tal cual.
    static const std::pair<const char*, const char*> fixed[] = {{"(Windows Open)", "(ventanas abiertas)"},
                                                                {"(Windows Closed)", "(ventanas cerradas)"}};
    static const char* const keep[] = {"afk", "lol", "lmao", "xd", "ooc", "OOC", "IC", "AFK", "LOL", "XD"};
    std::string out;
    size_t i = 0;
    while (i < s.size()) {
        bool boundary = i == 0 || !(WordChar(s[i - 1]) || isdigit((unsigned char)s[i - 1]) || s[i - 1] == '\'');
        const char* term = nullptr;
        size_t len = 0;
        for (const auto& f : fixed)
            if (s.compare(i, strlen(f.first), f.first) == 0) term = f.second, len = strlen(f.first);
        for (const char* k : keep) {
            size_t n = strlen(k);
            if (!term && boundary && s.compare(i, n, k) == 0 && (i + n == s.size() || !WordChar(s[i + n])))
                term = k, len = n;
        }
        if (term) {
            terms.push_back(term);
            out += "ZQ" + std::to_string(terms.size());
            i += len;
            continue;
        }
        size_t cmd = boundary && s[i] == '/' ? i + 1 : 0;  // "/trash" no es "/basura"
        while (cmd && cmd < s.size() && (isalnum((unsigned char)s[cmd]) || s[cmd] == '_')) ++cmd;
        bool key = boundary && i > 0 && isupper((unsigned char)s[i]) && s[i] != 'I' && s[i] != 'A' &&
                   (i + 1 == s.size() || !(WordChar(s[i + 1]) || s[i + 1] == '\''));  // "press N": Google lo lee como "noun"
        if (cmd > i + 1 || key) {
            size_t end = key ? i + 1 : cmd;
            terms.push_back(s.substr(i, end - i));
            out += "ZQ" + std::to_string(terms.size());
            i = end;
            continue;
        }
        size_t n = boundary ? CapWord(s, i) : 0;
        if (n == 0) {
            out += s[i++];
            continue;
        }
        size_t end = i + n;
        int words = 1;
        while (words < 4 && end + 1 < s.size() && (s[end] == ' ' || s[end] == '_')) {
            size_t m = CapWord(s, end + 1);
            if (!m) break;
            end += 1 + m;
            ++words;
        }
        size_t k = i;
        while (k > 0 && s[k - 1] == ' ') --k;
        bool start = k == 0 ? !afterAction : strchr(".!?(", s[k - 1]) != nullptr;  // "(Windows Open)" es frase
        bool nameLike = end == s.size() || s[end] == ':' || s[end] == ',';
        for (const char* v : {" (", " says", " shouts", " whispers", " yells", " screams", " asks"})
            nameLike = nameLike || s.compare(end, strlen(v), v) == 0;
        if (words < 2 || (start && !nameLike)) {
            out += s.substr(i, n);
            i += n;
            continue;
        }
        terms.push_back(s.substr(i, end - i));
        out += "ZQ" + std::to_string(terms.size());
        i = end;
    }
    return out;
}

// Devuelve los nombres a su lugar. false si Google se comio alguno.
bool Restore(std::string& t, const std::vector<std::string>& terms) {
    for (size_t k = terms.size(); k > 0; --k) {  // de atras: ZQ12 antes que ZQ1
        std::string tag = "ZQ" + std::to_string(k);
        size_t at = t.find(tag);
        if (at == std::string::npos) return false;
        t.replace(at, tag.size(), terms[k - 1]);
    }
    return true;
}

// Jerga de chat que Google no entiende ("aight man im sorry" -> "ay hombre lo siento").
std::string ExpandSlang(const std::string& s) {
    static const std::pair<const char*, const char*> slang[] = {
        {"im", "I'm"}, {"ima", "I'm going to"}, {"imma", "I'm going to"}, {"aight", "alright"}, {"ight", "alright"},
        {"yall", "you all"}, {"wassup", "what's up"}, {"waddup", "what's up"}, {"wsp", "what's up"}, {"sup", "what's up"},
        {"lil", "little"}, {"idk", "I don't know"}, {"brb", "be right back"}, {"u", "you"}, {"ur", "your"},
        {"pls", "please"}, {"plz", "please"}, {"tho", "though"}, {"gonna", "going to"}, {"wanna", "want to"},
        {"gotta", "got to"}, {"dont", "don't"}, {"cant", "can't"}, {"didnt", "didn't"}, {"doesnt", "doesn't"},
        {"isnt", "isn't"}, {"wasnt", "wasn't"}, {"aint", "isn't"}, {"thats", "that's"}, {"whats", "what's"},
        {"nvm", "never mind"}, {"rn", "right now"}, {"tbh", "to be honest"}, {"omw", "on my way"},
        {"wyd", "what are you doing"}, {"wbu", "what about you"}, {"hbu", "how about you"}, {"ty", "thanks"},
        {"thx", "thanks"}, {"lets", "let's"}, {"np", "no problem"}, {"ppl", "people"}, {"cuz", "because"}, {"bc", "because"},
        {"holmes", "buddy"}, {"homie", "buddy"}, {"homes", "buddy"}, {"dawg", "buddy"}, {"rp", "roleplay"},
        {"bruh", "bro"}, {"yea", "yeah"}, {"ye", "yeah"}};
    std::string out;
    const std::string& in = s;
    size_t i = 0;
    while (i < in.size()) {
        if (!isalpha((unsigned char)in[i])) {
            out += in[i++];
            continue;
        }
        size_t j = i;
        while (j < in.size() && isalpha((unsigned char)in[j])) ++j;
        std::string w = in.substr(i, j - i), lw = w;
        for (char& c : lw) c = (char)tolower((unsigned char)c);
        char prev = i ? in[i - 1] : ' ';
        bool alone = !(isalnum((unsigned char)prev) || prev == '\'' || prev == '/' || (unsigned char)prev >= 0x80) &&
                     (j == in.size() || (in[j] != '\'' && (unsigned char)in[j] < 0x80 && !isdigit((unsigned char)in[j])));
        bool plainCase = w.compare(1, std::string::npos, lw, 1, std::string::npos) == 0;  // "im" o "Im", no "IM"
        const char* rep = nullptr;
        if (alone && plainCase)
            for (const auto& p : slang)
                if (lw == p.first) rep = p.second;
        if (rep) {
            std::string r = rep;
            if (w[0] != lw[0]) r[0] = (char)toupper((unsigned char)r[0]);
            out += r;
        } else {
            out += w;
        }
        i = j;
    }
    return out;
}

// "gracias hermano," -> "gracias bro,": Google pone "brother" o hasta "sister car".
// Solo como vocativo (antes de , . ! ? o al final), no "mi hermano." ni "un hermano mayor".
std::string Vocative(std::string s) {
    // "rolear" no esta en los diccionarios: la IA local lo traduce "complain".
    static const std::pair<const char*, const char*> rp[] = {{"rolear", "hacer roleplay"}, {"roleando", "haciendo roleplay"},
                                                             {"roleamos", "hacemos roleplay"}, {"roleas", "haces roleplay"},
                                                             {"rolea", "hace roleplay"}, {"roleo", "hago roleplay"}};
    for (const auto& w : rp) {
        size_t n = strlen(w.first);
        for (size_t at = s.find(w.first); at != std::string::npos; at = s.find(w.first, at + 1))
            if ((at == 0 || !WordChar(s[at - 1])) && (at + n == s.size() || !WordChar(s[at + n]))) s.replace(at, n, w.second);
    }
    for (const char* w : {"hermano", "Hermano", "carnal", "Carnal"}) {
        size_t n = strlen(w);
        for (size_t at = s.find(w); at != std::string::npos; at = s.find(w, at + 1)) {
            size_t e = at + n;
            bool before = at == 0 || s[at - 1] == ' ' || s[at - 1] == ',';
            bool after = e == s.size() || strchr(",.!?;", s[e]);
            std::string prev = at >= 3 ? s.substr(at - 3, 3) : "";
            bool owned = prev == "un " || prev == "mi " || prev == "tu " || prev == "su " || prev == "el " || prev == "al ";
            if (!before || !after || owned) continue;
            bool comma = at == 0 || s[at - 1] == ',' || (at >= 2 && s[at - 2] == ',');
            s.replace(at, n, isupper((unsigned char)w[0]) ? "Bro" : comma ? "bro" : ", bro");  // "auto, bro": sin coma sale "brother car"
            if (!comma && at > 0 && s[at - 1] == ' ') s.erase(at - 1, 1);
        }
    }
    return s;
}

// Errores fijos de Google con palabras de servidores.
std::string FixGoogleWords(const std::string& original, std::string t) {
    struct Fix { const char *en, *bad, *good; };
    for (const Fix& f : {Fix{"discord", "discordia", "Discord"}, Fix{"Discord", "Discordia", "Discord"},
                         Fix{"skin", "piel", "skin"}, Fix{"PM ", "MP ", "PM "}, Fix{"PM from", "PM desde", "PM de"},
                         Fix{"car", "coche", "auto"}}) {
        if (original.find(f.en) == std::string::npos) continue;
        for (size_t at; (at = t.find(f.bad)) != std::string::npos;) t.replace(at, strlen(f.bad), f.good);
    }
    if (original.find(": ") != std::string::npos)  // "dice:cuanto" -> "dice: cuanto"
        for (size_t at = t.find(':'); at != std::string::npos; at = t.find(':', at + 1))
            if (at + 1 < t.size() && WordChar(t[at + 1])) t.insert(at + 1, " ");
    return t;
}

std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

// Los modelos de IA ponen el dialogo entre comillas: 'dice: "Vuelvo enseguida".' Si el original no tenia, fuera.
std::string DropAddedQuotes(const std::string& original, std::string t) {
    for (const char* q : {"\"", u8"\u201C", u8"\u201D", u8"\u00AB", u8"\u00BB"})
        if (original.find(q) != std::string::npos) return t;
    for (const char* q : {"\"", u8"\u201C", u8"\u201D", u8"\u00AB", u8"\u00BB"})
        for (size_t at; (at = t.find(q)) != std::string::npos;) t.erase(at, strlen(q));
    return t;
}

// "He takes out his phone" -> "takes out his phone"
std::string DropSubject(const std::string& s) {
    for (const char* subject : {"He ", "She ", "he ", "she "})
        if (s.rfind(subject, 0) == 0) return s.substr(strlen(subject));
    return s;
}

}  // namespace

namespace {

// Traductor de texto plano (Google o IA local): text puede traer varias lineas unidas por \n.
using PlainCall = std::function<bool(const std::string& text, std::string& out, Result& r)>;

// join: varios trozos en una sola llamada (Google: rapido). Sin join, uno por llamada (IA local en CPU: un lote
// largo puede tardar mas que la espera del juego y se pierde entero).
Result TranslatePlain(const Request& req, const PlainCall& call, bool join) {
    Result r;
    DWORD start = GetTickCount();
    bool me = req.toEnglish && req.kind == "me";
    std::string subject = g_gender == "female" ? "Ella " : u8"\u00C9l ";

    std::vector<std::vector<Piece>> lines;
    std::vector<Piece*> todo;
    for (const auto& line : req.lines) lines.push_back(Pieces(line));
    for (auto& line : lines)
        for (auto& p : line)
            if (p.translate) {
                p.original = p.text;
                p.text = req.toEnglish ? Vocative(p.text) : ExpandSlang(Protect(p.text, p.terms, p.lead.find_first_of("*>") != std::string::npos));
                if (me && todo.empty()) p.text = subject + p.text;  // saliente: una linea, un trozo
                todo.push_back(&p);
            }

    if (!todo.empty()) {
        std::string joined, out;
        for (size_t i = 0; i < todo.size(); ++i) joined += (i ? "\n" : "") + todo[i]->text;
        std::vector<std::string> got;
        if (join && call(joined, out, r)) got = SplitLines(out);
        if ((r.status == 200 || !join) && got.size() != todo.size()) {  // sin join, o junto/partio lineas: de a uno
            got.clear();
            for (Piece* p : todo) {
                if (!call(p->text, out, r)) break;
                got.push_back(out);
            }
        }
        for (size_t i = 0; i < got.size() && i < todo.size(); ++i) {
            Piece& p = *todo[i];
            if (!Restore(got[i], p.terms)) {  // se perdio un ZQ: este trozo otra vez, sin proteger nombres
                if (!call(ExpandSlang(p.original), out, r)) {
                    got.resize(i);
                    break;
                }
                got[i] = out;
            }
            p.text = FixGoogleWords(p.original, DropAddedQuotes(p.original, Trim(got[i])));
            if (me && i == 0) p.text = DropSubject(p.text);
            if (islower((unsigned char)p.original[0])) LowerFirst(p.text);  // " twists the key" -> "gira", no "Gira"
            else if (isupper((unsigned char)p.original[0])) UpperFirst(p.text);
        }
        if (got.size() != todo.size()) {
            r.ms = GetTickCount() - start;
            if (r.error.empty()) r.error = "no tradujo todo";
            return r;
        }
    }

    for (const auto& line : lines) {
        std::string s;
        for (const auto& p : line) s += p.lead + p.text + p.trail;
        r.lines.push_back(s);
    }
    r.ok = true;
    r.status = 200;
    r.ms = GetTickCount() - start;
    return r;
}

}  // namespace

Result TranslateGoogle(const Request& req) {
    std::string sl = req.toEnglish ? "es" : "auto", tl = req.toEnglish ? "en" : "es";
    return TranslatePlain(req, [&](const std::string& t, std::string& o, Result& r) { return GoogleCall(sl, tl, t, o, r); }, true);
}

bool InitLocal(const std::string& url, const std::string& model, const std::string& extra, std::string& err) {
    std::wstring w = Widen(url);
    wchar_t host[256], path[1024];
    URL_COMPONENTS u = {sizeof u};
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.lpszUrlPath = path;
    u.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(w.c_str(), 0, 0, &u)) return err = "url no valida: " + url, false;
    if (!extra.empty()) {
        g_localExtra = json::parse(extra, nullptr, false);
        if (!g_localExtra.is_object()) return g_localExtra = json::object(), err = "extra no es un objeto JSON: " + extra, false;
    }
    g_localSecure = u.nScheme == INTERNET_SCHEME_HTTPS;
    g_localPath = path;
    g_localModel = model;
    g_local = g_session ? WinHttpConnect(g_session, host, u.nPort, 0) : nullptr;
    return g_local || (err = "WinHTTP no inicializado", false);
}

Result TranslateLocal(const Request& req) {
    return TranslatePlain(req, [&](const std::string& t, std::string& o, Result& r) { return LocalCall(req.toEnglish, t, o, r); }, false);
}

}  // namespace tr
