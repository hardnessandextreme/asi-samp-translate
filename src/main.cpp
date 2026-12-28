// samp-translate.asi - traductor de chat en vivo para SA-MP 0.3.DL-R1.
// Entrante: CChat::AddEntry retiene cada linea, la traduce (ingles -> espanol) y la muestra en orden.
// Saliente: CInput::Send intercepta lo que escribes, lo traduce (espanol -> ingles) y lo envia.
// CNetGame::Process (cada frame, hilo del juego) muestra/envia lo que ya esta listo.
// La red vive en dos hilos aparte: el juego nunca espera a internet. Todo queda en samp-translate.log.
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <tlhelp32.h>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "MinHook.h"
#include "engine.h"

namespace {

constexpr char kVersion[] = "fase 2: traduccion (" __DATE__ " " __TIME__ ")";

// ---------- SA-MP 0.3.DL-R1 (sampapi, verificados desensamblando el samp.dll del usuario) ----------
constexpr DWORD kSampDlR1Entry = 0xFDB60;  // AddressOfEntryPoint: identifica la version
constexpr DWORD kRefChat = 0x2ACA10;       // CChat*
constexpr DWORD kRefInput = 0x2ACA14;      // CInput*
constexpr DWORD kAddEntry = 0x67650;       // void CChat::AddEntry(int type, const char* text, const char* prefix, D3DCOLOR, D3DCOLOR)
constexpr DWORD kInputSend = 0x69340;      // void CInput::Send(const char* text)
constexpr DWORD kNetGameProcess = 0xB290;  // void CNetGame::Process()  (cada frame)
constexpr DWORD kLocalPlayerChat = 0x5860; // void CLocalPlayer::Chat(const char* text): chat normal (sin /).
// En 0.3.DL el chat sin "/" NO pasa por CInput::Send: ProcessInput llama al proc por defecto (+0x67F50),
// que hace NetGame(+0x2ACA24) -> pools(+0x3DE) -> player pool(+0x8) -> local player(+0x1E) -> Chat().
constexpr DWORD kRefNetGame = 0x2ACA24;

constexpr int kTypeInfo = 4;
constexpr int kTypeDebug = 8;           // mensajes del propio cliente ("Connecting...")
constexpr DWORD kNoticeColor = 0xFF5C9BE0;
constexpr DWORD kOutgoingWaitMs = 8000;  // si tarda mas, NO se envia nada
constexpr DWORD kSendSpacingMs = 1000;   // pausa entre trozos de un mensaje largo (anti-flood)
constexpr size_t kChatMax = 143;         // ChatEntry::m_szText[144]
constexpr size_t kSendMax = 128;         // largo maximo de la caja de chat
constexpr size_t kBatchMax = 15;
constexpr size_t kContextLines = 8;
constexpr size_t kEchoMax = 20;
constexpr size_t kCacheMax = 5000;
constexpr DWORD kCooldownMs = 60000;  // tras un fallo pasajero de Claude o la IA local, Google durante 1 minuto
DWORD g_incomingWaitMs = 3000;        // [translate] wait_ms: si la traduccion tarda mas, sale el original
constexpr LONG kDetailedLines = 20;

using AddEntryFn = void(__thiscall*)(void* chat, int type, const char* text, const char* prefix, DWORD textColor, DWORD prefixColor);
using SendFn = void(__thiscall*)(void* input, const char* text);
using ProcessFn = void(__thiscall*)(void* netGame);
using ChatFn = void(__thiscall*)(void* localPlayer, const char* text);

// ---------- log ----------
char g_logPath[MAX_PATH], g_iniPath[MAX_PATH];
std::mutex g_logMutex;

void Log(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    FILE* f = fopen(g_logPath, "a");
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

// ---------- estado (g_mx protege todo lo compartido con los hilos de red) ----------
struct Line {  // linea entrante esperando su turno
    unsigned seq = 0;
    int type = 0;
    std::string text, prefix;  // Windows-1252, como los da SA-MP
    bool hasPrefix = false;
    DWORD textColor = 0, prefixColor = 0, deadline = 0;
    bool ready = false;
    std::string out;  // lo que se muestra
};

struct Message {  // mensaje saliente
    unsigned seq = 0;
    tr::Outgoing parsed;
    std::string original;
    DWORD deadline = 0;
    bool done = false, ok = false;
    std::string translated, error;
    bool viaChat = false;  // true: chat normal (CLocalPlayer::Chat). false: comando (CInput::Send)
};

struct Outbox {
    bool viaChat;
    std::string text;
};

std::mutex g_mx;
std::condition_variable g_cvIn, g_cvOut;
std::deque<Line> g_lines;
std::deque<unsigned> g_inJobs;
std::deque<Message> g_msgs;
std::deque<unsigned> g_outJobs;
std::deque<Outbox> g_toSend;
DWORD g_lastSend;
std::deque<std::string> g_context;                      // ultimas lineas entrantes (UTF-8, sin colores)
std::unordered_map<std::string, std::string> g_cache;   // original -> traduccion
std::deque<std::pair<std::string, std::string>> g_echo;  // ingles que enviaste -> tu espanol
std::string g_apiDisabled;                              // motivo si Claude dejo de servir (key, saldo): queda Google
bool g_cooling;                                         // fallo pasajero del motor elegido: Google hasta g_coolUntil
DWORD g_coolUntil;
long g_googleRequests, g_googleFailures, g_localRequests, g_localFailures;
unsigned g_seq;
tr::Usage g_total;
long g_requests, g_failures;

// Solo hilo del juego:
bool g_inOn = true, g_outOn = true, g_haveKey;
enum Engine { kClaude, kGoogle, kLocal };
const char* const kEngineName[] = {"Claude", "Google", "IA local"};
std::atomic<int> g_engine{kClaude};  // motor elegido: engine= en el .ini o /tr claude | google | local
bool g_haveLocal;                    // [local] url= valida
LONG g_lineCount;
std::string g_model;
BYTE* g_samp;
AddEntryFn g_origAddEntry;
SendFn g_origSend;
ProcessFn g_origProcess;
ChatFn g_origChat;
bool g_sendingOwn;  // estamos enviando una traduccion: los hooks la dejan pasar

void* Chat() { return *reinterpret_cast<void**>(g_samp + kRefChat); }
void* Input() { return *reinterpret_cast<void**>(g_samp + kRefInput); }

template <class T> T* At(void* base, DWORD offset) { return base ? *reinterpret_cast<T**>(static_cast<BYTE*>(base) + offset) : nullptr; }

// Mismo camino que usa SA-MP; se busca cada vez para no usar un puntero viejo tras reconectar.
void* LocalPlayer() {
    void* netGame = *reinterpret_cast<void**>(g_samp + kRefNetGame);
    return At<void>(At<void>(At<void>(netGame, 0x3DE), 0x8), 0x1E);
}

Line* FindLine(unsigned seq) {
    for (auto& l : g_lines)
        if (l.seq == seq) return &l;
    return nullptr;
}

Message* FindMessage(unsigned seq) {
    for (auto& m : g_msgs)
        if (m.seq == seq) return &m;
    return nullptr;
}

// Aviso propio en el chat. Con g_mx tomado. Sale en el proximo frame, en orden.
void NoticeLocked(const std::string& text) {
    Line l;
    l.seq = ++g_seq;
    l.type = kTypeInfo;
    l.textColor = kNoticeColor;
    l.out = "[TR] " + text;
    l.ready = true;
    g_lines.push_back(l);
    Log("aviso: %s", text.c_str());
}

void Notice(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_mx);
    NoticeLocked(text);
}

// Errores que no se arreglan reintentando: se apaga la API y se avisa una vez. Con g_mx tomado.
void CheckFatalLocked(const tr::Result& r) {
    std::string why;
    if (r.status == 401) why = "la API key no es valida. Revisa SAMP_TRANSLATE_KEY y reinicia el juego.";
    else if (r.status == 403) why = "la API key no tiene permiso (403).";
    else if (r.status == 404) why = "el modelo '" + g_model + "' no existe. Revisa model= en samp-translate.ini.";
    else if (r.status == 400 && r.error.find("credit") != std::string::npos) why = "tu cuenta de la API no tiene saldo.";
    if (why.empty() || !g_apiDisabled.empty()) return;
    g_apiDisabled = why;
    NoticeLocked("Claude apagado: " + why + " Sigo traduciendo con Google (gratis).");
}

void AccountLocked(const tr::Result& r) {
    ++g_requests;
    if (!r.ok) ++g_failures;
    g_total.in += r.usage.in;
    g_total.out += r.usage.out;
    g_total.cacheRead += r.usage.cacheRead;
    g_total.cacheWrite += r.usage.cacheWrite;
    CheckFatalLocked(r);
}

void LogResult(const char* what, const char* engine, const tr::Result& r, size_t n) {
    Log("%s %s: %s, %zu linea(s), %lu ms, HTTP %d, tokens in=%ld out=%ld cache_leidos=%ld cache_escritos=%ld%s%s", engine,
        what, r.ok ? "OK" : "FALLO", n, r.ms, r.status, r.usage.in, r.usage.out, r.usage.cacheRead, r.usage.cacheWrite,
        r.ok ? "" : " - ", r.error.c_str());
}

// Si el modelo rompio los {RRGGBB}, mejor sin colores que con colores mal puestos.
std::string FixColors(const std::string& original, const std::string& translated) {
    if (tr::ColorCodes(original) == tr::ColorCodes(translated)) return translated;
    auto codes = tr::ColorCodes(original);
    bool leading = !codes.empty() && original.rfind(codes[0], 0) == 0;
    return (leading ? codes[0] : "") + tr::StripColors(translated);
}

// El servidor local carga el modelo con la primera peticion: mejor ahora que con la primera linea del chat.
void WarmLocal() {
    std::thread([] {
        tr::Request warm;
        warm.lines = {"Hello, how are you?"};
        tr::Result r = tr::TranslateLocal(warm);
        if (r.ok) Log("IA local lista en %lu ms: \"%s\"", r.ms, tr::Utf8ToCp1252(r.lines[0]).c_str());
        else Log("IA local no responde (%s). Uso Google hasta que responda.", r.error.c_str());
    }).detach();
}

// ---------- hilos de red ----------
// Motor elegido (Claude o IA local) si se puede; si no hay key, esta apagado o falla, Google.
// Llamar sin g_mx tomado.
tr::Result TranslateAny(const tr::Request& req, const char* what) {
    int engine;
    bool usable;
    {
        std::lock_guard<std::mutex> lock(g_mx);
        if (g_cooling && (LONG)(GetTickCount() - g_coolUntil) >= 0) {
            g_cooling = false;
            Log("Vuelvo a probar con %s.", kEngineName[g_engine]);
        }
        engine = g_engine;
        usable = !g_cooling && (engine == kClaude ? g_haveKey && g_apiDisabled.empty() : engine == kLocal && g_haveLocal);
    }
    if (usable) {
        tr::Result r = engine == kClaude ? tr::Translate(req) : tr::TranslateLocal(req);
        LogResult(what, kEngineName[engine], r, req.lines.size());
        std::lock_guard<std::mutex> lock(g_mx);
        if (engine == kClaude) {
            AccountLocked(r);
        } else {
            ++g_localRequests;
            if (!r.ok) ++g_localFailures;
        }
        if (r.ok) return r;
        if (g_apiDisabled.empty() && !g_cooling) {  // fallo pasajero (red, servidor apagado): no esperarlo cada vez
            g_cooling = true;
            g_coolUntil = GetTickCount() + kCooldownMs;
            Log("%s fallo: uso Google durante %lu s.", kEngineName[engine], kCooldownMs / 1000);
        }
    }
    tr::Result g = tr::TranslateGoogle(req);
    LogResult(what, "Google", g, req.lines.size());
    std::lock_guard<std::mutex> lock(g_mx);
    ++g_googleRequests;
    if (!g.ok) ++g_googleFailures;
    return g;
}

void IncomingWorker() {
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_mx);
            g_cvIn.wait(lock, [] { return !g_inJobs.empty(); });
        }
        Sleep(60);  // junta lo que llega casi junto (MOTD, varias personas hablando) en una sola peticion

        std::vector<unsigned> seqs;
        std::vector<std::string> originals;
        tr::Request req;
        {
            std::lock_guard<std::mutex> lock(g_mx);
            // IA local: de a una linea, que sale apenas esta lista (en CPU un lote de 15 tarda demasiado).
            size_t batchMax = g_engine == kLocal && g_haveLocal && !g_cooling ? 1 : kBatchMax;
            while (!g_inJobs.empty() && seqs.size() < batchMax) {
                unsigned seq = g_inJobs.front();
                g_inJobs.pop_front();
                Line* l = FindLine(seq);
                if (!l || l->ready) continue;
                seqs.push_back(seq);
                originals.push_back(l->text);
                req.lines.push_back(tr::Cp1252ToUtf8(l->text));
            }
            req.context.assign(g_context.begin(), g_context.end());
        }
        if (seqs.empty()) continue;

        tr::Result r = TranslateAny(req, "entrante");

        std::lock_guard<std::mutex> lock(g_mx);
        for (size_t i = 0; i < seqs.size(); ++i) {
            std::string out = originals[i];
            if (r.ok) {
                out = FixColors(originals[i], tr::Utf8ToCp1252(r.lines[i]));
                if (g_cache.size() > kCacheMax) g_cache.clear();
                g_cache[originals[i]] = out;
                Log("  EN: %s", originals[i].c_str());
                Log("  ES: %s", out.c_str());
            }
            if (Line* l = FindLine(seqs[i])) {
                l->out = out;
                l->ready = true;
            } else {
                Log("  (llego tarde: ya se mostro en ingles; queda en cache)");
            }
            g_context.push_back(tr::StripColors(req.lines[i]));
            if (g_context.size() > kContextLines) g_context.pop_front();
        }
    }
}

void OutgoingWorker() {
    for (;;) {
        unsigned seq;
        DWORD deadline;
        tr::Request req;
        req.toEnglish = true;
        {
            std::unique_lock<std::mutex> lock(g_mx);
            g_cvOut.wait(lock, [] { return !g_outJobs.empty(); });
            seq = g_outJobs.front();
            g_outJobs.pop_front();
            Message* m = FindMessage(seq);
            if (!m) continue;
            req.kind = m->parsed.kind;
            req.lines = {tr::Cp1252ToUtf8(m->parsed.body)};
            req.context.assign(g_context.begin(), g_context.end());
            deadline = m->deadline;
        }

        tr::Result r = TranslateAny(req, "saliente");
        if (!r.ok && (LONG)(deadline - GetTickCount()) > 3000) r = TranslateAny(req, "saliente (reintento)");

        std::lock_guard<std::mutex> lock(g_mx);
        Message* m = FindMessage(seq);
        if (!m) {
            Log("  saliente #%u llego tarde: no se envio", seq);
            continue;
        }
        m->done = true;
        m->ok = r.ok && !r.lines[0].empty();
        m->error = r.ok ? "respuesta vacia" : r.error;
        if (m->ok) {
            m->translated = tr::Utf8ToCp1252(r.lines[0]);
            Log("  ES: %s", m->original.c_str());
            Log("  EN: %s", tr::BuildOutgoing(m->parsed, m->translated).c_str());
        }
    }
}

// ---------- hilo del juego ----------
void Emit(const Line& l) {
    void* chat = Chat();
    if (!chat) return;
    auto parts = tr::SplitChat(l.out, kChatMax);
    for (size_t i = 0; i < parts.size(); ++i)
        g_origAddEntry(chat, l.type, parts[i].c_str(), i == 0 && l.hasPrefix ? l.prefix.c_str() : nullptr, l.textColor,
                       l.prefixColor);
}

// Muestra en orden lo que ya esta listo (o vencido) y envia los mensajes traducidos.
void Pump(bool allowSend) {
    std::vector<Line> show;
    Outbox send{false, ""};
    {
        std::lock_guard<std::mutex> lock(g_mx);
        DWORD now = GetTickCount();
        while (!g_lines.empty()) {
            Line& f = g_lines.front();
            if (!f.ready && (LONG)(now - f.deadline) < 0) break;
            if (!f.ready) {
                f.out = f.text;
                Log("entrante #%u sin traduccion a tiempo (%lu ms): sale en ingles", f.seq, g_incomingWaitMs);
            }
            show.push_back(std::move(f));
            g_lines.pop_front();
        }

        while (!g_msgs.empty()) {
            Message& m = g_msgs.front();
            if (!m.done && (LONG)(now - m.deadline) < 0) break;
            if (m.done && m.ok) {
                size_t room = kSendMax - tr::BuildOutgoing(m.parsed, "").size();
                for (const auto& part : tr::SplitChat(m.translated, room))
                    g_toSend.push_back({m.viaChat, tr::BuildOutgoing(m.parsed, part)});
                g_echo.emplace_back(m.translated, m.parsed.body);
                if (g_echo.size() > kEchoMax) g_echo.pop_front();
            } else {
                Line l;
                l.type = kTypeInfo;
                l.textColor = kNoticeColor;
                l.out = "[TR] No se envio (" + (m.done ? m.error.substr(0, 60) : std::string("la traduccion tardo demasiado")) +
                        "): " + m.original;
                show.push_back(l);
                Log("saliente #%u NO enviado: %s", m.seq, m.done ? m.error.c_str() : "tiempo agotado");
            }
            g_msgs.pop_front();
        }

        if (allowSend && !g_toSend.empty() && now - g_lastSend >= kSendSpacingMs) {
            send = g_toSend.front();
            g_toSend.pop_front();
            g_lastSend = now;
        }
    }
    for (const auto& l : show) Emit(l);
    if (send.text.empty()) return;
    void* target = send.viaChat ? LocalPlayer() : Input();
    if (!target) {
        Log("NO enviado (sin jugador local/entrada, desconectado?): %s", send.text.c_str());
        return;
    }
    Log("enviado (%s): %s", send.viaChat ? "chat" : "comando", send.text.c_str());
    g_sendingOwn = true;  // por si SA-MP pasa de Send a Chat por dentro: no traducir dos veces
    if (send.viaChat) g_origChat(target, send.text.c_str());
    else g_origSend(target, send.text.c_str());
    g_sendingOwn = false;
}

void __fastcall HookProcess(void* netGame, void* /*edx*/) {
    g_origProcess(netGame);
    Pump(true);
}

// __fastcall con edx de relleno = misma firma que __thiscall (this en ecx).
void __fastcall HookAddEntry(void* chat, void* /*edx*/, int type, const char* text, const char* prefix,
                             DWORD textColor, DWORD prefixColor) {
    if (++g_lineCount <= kDetailedLines)
        Log("chat #%ld type=%d color=%08lX prefix=\"%s\" text=\"%s\"", g_lineCount, type, textColor,
            prefix ? prefix : "(null)", text ? text : "(null)");
    if (!text) return g_origAddEntry(chat, type, text, prefix, textColor, prefixColor);

    Pump(false);  // lo que ya estaba listo va antes que esta linea

    Line l;
    l.type = type;
    l.text = text;
    l.hasPrefix = prefix != nullptr;
    if (prefix) l.prefix = prefix;
    l.textColor = textColor;
    l.prefixColor = prefixColor;

    std::unique_lock<std::mutex> lock(g_mx);
    bool translate = g_inOn && type != kTypeDebug && tr::HasLetters(l.text);
    if (translate) {
        for (auto it = g_echo.rbegin(); it != g_echo.rend() && !l.ready; ++it) {
            size_t at = it->first.size() >= 6 ? l.text.find(it->first) : std::string::npos;
            if (at != std::string::npos) {  // es tu propio mensaje que vuelve del servidor: muestra tu espanol
                l.out = l.text;
                l.out.replace(at, it->first.size(), it->second);
                l.ready = true;
            }
        }
        auto cached = g_cache.find(l.text);
        if (!l.ready && cached != g_cache.end()) {
            l.out = cached->second;
            l.ready = true;
        }
    }
    if (!translate) {
        l.out = l.text;
        l.ready = true;
    }
    if (l.ready && g_lines.empty()) {  // nada esperando delante: se muestra ya
        lock.unlock();
        if (l.out == l.text) return g_origAddEntry(chat, type, text, prefix, textColor, prefixColor);
        return Emit(l);
    }
    l.seq = ++g_seq;
    if (!l.ready) {
        l.deadline = GetTickCount() + g_incomingWaitMs;
        g_inJobs.push_back(l.seq);
        g_cvIn.notify_one();
    }
    g_lines.push_back(std::move(l));
}

bool IsTrCommand(const std::string& s) {
    return _strnicmp(s.c_str(), "/tr", 3) == 0 && (s.size() == 3 || s[3] == ' ');
}

void HandleTr(const std::string& s) {
    std::string arg = s.size() > 4 ? s.substr(4) : "";
    for (char& c : arg) c = (char)tolower((unsigned char)c);
    auto onOff = [](bool on) { return on ? "ON" : "OFF"; };
    if (arg.empty()) {
        bool on = !(g_inOn || g_outOn);
        g_inOn = g_outOn = on;
        Notice(std::string("Traductor ") + onOff(on) + ".");
    } else if (arg == "in") {
        g_inOn = !g_inOn;
        Notice(std::string("Traduccion de lo que llega: ") + onOff(g_inOn) + ".");
    } else if (arg == "out") {
        g_outOn = !g_outOn;
        Notice(std::string("Traduccion de lo que envias: ") + onOff(g_outOn) + ".");
    } else if (arg == "claude" || arg == "google" || arg == "local") {
        g_engine = arg == "claude" ? kClaude : arg == "local" ? kLocal : kGoogle;
        std::lock_guard<std::mutex> lock(g_mx);
        g_cooling = false;
        if (g_engine == kClaude && !g_haveKey) NoticeLocked("No hay key de Claude (SAMP_TRANSLATE_KEY): sigo con Google.");
        else if (g_engine == kClaude && !g_apiDisabled.empty()) NoticeLocked("Claude esta apagado: " + g_apiDisabled + " Sigo con Google.");
        else if (g_engine == kLocal && !g_haveLocal) NoticeLocked("La IA local no esta configurada ([local] en el .ini): sigo con Google.");
        else if (g_engine == kLocal) NoticeLocked("Motor: IA local (Google de respaldo)."), WarmLocal();
        else NoticeLocked(g_engine == kClaude ? "Motor: Claude (Google de respaldo)." : "Motor: Google (gratis).");
    } else if (arg == "stats") {
        std::lock_guard<std::mutex> lock(g_mx);
        // Precios de Claude Haiku 5.5 por millon de tokens: entrada 0.10, salida 0.50, cache leida 0.01, cache escrita 0.125.
        double usd = (g_total.in * 0.10 + g_total.out * 0.50 + g_total.cacheRead * 0.01 + g_total.cacheWrite * 0.125) / 1e6;
        char buf[240];
        snprintf(buf, sizeof buf, "Claude: %ld peticiones (%ld fallidas), aprox US$%.4f. IA local: %ld (%ld). Google: %ld (%ld).",
                 g_requests, g_failures, usd, g_localRequests, g_localFailures, g_googleRequests, g_googleFailures);
        NoticeLocked(buf);
    } else {
        Notice("Uso: /tr (on/off), /tr in, /tr out, /tr claude, /tr local, /tr google, /tr stats. \\texto envia sin traducir.");
    }
}

// Decide que hacer con lo que escribio el jugador. true = lo tomamos (en cola o bloqueado); false = pasa tal cual.
bool InterceptOutgoing(const std::string& s, bool viaChat) {
    tr::Outgoing o = tr::ParseOutgoing(s);
    if (o.kind.empty() || !g_outOn) return false;

    std::lock_guard<std::mutex> lock(g_mx);
    Message m;
    m.seq = ++g_seq;
    m.parsed = o;
    m.original = s;
    m.viaChat = viaChat;
    m.deadline = GetTickCount() + kOutgoingWaitMs;
    g_msgs.push_back(m);
    g_outJobs.push_back(m.seq);
    g_cvOut.notify_one();
    Log("saliente #%u (%s, %s) en cola: %s", m.seq, o.kind.c_str(), viaChat ? "chat" : "comando", s.c_str());
    return true;
}

// Comandos (texto que empieza con "/").
void __fastcall HookSend(void* input, void* /*edx*/, const char* text) {
    if (g_sendingOwn || !text || !*text) return g_origSend(input, text);
    std::string s = text;
    if (s[0] == '\\') {  // escape: enviar tal cual
        Log("enviado sin traducir: %s", s.c_str() + 1);
        return g_origSend(input, s.c_str() + 1);
    }
    if (IsTrCommand(s)) return HandleTr(s);
    if (!InterceptOutgoing(s, false)) g_origSend(input, text);
}

// Chat normal (sin "/").
void __fastcall HookChat(void* localPlayer, void* /*edx*/, const char* text) {
    if (g_sendingOwn || !text || !*text) return g_origChat(localPlayer, text);
    std::string s = text;
    if (s[0] == '\\') {
        Log("enviado sin traducir: %s", s.c_str() + 1);
        return g_origChat(localPlayer, s.c_str() + 1);
    }
    if (!InterceptOutgoing(s, true)) g_origChat(localPlayer, text);
}

// ---------- arranque ----------
struct HookSpec {
    const char* name;
    DWORD offset;
    std::vector<BYTE> prologue;
    void* detour;
    void** original;
};

void LogGameModules() {
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    if (char* slash = strrchr(exe, '\\')) slash[1] = '\0';
    size_t dirLen = strlen(exe);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32 me = {sizeof me};
    for (BOOL ok = Module32First(snap, &me); ok; ok = Module32Next(snap, &me))
        if (_strnicmp(me.szExePath, exe, dirLen) == 0 && strstr(me.szExePath + dirLen, ".asi")) Log("  mod: %s", me.szExePath + dirLen);
    CloseHandle(snap);
}

DWORD WINAPI InitThread(LPVOID) {
    char old[MAX_PATH];
    strcpy(old, g_logPath);
    strcpy(strrchr(old, '.'), ".old.log");
    MoveFileExA(g_logPath, old, MOVEFILE_REPLACE_EXISTING);  // un log por sesion; la anterior queda en .old.log

    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    Log("==================== samp-translate %s ====================", kVersion);
    Log("Proceso: %s (pid %lu)", exe, GetCurrentProcessId());

    char buf[1024];
    GetPrivateProfileStringA("api", "model", "claude-haiku-5-5", buf, sizeof buf, g_iniPath);
    g_model = buf;
    GetPrivateProfileStringA("api", "engine", "claude", buf, sizeof buf, g_iniPath);
    g_engine = !_stricmp(buf, "google") ? kGoogle : !_stricmp(buf, "local") ? kLocal : kClaude;
    GetPrivateProfileStringA("translate", "gender", "male", buf, sizeof buf, g_iniPath);
    std::string gender = buf;
    g_incomingWaitMs = GetPrivateProfileIntA("translate", "wait_ms", 3000, g_iniPath);
    if (g_incomingWaitMs < 500 || g_incomingWaitMs > 20000) g_incomingWaitMs = 3000;
    Log("Config: engine=%s model=%s gender=%s wait_ms=%lu (de %s)", kEngineName[g_engine], g_model.c_str(), gender.c_str(),
        g_incomingWaitMs, g_iniPath);

    std::string key;
    const char* where = tr::FindKey(key);
    g_haveKey = where != nullptr;
    if (g_haveKey) Log("API key: encontrada en %s, %zu caracteres.", where, key.size());
    else Log("API key: NO encontrada (variable de usuario SAMP_TRANSLATE_KEY). Se usara Google (gratis).");
    tr::Init(key, g_model, gender);
    SecureZeroMemory(key.data(), key.size());

    char url[512], localModel[256], extra[1024];
    GetPrivateProfileStringA("local", "url", "http://127.0.0.1:11434/v1/chat/completions", url, sizeof url, g_iniPath);
    GetPrivateProfileStringA("local", "model", "hy-mt2", localModel, sizeof localModel, g_iniPath);
    GetPrivateProfileStringA("local", "extra", "", extra, sizeof extra, g_iniPath);
    std::string err;
    g_haveLocal = *localModel && tr::InitLocal(url, localModel, extra, err);
    if (g_haveLocal) Log("IA local: %s, modelo %s%s%s", url, localModel, *extra ? ", extra " : "", extra);
    else if (*localModel) Log("IA local NO configurada: %s", err.c_str());
    if (g_haveLocal && g_engine == kLocal) WarmLocal();

    DWORD start = GetTickCount();
    HMODULE samp = nullptr;
    for (int i = 0; i < 600 && !(samp = GetModuleHandleA("samp.dll")); ++i) Sleep(100);
    if (!samp) {
        Log("samp.dll no se cargo en 60 s (modo un jugador u otro cliente). Desactivado.");
        return 0;
    }
    g_samp = reinterpret_cast<BYTE*>(samp);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(g_samp + reinterpret_cast<IMAGE_DOS_HEADER*>(g_samp)->e_lfanew);
    DWORD entry = nt->OptionalHeader.AddressOfEntryPoint;
    Log("samp.dll en %p tras %lu ms, entry 0x%lX", g_samp, GetTickCount() - start, entry);
    if (entry != kSampDlR1Entry) {
        Log("Version de SA-MP no soportada. Solo 0.3.DL-R1 (entry 0x%lX). Desactivado.", kSampDlR1Entry);
        return 0;
    }

    start = GetTickCount();
    while (!Chat() || !Input()) Sleep(100);
    Log("CChat %p y CInput %p listos tras %lu ms", Chat(), Input(), GetTickCount() - start);

    HookSpec hooks[] = {
        {"CChat::AddEntry", kAddEntry, {0x55, 0x56, 0x8B, 0xE9, 0x57}, (void*)&HookAddEntry, (void**)&g_origAddEntry},
        {"CInput::Send", kInputSend, {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}, (void*)&HookSend, (void**)&g_origSend},
        {"CNetGame::Process", kNetGameProcess, {0x56, 0x57, 0x8B, 0xF1, 0xE8}, (void*)&HookProcess, (void**)&g_origProcess},
        {"CLocalPlayer::Chat", kLocalPlayerChat, {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}, (void*)&HookChat, (void**)&g_origChat},
    };
    MH_STATUS st = MH_Initialize();
    for (auto& h : hooks) {
        BYTE* target = g_samp + h.offset;
        bool pristine = memcmp(target, h.prologue.data(), h.prologue.size()) == 0;
        bool hookedByOtherMod = target[0] == 0xE9;  // jmp: otro mod ya engancho aqui, MinHook lo encadena
        Log("%s en +0x%lX: bytes %02X %02X %02X %02X %02X%s", h.name, h.offset, target[0], target[1], target[2],
            target[3], target[4], pristine ? "" : hookedByOtherMod ? " (enganchado por otro mod, encadeno)" : " INESPERADOS");
        if (!pristine && !hookedByOtherMod) {
            Log("No engancho nada para no romper el juego. Desactivado.");
            return 0;
        }
        if (st == MH_OK) st = MH_CreateHook(target, h.detour, h.original);
    }
    if (st == MH_OK) st = MH_EnableHook(MH_ALL_HOOKS);
    if (st != MH_OK) {
        Log("MinHook fallo: %s. Desactivado.", MH_StatusToString(st));
        return 0;
    }

    std::thread(IncomingWorker).detach();
    std::thread(OutgoingWorker).detach();
    Log("OK: traductor activo.");
    Log("Mods .asi cargados:");
    LogGameModules();
    int engine = g_engine == kClaude && !g_haveKey ? kGoogle : g_engine == kLocal && !g_haveLocal ? kGoogle : (int)g_engine;
    Notice(std::string("Traductor activo con ") + kEngineName[engine] + (engine == kGoogle ? " (gratis)" : " (Google de respaldo)") +
           ". /tr lo apaga, \\texto envia sin traducir, /tr ayuda.");
    return 0;
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        GetModuleFileNameA(inst, g_logPath, MAX_PATH);  // ...\samp-translate.asi
        strcpy(g_iniPath, g_logPath);
        if (char* dot = strrchr(g_logPath, '.')) strcpy(dot, ".log");
        if (char* dot = strrchr(g_iniPath, '.')) strcpy(dot, ".ini");
        // Nada pesado bajo el loader lock: el trabajo real va en un hilo.
        if (HANDLE h = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr)) CloseHandle(h);
    }
    return TRUE;
}
