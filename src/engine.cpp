#define _CRT_SECURE_NO_WARNINGS
#include "engine.h"

#include <windows.h>
#include <winhttp.h>
#include <cctype>
#include <cstring>
#include <atomic>
#include <functional>
#include "../third_party/nlohmann/json.hpp"

using json = nlohmann::json;

namespace tr {

const Lang* FindLang(const std::string& code) {
    static const Lang langs[] = {{"es", "Latin American Spanish", u8"español"},
                                 {"en", "English", u8"inglés"},
                                 {"pt", "Brazilian Portuguese", u8"portugués"}};
    for (const auto& l : langs)
        if (code == l.code) return &l;
    return nullptr;
}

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

std::string MapCells(const std::string& s, const std::function<std::string(const std::string&)>& f) {
    std::string out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i < s.size() && s[i] != '\n' && s[i] != '\t') continue;
        std::string cell = s.substr(start, i - start);
        out += HasLetters(cell) ? f(cell) : cell;
        if (i < s.size()) out += s[i];
        start = i + 1;
    }
    return out;
}

// "known (106)" o "terro (104) (GLOBAL)" desde i, antes de ':': donde termina, o 0 si no hay apodo con ID.
static size_t NickEnd(const std::string& s, size_t i) {
    size_t nick = i, id = 0;
    while (nick < s.size() && s[nick] != ' ') ++nick;
    if (nick > i && s.compare(nick, 2, " (") == 0)
        for (id = nick + 2; id < s.size() && isdigit((unsigned char)s[id]);) ++id;
    if (!(id > nick + 2 && id + 1 < s.size() && s[id] == ')' && (s[id + 1] == ':' || s.compare(id + 1, 2, " (") == 0)))
        return 0;
    size_t end = id + 1, tag = s[end] == ':' ? std::string::npos : s.find(')', end);  // y el canal: "(GLOBAL)"
    if (tag != std::string::npos && tag + 1 < s.size() && s[tag + 1] == ':') end = tag + 1;
    return end;
}

std::string KeepNick(const std::string& original, const std::string& translated) {
    size_t a = NickEnd(original, IsColorAt(original, 0) ? 8 : 0);
    if (!a) return translated;
    size_t b = NickEnd(translated, IsColorAt(translated, 0) ? 8 : 0);
    return b ? original.substr(0, a) + translated.substr(b) : original;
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
std::wstring g_localPath, g_localHeaders;
bool g_localSecure, g_localFull;
std::string g_localModel;
json g_localExtra = json::object();

// Fijo: se cachea en la API (prompt caching) y cada peticion lo relee barato. La IA en modo full usa el mismo.
const char kSystemPrompt[] = R"(You are the live chat translator for a GTA San Andreas Multiplayer (SA-MP) roleplay server. The player speaks one language and the server another. You translate between English, Latin American neutral Spanish and Brazilian Portuguese, in real time, line by line.

You receive a JSON object with:
- "from", "to": the source and target language.
- "direction": "incoming" (chat the player receives) or "outgoing" (chat the player sends).
- "kind": outgoing, what the player is writing: "ic" = words the character says out loud. "me" = an action of the character. "do" = a description of the scene or a state. "ooc" = out-of-character chat between players. Incoming "dialog" = pieces of a server dialog window (title, buttons, menu rows, table cells, help or rules text): translate as natural UI text about as short as the original.
- "gender": the player's character gender, for his/her, él/ella, ele/ela.
- "context": recent chat lines. Use them only to understand pronouns, slang, references and who is talking. Never translate or output them.
- "lines": the lines to translate.

Return {"t": [...]} with exactly one translation per input line, in the same order. The server wraps long messages over two lines: translate each line on its own and never join two lines into one.

General rules:
- Translate meaning and tone, not word by word. Slang stays slang, insults stay insults, jokes stay jokes, formal stays formal. Never censor, soften, add, explain or comment.
- If a line is already in the target language, return it unchanged. An incoming line in a third language is also translated into the target language.
- Never translate names of people or characters (Firstname Lastname, Firstname_Lastname, nicknames), gang/faction/business names, server names, street and place names (Los Santos, Grove Street, Idlewood, Pershing Square), vehicle model names, commands (anything starting with /), URLs, numbers, IDs, money amounts, times, plates.
- A word right before a player ID, as in "known (106): hi" or "terro (104) (GLOBAL): hi", is the player's nickname even if it looks like an ordinary word: keep it exactly ("known (106): hola").
- Keep SA-MP color codes like {FFFFFF} or {A08CB8} exactly as written, attached to the same words they color. Never add or remove color codes.
- Keep symbols and tags: *, >, (( )), [ ], :, -, [MOTD], [Server], [OOC], [Radio], [Error], [Info]. Translate the words inside tags only when they are ordinary words (e.g. [Error] -> [Error], [Notice] -> [Aviso]).
- "* Name does something." is an action: keep the name, translate the action in third person present: "* John Smith opens the door." -> "* John Smith abre la puerta." / "* John Smith abre a porta."
- System messages ("You don't have enough money", "Você não tem dinheiro suficiente") must read like natural UI text in the target language.

Into Spanish:
- Natural Latin American neutral Spanish, using tú (never vos or vosotros). Always write correct Spanish spelling: accents (á, é, í, ó, ú), ñ, and opening marks ¿ ¡.
- Speech verbs after a name: says/diz -> dice, shouts/grita -> grita, whispers/sussurra -> susurra, says (phone) -> dice (teléfono), says (radio) -> dice (radio), says (low) -> dice (bajo), says to -> le dice a.
- Chat abbreviations: brb -> ya vuelvo, afk -> ausente, ty/thx/vlw -> gracias, np -> de nada, idk/sla -> no sé, wyd -> ¿qué haces?, wbu -> ¿y tú?, lmao/lol/kkk/rsrs -> jaja, omg -> Dios mío, ngl -> la verdad, tbh -> siendo honesto, rn -> ahora, pls/plz/pfv -> porfa, vc -> tú, tb/tbm -> también, blz -> vale, mano/bro -> bro, flw -> nos vemos. IC/OOC and PM stay as they are.

Into Brazilian Portuguese:
- Natural Brazilian Portuguese, using você. Always write correct spelling: accents (á, â, ã, é, ê, í, ó, ô, õ, ú) and ç.
- Speech verbs after a name: says/dice -> diz, shouts/grita -> grita, whispers/susurra -> sussurra, says (phone) -> diz (telefone), says (radio) -> diz (rádio), says (low) -> diz (baixo), says to -> diz para.
- Chat abbreviations: brb -> já volto, afk -> ausente, ty/thx/gracias -> valeu, np -> de nada, idk/no sé -> sei lá, lol/lmao/jaja -> kkk, pls/porfa -> pfv, bro/hermano -> mano, rn -> agora. IC/OOC and PM stay as they are.

Into English:
- Natural spoken American English, same register as the source. jaja/kkk/rsrs -> lol, porfa/pfv -> pls, hermano/mano -> bro.

Outgoing kinds (any target language):
- "ic": natural spoken language, same register as the source (street, casual or formal).
- "me": an action written in third person present tense WITHOUT a subject, because the server puts the character name in front. "saca su teléfono" -> "takes out his phone" / "tira o celular". "se rasca la cabeza" -> "scratches his head" / "coça a cabeça". "tira o celular do bolso" -> "saca el celular del bolsillo". Use his/her according to "gender".
- "do": a description of the environment or of a state, third person: "la puerta estaría cerrada" -> "The door would be closed." / "A porta estaria fechada."
- "ooc": casual out-of-character chat; the target language's usual chat abbreviations are fine.
- Keep it short: SA-MP messages are limited to about 120 characters, so prefer the shorter natural phrasing.)";

// Lo que va en el mensaje del usuario (Claude y la IA en modo full).
std::string PromptInput(const Request& req) {
    json input = {{"from", FindLang(req.from)->name},
                  {"to", FindLang(req.to)->name},
                  {"direction", req.outgoing ? "outgoing" : "incoming"},
                  {"gender", g_gender},
                  {"context", req.context},
                  {"lines", req.lines}};
    if (!req.kind.empty()) input["kind"] = req.kind;
    return input.dump(-1, ' ', false, json::error_handler_t::replace);
}

// {"t":[...]} del modelo -> r.lines. false + r.error si no vino una linea por cada entrada.
bool ParseLines(const std::string& text, size_t n, Result& r) {
    json out = json::parse(text, nullptr, false);
    if (out.is_discarded() || !out.contains("t") || !out["t"].is_array() || out["t"].size() != n) {
        r.error = "formato inesperado: " + text.substr(0, 300);
        return false;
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
    return true;
}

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

const char* FindKey(const char* name, std::string& key) {
    char buf[512];
    DWORD n = GetEnvironmentVariableA(name, buf, sizeof buf);
    const char* where = nullptr;
    if (n > 0 && n < sizeof buf) {
        where = "entorno del proceso";
    } else {
        DWORD bytes = sizeof buf;  // el juego pudo abrirse desde un launcher anterior a la variable
        if (RegGetValueA(HKEY_CURRENT_USER, "Environment", name, RRF_RT_REG_SZ, nullptr, buf, &bytes) == ERROR_SUCCESS)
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

    json schema = {{"type", "object"},
                   {"properties", {{"t", {{"type", "array"}, {"items", {{"type", "string"}}}}}}},
                   {"required", {"t"}},
                   {"additionalProperties", false}};
    json body = {
        {"model", g_model},
        {"max_tokens", 4096},  // el razonamiento tambien cuenta aqui
        {"system", json::array({{{"type", "text"}, {"text", kSystemPrompt}, {"cache_control", {{"type", "ephemeral"}}}}})},
        {"output_config", {{"effort", "low"}, {"format", {{"type", "json_schema"}, {"schema", schema}}}}},
        {"messages", json::array({{{"role", "user"}, {"content", PromptInput(req)}}})},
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
    r.ok = ParseLines(text, req.lines.size(), r);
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

// Una peticion de chat a la IA. out = el texto de la respuesta, sin el razonamiento <think>.
bool LocalPost(json body, std::string& out, Result& r) {
    for (const auto& kv : g_localExtra.items()) {  // null borra un campo: {"reasoning_effort":null}
        if (kv.value().is_null()) body.erase(kv.key());
        else body[kv.key()] = kv.value();
    }
    std::string resp = Http(g_local, L"POST", g_localPath, g_localHeaders,
                            body.dump(-1, ' ', false, json::error_handler_t::replace), r.status, r.error, g_localSecure);
    if (r.status != 200) {
        if (r.status) r.error = "IA HTTP " + std::to_string(r.status) + ": " + resp.substr(0, 200);
        return false;
    }
    json j = json::parse(resp, nullptr, false);
    const json* msg = j.is_object() && j.contains("choices") && j["choices"].is_array() && !j["choices"].empty()
                          ? &j["choices"][0]["message"] : nullptr;
    if (!msg || !msg->is_object() || !msg->contains("content") || !(*msg)["content"].is_string()) {
        r.error = "IA: respuesta inesperada " + resp.substr(0, 200);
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
    return !out.empty() || (r.error = "IA: respuesta vacia", false);
}

// Modo simple: texto plano. Prompt minimo: el "Default Translation" de Hy-MT2; a un modelo de chat comun tambien le basta.
bool LocalCall(const Request& req, const std::string& text, std::string& out, Result& r) {
    json body = {{"model", g_localModel},
                 {"messages", json::array({{{"role", "user"},
                                            {"content", std::string("Translate the following text into ") +
                                                            FindLang(req.to)->name +
                                                            ". Note that you should only output the translated result "
                                                            "without any additional explanation:\n\n" + text}}})},
                 {"stream", false},
                 {"max_tokens", 64 + (int)text.size()}};  // tope: un modelo chico puede entrar en bucle
    return LocalPost(body, out, r);
}

// Modo full: el prompt de rol de Claude y respuesta JSON forzada con response_format.
Result TranslateLocalFull(const Request& req) {
    Result r;
    DWORD start = GetTickCount();
    size_t chars = 0;
    for (const auto& l : req.lines) chars += l.size();
    json schema = {{"type", "object"},
                   {"properties", {{"t", {{"type", "array"}, {"items", {{"type", "string"}}}}}}},
                   {"required", {"t"}}};
    json body = {{"model", g_localModel},
                 {"messages", json::array({{{"role", "system"}, {"content", kSystemPrompt}},
                                           {{"role", "user"}, {"content", PromptInput(req)}}})},
                 {"stream", false},
                 {"temperature", 0.3},
                 {"reasoning_effort", "none"},  // modelos que piensan (Qwen 3.5...): pensar tarda mas que la espera del juego
                 {"max_tokens", 256 + 2 * (int)chars},
                 {"response_format", {{"type", "json_schema"}, {"json_schema", {{"name", "translation"}, {"schema", schema}}}}}};
    // Un servicio que no conoce un campo responde 400 nombrandolo: se quita y se recuerda.
    static std::atomic<bool> noReasoning{false}, noFormat{false};
    std::string text;
    bool ok = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        json b = body;
        if (noReasoning) b.erase("reasoning_effort");
        if (noFormat) b.erase("response_format");
        r = Result();
        ok = LocalPost(b, text, r);
        if (ok || r.status != 400) break;
        if (!noReasoning && r.error.find("reasoning") != std::string::npos) noReasoning = true;
        else if (!noFormat && r.error.find("response_format") != std::string::npos) noFormat = true;
        else break;
    }
    size_t a = text.find('{'), z = text.rfind('}');  // sin response_format puede venir en ```json ... ```
    r.ok = ok && a != std::string::npos && z > a && ParseLines(text.substr(a, z - a + 1), req.lines.size(), r);
    r.ms = GetTickCount() - start;
    return r;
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
std::string Protect(const std::string& s, std::vector<std::string>& terms, bool afterAction, const std::string& to) {
    // Etiquetas de servidor con traduccion fija, y siglas de chat que todos entienden tal cual.
    struct Fixed { const char *en, *es, *pt; };
    static const Fixed fixed[] = {{"(Windows Open)", "(ventanas abiertas)", "(janelas abertas)"},
                                  {"(Windows Closed)", "(ventanas cerradas)", "(janelas fechadas)"}};
    static const char* const keep[] = {"afk", "lol", "lmao", "xd", "ooc", "OOC", "IC", "AFK", "LOL", "XD"};
    std::string out;
    size_t i = 0;
    while (i < s.size()) {
        bool boundary = i == 0 || !(WordChar(s[i - 1]) || isdigit((unsigned char)s[i - 1]) || s[i - 1] == '\'');
        const char* term = nullptr;
        size_t len = 0;
        for (const auto& f : fixed)
            if (s.compare(i, strlen(f.en), f.en) == 0) term = to == "es" ? f.es : to == "pt" ? f.pt : f.en, len = strlen(f.en);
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
        // "known (106):" o "terro (104) (GLOBAL):": apodo antes del ID del jugador, aunque sea una palabra comun.
        if (size_t end = boundary ? NickEnd(s, i) : 0) {
            terms.push_back(s.substr(i, end - i));
            out += "ZQ" + std::to_string(terms.size());
            i = end;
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

// Jerga de chat que Google no entiende ("aight man im sorry" -> "ay hombre lo siento", "vc ta aonde" -> ...).
// lang: idioma del texto (en o pt); otro idioma, sin cambios.
std::string ExpandSlang(const std::string& s, const std::string& lang) {
    static const std::pair<const char*, const char*> pt[] = {
        {"vc", u8"você"}, {"vcs", u8"vocês"}, {"tb", u8"também"}, {"tbm", u8"também"}, {"tmb", u8"também"},
        {"pq", "porque"}, {"q", "que"}, {"oq", "o que"}, {"n", u8"não"}, {"nn", u8"não"}, {"td", "tudo"},
        {"blz", "beleza"}, {"vlw", "valeu"}, {"flw", "falou"}, {"mds", "meu Deus"}, {"msm", "mesmo"},
        {"cmg", "comigo"}, {"ctg", "contigo"}, {"hj", "hoje"}, {"agr", "agora"}, {"pfv", "por favor"},
        {"pf", "por favor"}, {"obg", "obrigado"}, {"sla", u8"sei lá"}, {"dnv", "de novo"}, {"mt", "muito"},
        {"mto", "muito"}, {"tava", "estava"}, {"cade", u8"cadê"}, {"rp", "roleplay"}};
    static const std::pair<const char*, const char*> en[] = {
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
    bool isPt = lang == "pt";
    if (!isPt && lang != "en") return s;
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
        if (alone && plainCase && isPt) {
            for (const auto& p : pt)
                if (lw == p.first) rep = p.second;
            if (lw.size() >= 3 && lw.find_first_not_of('k') == std::string::npos) rep = "haha";  // kkkk
            if (lw == "rs" || lw == "rsrs" || lw == "rsrsrs") rep = "haha";
        } else if (alone && plainCase) {
            for (const auto& p : en)
                if (lw == p.first) rep = p.second;
        }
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

// Espanol que se envia. "rolear" no esta en los diccionarios: la IA local lo traduce "complain".
// Al ingles, "gracias hermano," -> "gracias bro,": Google pone "brother" o hasta "sister car".
// Solo como vocativo (antes de , . ! ? o al final), no "mi hermano." ni "un hermano mayor".
std::string PrepareSpanish(std::string s, const std::string& to) {
    static const std::pair<const char*, const char*> rp[] = {{"rolear", "hacer roleplay"}, {"roleando", "haciendo roleplay"},
                                                             {"roleamos", "hacemos roleplay"}, {"roleas", "haces roleplay"},
                                                             {"rolea", "hace roleplay"}, {"roleo", "hago roleplay"}};
    for (const auto& w : rp) {
        size_t n = strlen(w.first);
        for (size_t at = s.find(w.first); at != std::string::npos; at = s.find(w.first, at + 1))
            if ((at == 0 || !WordChar(s[at - 1])) && (at + n == s.size() || !WordChar(s[at + n]))) s.replace(at, n, w.second);
    }
    if (to != "en") return s;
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

// Errores fijos de Google con palabras de servidores. to: idioma de la traduccion.
std::string FixGoogleWords(const std::string& original, std::string t, const std::string& to) {
    struct Fix { const char *to, *src, *bad, *good; };
    for (const Fix& f : {Fix{"es", "discord", "discordia", "Discord"}, Fix{"es", "Discord", "Discordia", "Discord"},
                         Fix{"es", "skin", "piel", "skin"}, Fix{"es", "PM ", "MP ", "PM "},
                         Fix{"es", "PM from", "PM desde", "PM de"}, Fix{"es", "car", "coche", "auto"},  // "car" y "carro"
                         Fix{"pt", "discord", u8"discórdia", "Discord"},
                         Fix{"pt", "Discord", u8"Discórdia", "Discord"}, Fix{"pt", "skin", "pele", "skin"}}) {
        if (to != f.to || original.find(f.src) == std::string::npos) continue;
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

// /me se traduce con sujeto ("El saca su telefono" -> "He takes out his phone") y despues se le quita.
const char* Subject(const std::string& lang) {
    bool female = g_gender == "female";
    if (lang == "en") return female ? "She " : "He ";
    if (lang == "pt") return female ? "Ela " : "Ele ";
    return female ? "Ella " : u8"\u00C9l ";
}

std::string DropSubject(const std::string& s) {
    for (const char* subject : {"He ", "She ", "he ", "she ", u8"\u00C9l ", u8"\u00E9l ", "Ella ", "ella ", "Ele ", "ele ", "Ela ", "ela "})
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
    bool me = req.outgoing && req.kind == "me";

    std::vector<std::vector<Piece>> lines;
    std::vector<Piece*> todo;
    for (const auto& line : req.lines) lines.push_back(Pieces(line));
    for (auto& line : lines)
        for (auto& p : line)
            if (p.translate) {
                p.original = p.text;
                if (req.outgoing) p.text = req.from == "es" ? PrepareSpanish(p.text, req.to) : ExpandSlang(p.text, req.from);
                else p.text = ExpandSlang(Protect(p.text, p.terms, p.lead.find_first_of("*>") != std::string::npos, req.to), req.from);
                if (me && todo.empty()) p.text = Subject(req.from) + p.text;  // saliente: una linea, un trozo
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
                if (!call(ExpandSlang(p.original, req.from), out, r)) {
                    got.resize(i);
                    break;
                }
                got[i] = out;
            }
            p.text = FixGoogleWords(p.original, DropAddedQuotes(p.original, Trim(got[i])), req.to);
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
    std::string sl = req.outgoing ? req.from : "auto", tl = req.to;
    return TranslatePlain(req, [&](const std::string& t, std::string& o, Result& r) { return GoogleCall(sl, tl, t, o, r); }, true);
}

bool InitLocal(const LocalConfig& cfg, std::string& err) {
    std::wstring w = Widen(cfg.url);
    wchar_t host[256], path[1024];
    URL_COMPONENTS u = {sizeof u};
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.lpszUrlPath = path;
    u.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(w.c_str(), 0, 0, &u)) return err = "url no valida: " + cfg.url, false;
    if (!cfg.extra.empty()) {
        g_localExtra = json::parse(cfg.extra, nullptr, false);
        if (!g_localExtra.is_object()) return g_localExtra = json::object(), err = "extra no es un objeto JSON: " + cfg.extra, false;
    }
    g_localSecure = u.nScheme == INTERNET_SCHEME_HTTPS;
    g_localPath = path;
    g_localModel = cfg.model;
    g_localFull = cfg.full;
    g_localHeaders = L"Content-Type: application/json\r\n";
    if (!cfg.key.empty()) g_localHeaders += L"Authorization: Bearer " + Widen(cfg.key) + L"\r\n";
    g_local = g_session ? WinHttpConnect(g_session, host, u.nPort, 0) : nullptr;
    return g_local || (err = "WinHTTP no inicializado", false);
}

bool ProbeLocal(std::string& err) {
    std::wstring path = g_localPath;
    size_t at = path.rfind(L"chat/completions");
    if (at != std::wstring::npos) path.replace(at, 16, L"models");
    int status;
    std::string resp = Http(g_local, L"GET", path, g_localHeaders, "", status, err, g_localSecure);
    if (status == 200) return true;
    if (status) err = "HTTP " + std::to_string(status) + ": " + resp.substr(0, 120);
    return false;
}

Result TranslateLocal(const Request& req) {
    if (g_localFull) return TranslateLocalFull(req);
    return TranslatePlain(req, [&](const std::string& t, std::string& o, Result& r) { return LocalCall(req, t, o, r); }, false);
}

}  // namespace tr
