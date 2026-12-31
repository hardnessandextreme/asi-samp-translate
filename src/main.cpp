// samp-translate.asi - traductor de chat en vivo para SA-MP 0.3.7 (R1, R3, R3-1, R4, R5) y 0.3.DL-R1.
// Entrante: CChat::AddEntry retiene cada linea, la traduce (idioma del servidor -> el tuyo) y la muestra en orden.
// Saliente: CInput::Send y CLocalPlayer::Chat interceptan lo que escribes, lo traducen y lo envian.
// Dialogos: CDialog::Show del servidor se retiene hasta tener la traduccion; CDialog::Close responde con el original.
// CNetGame::UpdateNetwork (cada frame, hilo del juego) muestra/envia lo que ya esta listo.
// La red vive en dos hilos aparte: el juego nunca espera a internet. Todo queda en samp-translate.log.
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "MinHook.h"
#include "chatlog.h"
#include "engine.h"
#include "samp_versions.h"

namespace {

constexpr char kVersion[] = "1.2.1 (" __DATE__ " " __TIME__ ")";

// En 0.3.DL el chat sin "/" NO pasa por CInput::Send: ProcessInput llama al proc por defecto, que llama a
// CLocalPlayer::Chat. Por eso se enganchan los dos; si una version pasa de Send a Chat, g_sendingOwn evita
// traducir dos veces.
constexpr int kTypeInfo = 4;
constexpr int kTypeDebug = 8;           // mensajes del propio cliente ("Connecting...")
constexpr DWORD kNoticeColor = 0xFFE6E6E6;
constexpr char kTag[] = "{5C9BE0}[TR]{E6E6E6} ";     // avisos del mod
constexpr char kTagError[] = "{FF6347}[TR]{E6E6E6} ";
constexpr DWORD kOutgoingWaitMs = 8000;  // si tarda mas, NO se envia nada
constexpr DWORD kSendSpacingMs = 1000;   // pausa entre trozos de un mensaje largo (anti-flood)
constexpr size_t kChatMax = 143;         // ChatEntry::m_szText[144]
constexpr size_t kSendMax = 128;         // largo maximo de la caja de chat
constexpr size_t kBatchMax = 15;
constexpr size_t kInBatchMax = 8;  // chat: 15 lineas tardan ~3 s, mas que la espera; en avalancha mejor mas hilos
constexpr int kInWorkers = 4;
constexpr size_t kContextLines = 8;
constexpr size_t kEchoMax = 20;
constexpr size_t kCacheMax = 5000;
constexpr DWORD kCooldownMs = 60000;  // tras un fallo pasajero de Claude o la IA local, Google durante 1 minuto
DWORD g_incomingWaitMs = 3000;        // [translate] wait_ms: si la traduccion tarda mas, sale el original
constexpr LONG kDetailedLines = 20;

using AddEntryFn = void(__thiscall*)(void* chat, int type, const char* text, const char* prefix, DWORD textColor, DWORD prefixColor);
using SendFn = void(__thiscall*)(void* input, const char* text);
using UpdateFn = void(__thiscall*)(void* netGame);
using ChatFn = void(__thiscall*)(void* localPlayer, const char* text);
using GetterFn = void*(__thiscall*)(void* self);
using ShowFn = void(__thiscall*)(void* dialog, int id, int style, const char* caption, const char* text, const char* button1,
                                 const char* button2, BOOL serverside);
using CloseFn = void(__thiscall*)(void* dialog, char button);
using ListIndexFn = int(__thiscall*)(void* list, int previous);
using ListItemFn = char*(__thiscall*)(void* list, int index);  // el texto de la fila va al principio del item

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
    std::string out;   // lo que se muestra
    std::string lang;  // idioma del servidor al llegar (para el registro del chat)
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
std::string g_apiDisabled;                              // motivo si Claude dejo de servir (key, saldo): queda el respaldo
bool g_cooling[3];                                      // fallo pasajero de un motor (Engine): se salta hasta g_coolUntil
DWORD g_coolUntil[3];
long g_googleRequests, g_googleFailures, g_localRequests, g_localFailures;
unsigned g_seq;
tr::Usage g_total;
long g_requests, g_failures;
std::string g_myLang = "es", g_serverLang = "en";  // [translate] my_lang / server_lang; /tr en | pt | es cambia el del servidor

// Dialogo del servidor. Se retiene hasta que llega la traduccion o vence wait_ms (sale como llego); si la traduccion
// llega tarde, reemplaza al dialogo abierto, salvo en los de escribir: borraria lo que ya escribiste.
enum DialogState { kDlgIdle, kDlgWaiting, kDlgShown, kDlgTranslated };
constexpr int kStyleInput = 1, kStyleList = 2, kStylePassword = 3, kStyleTablist = 4, kStyleTablistHeaders = 5;
constexpr size_t kDialogTextMax = 4095, kDialogShortMax = 64;  // texto: tope del servidor. Titulo y botones: lo que SA-MP guarda
struct Dialog {
    unsigned gen = 0;  // sube con cada dialogo: una traduccion vieja no pisa a otro
    DialogState state = kDlgIdle;
    void* self = nullptr;
    int id = 0, style = 0;
    std::string f[4];                                 // titulo, texto, boton 1, boton 2, como llegaron (Windows-1252)
    std::unordered_map<std::string, std::string> tr;  // trozo -> traduccion (el mismo trozo mientras no hay)
    std::vector<std::string> todo;                    // trozos sin traduccion
    bool ready = false;                               // ya no falta nada (lo que fallo queda como llego)
    DWORD deadline = 0;
    std::vector<std::string> rows;  // lista mostrada traducida: la fila original de cada item, para la respuesta
};
Dialog g_dlg;
unsigned g_dlgJob;  // gen que espera al hilo de dialogos (0: nada)
std::condition_variable g_cvDlg;

// Solo hilo del juego:
bool g_inOn = true, g_outOn = true, g_haveKey;
bool g_dlgOn = true;  // [translate] dialogs y /tr dialogos
enum Engine { kClaude, kGoogle, kLocal };
const char* const kEngineName[] = {"Claude", "Google", "IA"};
std::atomic<int> g_engine{kClaude};  // motor elegido: engine= en el .ini o /tr claude | google | ia
bool g_haveLocal;                    // [local] url= valida
std::atomic<bool> g_localAlive;      // la IA respondio: entra como respaldo de Claude
size_t g_localBatch = 1;             // [local] batch: lineas por peticion
LONG g_lineCount;
std::string g_model, g_localModel;
BYTE* g_samp;
const SampVersion* g_ver;
AddEntryFn g_origAddEntry;
SendFn g_origSend;
UpdateFn g_origUpdate;
ChatFn g_origChat;
ShowFn g_origShow;
CloseFn g_origClose;
bool g_sendingOwn;  // estamos enviando una traduccion: los hooks la dejan pasar

void* Ref(DWORD offset) { return *reinterpret_cast<void**>(g_samp + offset); }
void* Chat() { return Ref(g_ver->refNetGame - 0x14); }
void* Input() { return Ref(g_ver->refNetGame - 0x10); }

// Mismo camino que usa SA-MP; se busca cada vez para no usar un puntero viejo tras reconectar.
void* LocalPlayer() {
    void* netGame = Ref(g_ver->refNetGame);
    void* pool = netGame ? reinterpret_cast<GetterFn>(g_samp + g_ver->getPlayerPool)(netGame) : nullptr;
    return pool ? reinterpret_cast<GetterFn>(g_samp + g_ver->getLocalPlayer)(pool) : nullptr;
}

const char* LangLabel(const std::string& code) { return tr::FindLang(code)->label; }

// "inglés » español" (UTF-8). Con g_mx tomado.
std::string PairLocked() { return std::string(LangLabel(g_serverLang)) + u8" » " + LangLabel(g_myLang); }

std::string EngineLabel(int engine) {
    return engine == kLocal ? "IA (" + g_localModel + ")" : engine == kGoogle ? "Google (gratis)" : "Claude";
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

// Aviso propio en el chat (text en UTF-8). Con g_mx tomado. Sale en el proximo frame, en orden.
void NoticeLocked(const std::string& text, const char* tag = kTag) {
    Line l;
    l.seq = ++g_seq;
    l.type = kTypeInfo;
    l.textColor = kNoticeColor;
    l.out = tag + tr::Utf8ToCp1252(text);
    l.ready = true;
    g_lines.push_back(l);
    Log("aviso: %s", l.out.c_str());
}

void Notice(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_mx);
    NoticeLocked(text);
}

// Errores que no se arreglan reintentando: se apaga la API y se avisa una vez. Con g_mx tomado.
void CheckFatalLocked(const tr::Result& r) {
    std::string why;
    if (r.status == 401) why = u8"la API key no es válida. Revisa SAMP_TRANSLATE_KEY y reinicia el juego.";
    else if (r.status == 403) why = "la API key no tiene permiso (403).";
    else if (r.status == 404) why = "el modelo '" + g_model + "' no existe. Revisa model= en samp-translate.ini.";
    else if (r.status == 400 && r.error.find("credit") != std::string::npos) why = "tu cuenta de la API no tiene saldo.";
    if (why.empty() || !g_apiDisabled.empty()) return;
    g_apiDisabled = why;
    NoticeLocked("Claude apagado: " + why + u8" Sigo con " + (g_localAlive ? "la IA" : "Google") + ".", kTagError);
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
        tr::Request warm;  // en->es: frase fija, solo para cargar el modelo
        warm.lines = {"Hello, how are you?"};
        tr::Result r = tr::TranslateLocal(warm);
        g_localAlive = g_localAlive || r.ok;
        if (r.ok) Log("IA lista en %lu ms: \"%s\"", r.ms, tr::Utf8ToCp1252(r.lines[0]).c_str());
        else Log("IA no responde (%s). Uso el respaldo hasta que responda.", r.error.c_str());
    }).detach();
}

// ---------- hilos de red ----------
// Con g_mx tomado. Un motor que fallo se salta hasta que pase su minuto de espera.
bool UsableLocked(int engine) {
    if (g_cooling[engine] && (LONG)(GetTickCount() - g_coolUntil[engine]) >= 0) {
        g_cooling[engine] = false;
        Log("Vuelvo a probar con %s.", kEngineName[engine]);
    }
    if (g_cooling[engine]) return false;
    return engine == kClaude ? g_haveKey && g_apiDisabled.empty() : engine == kLocal ? g_haveLocal : true;
}

// Cadena de respaldo: Claude -> IA -> Google, desde el motor elegido. Sin saldo en Claude sigue la IA gratis.
// Llamar sin g_mx tomado.
tr::Result TranslateAny(const tr::Request& req, const char* what) {
    std::vector<int> chain;
    {
        std::lock_guard<std::mutex> lock(g_mx);
        int chosen = g_engine;
        if (chosen == kClaude && UsableLocked(kClaude)) chain.push_back(kClaude);
        if (chosen == kLocal ? UsableLocked(kLocal) : chosen == kClaude && g_localAlive && UsableLocked(kLocal)) chain.push_back(kLocal);
    }
    for (int engine : chain) {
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
        // fallo pasajero: no esperarlo cada vez. HTTP 200 con formato malo es error del modelo en esa linea, no caida.
        if (!(engine == kClaude && !g_apiDisabled.empty()) && r.status != 200 && !g_cooling[engine]) {
            g_cooling[engine] = true;
            g_coolUntil[engine] = GetTickCount() + kCooldownMs;
            Log("%s fallo: lo salto durante %lu s.", kEngineName[engine], kCooldownMs / 1000);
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
            // IA: [local] batch (en CPU, de a una linea: un lote de 15 tarda demasiado y se pierde entero).
            size_t batchMax = g_engine == kLocal && g_haveLocal && !g_cooling[kLocal] ? g_localBatch : kInBatchMax;
            req.from = g_serverLang;
            req.to = g_myLang;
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
                out = tr::KeepNick(originals[i], FixColors(originals[i], tr::Utf8ToCp1252(r.lines[i])));
                if (g_cache.size() > kCacheMax) g_cache.clear();
                g_cache[originals[i]] = out;
                Log("  %s: %s", req.from.c_str(), originals[i].c_str());
                Log("  %s: %s", req.to.c_str(), out.c_str());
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
        req.outgoing = true;
        {
            std::unique_lock<std::mutex> lock(g_mx);
            g_cvOut.wait(lock, [] { return !g_outJobs.empty(); });
            seq = g_outJobs.front();
            g_outJobs.pop_front();
            Message* m = FindMessage(seq);
            if (!m) continue;
            req.from = g_myLang;
            req.to = g_serverLang;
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
            Log("  %s: %s", req.from.c_str(), m->original.c_str());
            Log("  %s: %s", req.to.c_str(), tr::BuildOutgoing(m->parsed, m->translated).c_str());
        }
    }
}

// De a kBatchMax trozos en paralelo: un dialogo largo en una sola peticion tardaria mas que la espera del juego.
void DialogWorker() {
    for (;;) {
        unsigned gen;
        std::vector<std::string> todo;
        std::string from, to;
        {
            std::unique_lock<std::mutex> lock(g_mx);
            g_cvDlg.wait(lock, [] { return g_dlgJob != 0; });
            gen = g_dlgJob;
            g_dlgJob = 0;
            if (g_dlg.gen != gen) continue;
            todo = g_dlg.todo;
            from = g_serverLang, to = g_myLang;
        }
        std::vector<std::future<tr::Result>> parts;
        for (size_t i = 0; i < todo.size(); i += kBatchMax) {
            tr::Request req;
            req.from = from, req.to = to, req.kind = "dialog";
            for (size_t j = i; j < todo.size() && j < i + kBatchMax; ++j) req.lines.push_back(tr::Cp1252ToUtf8(todo[j]));
            parts.push_back(std::async(std::launch::async, TranslateAny, req, "dialogo"));
        }
        std::vector<tr::Result> results;
        for (auto& p : parts) results.push_back(p.get());

        std::lock_guard<std::mutex> lock(g_mx);
        for (size_t k = 0; k < results.size(); ++k)
            for (size_t j = 0; results[k].ok && j < results[k].lines.size(); ++j) {
                const std::string& orig = todo[k * kBatchMax + j];
                std::string out = FixColors(orig, tr::Utf8ToCp1252(results[k].lines[j]));
                if (g_cache.size() > kCacheMax) g_cache.clear();
                g_cache[orig] = out;
                if (g_dlg.gen == gen) g_dlg.tr[orig] = out;
                Log("  %s: %s", from.c_str(), orig.c_str());
                Log("  %s: %s", to.c_str(), out.c_str());
            }
        if (g_dlg.gen == gen) g_dlg.ready = true;
    }
}

// ---------- hilo del juego ----------
void Emit(const Line& l) {
    chatlog::Write(l.type, l.prefix, l.out, l.out != l.text ? l.text : "", l.lang);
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
                l.out = kTagError + tr::Utf8ToCp1252(u8"No se envió (" +
                                                     (m.done ? m.error.substr(0, 60) : std::string(u8"la traducción tardó demasiado")) +
                                                     "): ") + m.original;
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

// Un campo del dialogo con lo que ya se tradujo. Con g_mx tomado.
std::string DialogField(int i) {
    const std::string& o = g_dlg.f[i];
    std::string t = tr::MapCells(o, [](const std::string& c) {
        auto it = g_dlg.tr.find(c);
        return it == g_dlg.tr.end() ? c : it->second;
    });
    size_t max = i == 1 ? kDialogTextMax : kDialogShortMax;
    if (o.size() > max) max = o.size();
    if (t.size() <= max) return t;
    return i == 1 ? o : tr::SplitChat(t, max)[0];
}

// Filas de la lista tal como SA-MP las guardo.
std::vector<std::string> ListRows(void* dialog) {
    std::vector<std::string> rows;
    void* list = *reinterpret_cast<void**>(static_cast<BYTE*>(dialog) + kDialogList);
    auto item = reinterpret_cast<ListItemFn>(g_samp + g_ver->listItem);
    for (int i = 0; list; ++i) {
        const char* row = item(list, i);
        if (!row) break;
        rows.emplace_back(row);
    }
    return rows;
}

// Muestra el dialogo retenido cuando toca, o lo reemplaza por la traduccion que llego tarde.
void PumpDialog() {
    std::unique_lock<std::mutex> lock(g_mx);
    Dialog& d = g_dlg;
    bool due = d.state == kDlgWaiting && (d.ready || (LONG)(GetTickCount() - d.deadline) >= 0);
    if (!due && !(d.state == kDlgShown && d.ready)) return;
    std::string t[4];
    bool changed = false;
    for (int i = 0; i < 4; ++i) changed |= (t[i] = DialogField(i)) != d.f[i];
    void* self = d.self;
    int id = d.id, style = d.style;
    bool translate = d.ready && changed;
    bool list = style == kStyleList || style == kStyleTablist || style == kStyleTablistHeaders;
    if (!due) {  // tarde: solo si sigue abierto
        BYTE* p = static_cast<BYTE*>(self);
        translate = translate && style != kStyleInput && style != kStylePassword && *reinterpret_cast<BOOL*>(p + kDialogActive) &&
                    *reinterpret_cast<int*>(p + kDialogId) == id;
        if (!translate) {
            d.state = kDlgIdle;
            return;
        }
    }
    if (!d.ready) Log("dialogo %d sin traduccion a tiempo (%lu ms): sale como llego", id, g_incomingWaitMs);
    d.state = translate ? kDlgTranslated : d.ready ? kDlgIdle : kDlgShown;
    std::string f[4] = {d.f[0], d.f[1], d.f[2], d.f[3]};
    lock.unlock();

    // Una lista se muestra primero como llego, para guardar sus filas originales (no llega a dibujarse).
    if (due && (!translate || list)) g_origShow(self, id, style, f[0].c_str(), f[1].c_str(), f[2].c_str(), f[3].c_str(), TRUE);
    if (!translate) return;
    std::vector<std::string> rows;
    if (list) rows = ListRows(self);
    g_origShow(self, id, style, t[0].c_str(), t[1].c_str(), t[2].c_str(), t[3].c_str(), TRUE);
    Log("dialogo %d traducido%s", id, due ? "" : " (tarde)");
    lock.lock();
    d.rows = std::move(rows);
}

void __fastcall HookUpdate(void* netGame, void* /*edx*/) {
    g_origUpdate(netGame);
    Pump(true);
    PumpDialog();
}

void __fastcall HookShow(void* self, void* /*edx*/, int id, int style, const char* caption, const char* text, const char* button1,
                         const char* button2, BOOL serverside) {
    if (!serverside) return g_origShow(self, id, style, caption, text, button1, button2, serverside);  // de otro mod: tal cual
    std::unique_lock<std::mutex> lock(g_mx);
    Dialog& d = g_dlg;
    ++d.gen;  // reemplaza al que estaba retenido (u oculta, con id < 0)
    // Uno que se actualiza cada segundo (un contador) no puede quedar retenido para siempre: la espera cuenta desde el primero.
    DWORD deadline = d.state == kDlgWaiting ? d.deadline : GetTickCount() + g_incomingWaitMs;
    d.state = kDlgIdle;
    d.rows.clear();
    if (id < 0 || !g_inOn || !g_dlgOn) {
        lock.unlock();
        return g_origShow(self, id, style, caption, text, button1, button2, serverside);
    }
    d.self = self;
    d.id = id;
    d.style = style;
    d.tr.clear();
    d.todo.clear();
    const char* in[4] = {caption, text, button1, button2};
    for (int i = 0; i < 4; ++i) {
        d.f[i] = in[i] ? in[i] : "";
        tr::MapCells(d.f[i], [&](const std::string& c) {
            if (d.tr.count(c)) return c;
            auto hit = g_cache.find(c);
            d.tr[c] = hit != g_cache.end() ? hit->second : c;
            if (hit == g_cache.end()) d.todo.push_back(c);
            return c;
        });
    }
    d.ready = d.todo.empty();
    d.state = kDlgWaiting;
    d.deadline = deadline;
    Log("dialogo %d (estilo %d): %zu trozo(s), %zu sin traducir", id, style, d.tr.size(), d.todo.size());
    if (!d.ready) {
        g_dlgJob = d.gen;
        g_cvDlg.notify_one();
    }
    lock.unlock();
    PumpDialog();  // todo en cache: sale ya
}

// SA-MP responde a una lista con el texto de la fila elegida (inputtext): vuelve al original antes de responder.
void __fastcall HookClose(void* self, void* /*edx*/, char button) {
    {
        std::lock_guard<std::mutex> lock(g_mx);
        Dialog& d = g_dlg;
        if (self == d.self && d.state == kDlgTranslated && !d.rows.empty()) {
            void* list = *reinterpret_cast<void**>(static_cast<BYTE*>(self) + kDialogList);
            int i = list ? reinterpret_cast<ListIndexFn>(g_samp + g_ver->listSelected)(list, -1) : -1;
            char* row = i >= 0 && i < (int)d.rows.size() ? reinterpret_cast<ListItemFn>(g_samp + g_ver->listItem)(list, i) : nullptr;
            if (row) {
                size_t n = d.rows[i].size() < 127 ? d.rows[i].size() : 127;  // Close lee 128 bytes de la fila
                memcpy(row, d.rows[i].data(), n);
                row[n] = '\0';
            }
        }
        if (self == d.self && d.state != kDlgWaiting) d.state = kDlgIdle;
    }
    g_origClose(self, button);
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
    l.lang = g_serverLang;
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
        if (l.out != l.text) return Emit(l);
        chatlog::Write(type, l.prefix, l.text, "", "");
        return g_origAddEntry(chat, type, text, prefix, textColor, prefixColor);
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
    auto onOff = [](bool on) { return on ? "{8CE08C}ON{E6E6E6}" : "{FF6347}OFF{E6E6E6}"; };
    if (arg.empty()) {
        bool on = !(g_inOn || g_outOn);
        g_inOn = g_outOn = on;
        Notice(std::string("Traductor ") + onOff(on) + ".");
    } else if (arg == "in") {
        g_inOn = !g_inOn;
        Notice(std::string(u8"Traducción de lo que llega: ") + onOff(g_inOn) + ".");
    } else if (arg == "out") {
        g_outOn = !g_outOn;
        Notice(std::string(u8"Traducción de lo que envías: ") + onOff(g_outOn) + ".");
    } else if (arg == "dialogos" || arg == "dialogo" || arg == "dlg") {
        g_dlgOn = !g_dlgOn;
        Notice(std::string(u8"Traducción de diálogos: ") + onOff(g_dlgOn) + ".");
    } else if (arg == "claude" || arg == "google" || arg == "ia" || arg == "local") {
        g_engine = arg == "claude" ? kClaude : arg == "google" ? kGoogle : kLocal;
        std::lock_guard<std::mutex> lock(g_mx);
        g_cooling[kClaude] = g_cooling[kLocal] = false;
        if (g_engine == kClaude && !g_haveKey) NoticeLocked("No hay key de Claude (SAMP_TRANSLATE_KEY): sigo con el respaldo.", kTagError);
        else if (g_engine == kClaude && !g_apiDisabled.empty()) NoticeLocked(u8"Claude está apagado: " + g_apiDisabled, kTagError);
        else if (g_engine == kLocal && !g_haveLocal) NoticeLocked(u8"La IA no está configurada ([local] en el .ini): sigo con Google.", kTagError);
        else NoticeLocked("Motor: {FFFFFF}" + EngineLabel(g_engine) + (g_engine == kGoogle ? "" : "{E6E6E6}, con respaldo."));
        if (g_engine == kLocal && g_haveLocal) WarmLocal();
    } else if (tr::FindLang(arg)) {
        std::lock_guard<std::mutex> lock(g_mx);
        if (arg == g_myLang) {
            NoticeLocked(std::string(u8"El ") + LangLabel(arg) + u8" ya es tu idioma: usa /tr en, /tr pt o /tr es para el del servidor.",
                         kTagError);
            return;
        }
        g_serverLang = arg;
        g_cache.clear();  // traducciones de otro par de idiomas
        g_context.clear();
        NoticeLocked("Idiomas: {FFFFFF}" + PairLocked() + "{E6E6E6}.");
    } else if (arg == "stats") {
        std::lock_guard<std::mutex> lock(g_mx);
        // Precios de Claude Haiku 5.5 por millon de tokens: entrada 0.10, salida 0.50, cache leida 0.01, cache escrita 0.125.
        double usd = (g_total.in * 0.10 + g_total.out * 0.50 + g_total.cacheRead * 0.01 + g_total.cacheWrite * 0.125) / 1e6;
        char buf[240];
        snprintf(buf, sizeof buf, "Claude: %ld peticiones (%ld fallidas), aprox. US$%.4f. IA: %ld (%ld). Google: %ld (%ld).",
                 g_requests, g_failures, usd, g_localRequests, g_localFailures, g_googleRequests, g_googleFailures);
        NoticeLocked(std::string("SA-MP ") + g_ver->name + " - " + EngineLabel(g_engine) + " - " + PairLocked() + ".");
        NoticeLocked(buf);
    } else {
        std::lock_guard<std::mutex> lock(g_mx);
        NoticeLocked(u8"{FFFFFF}samp-translate{E6E6E6} · comandos (no llegan al servidor):");
        NoticeLocked(u8"{FFFFFF}/tr{E6E6E6} encender/apagar · {FFFFFF}/tr in{E6E6E6} / {FFFFFF}/tr out{E6E6E6} solo lo que llega / lo que envías");
        NoticeLocked(u8"{FFFFFF}/tr dialogos{E6E6E6} traducir o no los diálogos del servidor (ahora: " + std::string(onOff(g_dlgOn)) + ")");
        NoticeLocked(u8"{FFFFFF}/tr claude{E6E6E6} · {FFFFFF}/tr ia{E6E6E6} · {FFFFFF}/tr google{E6E6E6}  motor (ahora: " + EngineLabel(g_engine) + ")");
        NoticeLocked(u8"{FFFFFF}/tr en{E6E6E6} · {FFFFFF}/tr pt{E6E6E6} · {FFFFFF}/tr es{E6E6E6}  idioma del servidor (ahora: " + PairLocked() + ")");
        NoticeLocked(u8"{FFFFFF}/tr stats{E6E6E6} versión, motor y gasto · {FFFFFF}\\texto{E6E6E6} envía sin traducir");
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
    auto ini = [&](const char* section, const char* key, const char* def) {
        GetPrivateProfileStringA(section, key, def, buf, sizeof buf, g_iniPath);
        return std::string(buf);
    };
    g_model = ini("api", "model", "claude-haiku-5-5");
    std::string engineName = ini("api", "engine", "claude");
    g_engine = !_stricmp(engineName.c_str(), "google") ? kGoogle
               : !_stricmp(engineName.c_str(), "local") || !_stricmp(engineName.c_str(), "ia") ? kLocal : kClaude;
    std::string gender = ini("translate", "gender", "male");
    g_dlgOn = GetPrivateProfileIntA("translate", "dialogs", 1, g_iniPath) != 0;
    g_incomingWaitMs = GetPrivateProfileIntA("translate", "wait_ms", 3000, g_iniPath);
    if (g_incomingWaitMs < 500 || g_incomingWaitMs > 20000) g_incomingWaitMs = 3000;
    std::string myLang = ini("translate", "my_lang", "es"), serverLang = ini("translate", "server_lang", "en");
    if (!tr::FindLang(myLang) || !tr::FindLang(serverLang) || myLang == serverLang) {
        Log("Idiomas no validos (my_lang=%s server_lang=%s): uso es y en. Se puede: es, en, pt.", myLang.c_str(), serverLang.c_str());
        myLang = "es", serverLang = "en";
    }
    g_myLang = myLang, g_serverLang = serverLang;
    Log("Config: engine=%s model=%s gender=%s wait_ms=%lu dialogs=%d idiomas %s -> %s (de %s)", kEngineName[g_engine],
        g_model.c_str(), gender.c_str(), g_incomingWaitMs, g_dlgOn, serverLang.c_str(), myLang.c_str(), g_iniPath);

    std::string key;
    const char* where = tr::FindKey("SAMP_TRANSLATE_KEY", key);
    g_haveKey = where != nullptr;
    if (g_haveKey) Log("API key de Claude: encontrada en %s, %zu caracteres.", where, key.size());
    else Log("API key de Claude: NO encontrada (variable de usuario SAMP_TRANSLATE_KEY).");
    tr::Init(key, g_model, gender);
    SecureZeroMemory(key.data(), key.size());

    tr::LocalConfig local;
    local.url = ini("local", "url", "http://127.0.0.1:11434/v1/chat/completions");
    local.model = g_localModel = ini("local", "model", "hy-mt2");
    local.extra = ini("local", "extra", "");
    local.full = !_stricmp(ini("local", "mode", "simple").c_str(), "full");
    g_localBatch = GetPrivateProfileIntA("local", "batch", local.full ? 5 : 1, g_iniPath);
    if (g_localBatch < 1 || g_localBatch > kBatchMax) g_localBatch = 1;
    // Key de un servicio en la nube compatible con OpenAI: como la de Claude, nunca en archivos del juego.
    const char* aiWhere = tr::FindKey("SAMP_TRANSLATE_AI_KEY", local.key);
    std::string err;
    g_haveLocal = !local.model.empty() && tr::InitLocal(local, err);
    SecureZeroMemory(local.key.data(), local.key.size());
    if (g_haveLocal)
        Log("IA: %s, modelo %s, modo %s, lote %zu%s%s%s", local.url.c_str(), local.model.c_str(), local.full ? "full" : "simple",
            g_localBatch, aiWhere ? ", key en " : "", aiWhere ? aiWhere : "", local.extra.empty() ? "" : (", extra " + local.extra).c_str());
    else if (!local.model.empty()) Log("IA NO configurada: %s", err.c_str());
    if (g_haveLocal && g_engine == kLocal) WarmLocal();
    if (g_haveLocal && g_engine == kClaude)  // respaldo de Claude solo si la IA esta: si no, cada fallo la esperaria
        std::thread([] {
            std::string e;
            g_localAlive = tr::ProbeLocal(e);
            if (g_localAlive) Log("IA disponible como respaldo de Claude.");
            else Log("IA no disponible como respaldo (%s): el respaldo es Google.", e.c_str());
        }).detach();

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
    g_ver = FindSampVersion(entry);
    Log("samp.dll en %p tras %lu ms, entry 0x%lX: %s", g_samp, GetTickCount() - start, entry, g_ver ? g_ver->name : "desconocida");
    if (!g_ver) {
        Log("Version de SA-MP no soportada. Soportadas: 0.3.7-R1, R3, R3-1, R4, R5 y 0.3.DL-R1. Desactivado.");
        return 0;
    }

    // Antes de tocar nada: los primeros bytes de cada funcion y la referencia a CNetGame* dentro de CInput::Send.
    for (const auto& p : kSampPrologues) {
        BYTE* target = g_samp + g_ver->*p.offset;
        bool pristine = memcmp(target, p.bytes, p.size) == 0;
        bool hookedByOtherMod = target[0] == 0xE9;  // jmp: otro mod ya engancho aqui, MinHook lo encadena
        Log("%s en +0x%lX: bytes %02X %02X %02X %02X %02X%s", p.name, g_ver->*p.offset, target[0], target[1], target[2],
            target[3], target[4], pristine ? "" : hookedByOtherMod ? " (enganchado por otro mod, encadeno)" : " INESPERADOS");
        if (!pristine && !hookedByOtherMod) {
            Log("No engancho nada para no romper el juego. Desactivado.");
            return 0;
        }
    }
    BYTE* ref = g_samp + g_ver->inputSend + kSendRefNetGameAt;
    if (ref[0] != 0xA1 || *reinterpret_cast<DWORD*>(ref + 1) != reinterpret_cast<DWORD>(g_samp + g_ver->refNetGame)) {
        Log("CInput::Send no lee CNetGame* en +0x%lX como se esperaba. Desactivado.", g_ver->refNetGame);
        return 0;
    }

    // Registro del chat junto al chatlog.txt de SA-MP, que se sobreescribe en cada sesion.
    char docs[MAX_PATH];
    if (GetPrivateProfileIntA("chatlog", "save", 1, g_iniPath) &&
        SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docs))) {
        std::string dir = std::string(docs) + "\\GTA San Andreas User Files\\SAMP\\chatlogs";
        chatlog::Init(dir, std::string("SA-MP:    ") + g_ver->name + "\r\n");
        Log("Registro del chat en %s", dir.c_str());
    }

    start = GetTickCount();
    while (!Chat() || !Input()) Sleep(100);
    Log("CChat %p y CInput %p listos tras %lu ms", Chat(), Input(), GetTickCount() - start);

    struct {
        DWORD offset;
        void* detour;
        void** original;
    } hooks[] = {
        {g_ver->addEntry, (void*)&HookAddEntry, (void**)&g_origAddEntry},
        {g_ver->inputSend, (void*)&HookSend, (void**)&g_origSend},
        {g_ver->updateNetwork, (void*)&HookUpdate, (void**)&g_origUpdate},
        {g_ver->localChat, (void*)&HookChat, (void**)&g_origChat},
        {g_ver->dialogShow, (void*)&HookShow, (void**)&g_origShow},
        {g_ver->dialogClose, (void*)&HookClose, (void**)&g_origClose},
    };
    MH_STATUS st = MH_Initialize();
    for (auto& h : hooks)
        if (st == MH_OK) st = MH_CreateHook(g_samp + h.offset, h.detour, h.original);
    if (st == MH_OK) st = MH_EnableHook(MH_ALL_HOOKS);
    if (st != MH_OK) {
        Log("MinHook fallo: %s. Desactivado.", MH_StatusToString(st));
        return 0;
    }

    // Dos hilos entrantes: una traduccion lenta no deja a la siguiente pasarse de wait_ms. Pump muestra en orden igual.
    for (int i = 0; i < kInWorkers; ++i) std::thread(IncomingWorker).detach();
    std::thread(OutgoingWorker).detach();
    std::thread(DialogWorker).detach();
    Log("OK: traductor activo.");
    Log("Mods .asi cargados:");
    LogGameModules();
    std::lock_guard<std::mutex> lock(g_mx);
    int engine = g_engine;
    if (!UsableLocked(engine)) engine = engine == kClaude && g_localAlive && UsableLocked(kLocal) ? kLocal : kGoogle;
    NoticeLocked(std::string("{FFFFFF}samp-translate{E6E6E6} activo · SA-MP ") + g_ver->name + " · " + EngineLabel(engine) + u8" · " +
                 PairLocked());
    NoticeLocked(u8"{FFFFFF}/tr{E6E6E6} apaga · {FFFFFF}/tr ayuda{E6E6E6} comandos · {FFFFFF}\\texto{E6E6E6} envía sin traducir");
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
