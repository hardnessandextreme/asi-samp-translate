#pragma once
// Motor de traduccion: texto + clientes de Claude, Google y la IA (local o en la nube). No depende de SA-MP,
// asi que se prueba fuera del juego con tests/selftest.cpp.
#include <functional>
#include <string>
#include <vector>

namespace tr {

// ---------- idiomas ----------
struct Lang {
    const char* code;   // es, en, pt
    const char* name;   // para los modelos: "Latin American Spanish"...
    const char* label;  // para el jugador (UTF-8): "español"...
};
const Lang* FindLang(const std::string& code);  // nullptr si no se soporta

// ---------- texto (SA-MP usa Windows-1252; las APIs usan UTF-8) ----------
std::string Cp1252ToUtf8(const std::string& s);
std::string Utf8ToCp1252(const std::string& s);  // pasa comillas tipograficas, guiones largos y ... a ASCII
std::string StripColors(const std::string& s);   // quita los codigos {RRGGBB}
std::vector<std::string> ColorCodes(const std::string& s);
bool HasLetters(const std::string& s);           // false: linea vacia o solo simbolos/numeros
// Corta por palabras en trozos de <= max bytes. Cada trozo siguiente arranca con el ultimo color activo.
std::vector<std::string> SplitChat(const std::string& s, size_t max);
// Texto de un dialogo de SA-MP: f cambia cada trozo con letras (lineas \n y columnas \t); el resto queda igual.
std::string MapCells(const std::string& s, const std::function<std::string(const std::string&)>& f);
// El "apodo (ID):" del original queda tal cual en la traduccion. Si el modelo lo perdio (p. ej. se nego), el original.
std::string KeepNick(const std::string& original, const std::string& translated);

// Lo que escribe el jugador. kind vacio = no se traduce (comando que no es de rol, o sin texto).
// "/w 12 hola" -> cmd="w", head="12", body="hola", kind="ic".  "hola" -> cmd="", body="hola", kind="ic".
struct Outgoing {
    std::string cmd, head, body, kind;
};
Outgoing ParseOutgoing(const std::string& text);
std::string BuildOutgoing(const Outgoing& o, const std::string& body);  // "/w 12 " + body

// ---------- Claude ----------
// Busca una key en la variable de usuario name (entorno del proceso o HKCU\Environment). Devuelve donde, o nullptr.
const char* FindKey(const char* name, std::string& key);

struct Usage {
    long in = 0, out = 0, cacheRead = 0, cacheWrite = 0;
};

struct Request {
    bool outgoing = false;              // false: lo que llega (idioma del servidor -> el tuyo). true: lo que envias
    std::string from = "en", to = "es";  // codigos de FindLang
    std::string kind;                   // saliente: ic, me, do, ooc. Entrante: vacio (chat) o dialog
    std::vector<std::string> context;   // lineas recientes (UTF-8), solo para dar sentido
    std::vector<std::string> lines;     // lineas a traducir (UTF-8)
};

struct Result {
    bool ok = false;
    std::vector<std::string> lines;  // UTF-8, misma cantidad y orden que Request::lines
    std::string error;
    int status = 0;  // codigo HTTP (0 = no hubo respuesta)
    unsigned long ms = 0;
    Usage usage;
};

void Init(const std::string& apiKey, const std::string& model, const std::string& gender);
Result Translate(const Request& req);        // Claude
Result TranslateGoogle(const Request& req);  // Google gratis (sin key): respaldo cuando lo demas no esta

// ---------- IA (local o en la nube) ----------
// Cualquier servidor con la API de chat de OpenAI: Ollama, LM Studio, llama.cpp (llama-server), KoboldCpp, Jan...
// o un servicio en la nube compatible (con key).
struct LocalConfig {
    std::string url;    // endpoint completo, p. ej. http://127.0.0.1:11434/v1/chat/completions
    std::string model;  // nombre en ese servidor
    std::string extra;  // objeto JSON opcional que se mezcla en cada peticion ({"temperature":0.2}...); null borra un campo
    std::string key;    // opcional: Authorization: Bearer <key>
    // full: el modelo recibe el mismo prompt de rol que Claude (contexto, /me, colores, nombres) y responde JSON.
    // Para modelos generales medianos o grandes. Sin full: solo texto plano ya preparado (modelos de traduccion chicos).
    bool full = false;
};
// Llamar despues de Init. false + err si la url o extra no sirven.
bool InitLocal(const LocalConfig& cfg, std::string& err);
Result TranslateLocal(const Request& req);
// GET .../models: el servidor responde y la key sirve, sin cargar el modelo. false + err si no.
bool ProbeLocal(std::string& err);

}  // namespace tr
