#pragma once
// Motor de traduccion: texto + cliente de Claude. No depende de SA-MP, asi que se prueba
// fuera del juego con tests/selftest.cpp.
#include <string>
#include <vector>

namespace tr {

// ---------- texto (SA-MP usa Windows-1252; la API usa UTF-8) ----------
std::string Cp1252ToUtf8(const std::string& s);
std::string Utf8ToCp1252(const std::string& s);  // pasa comillas tipograficas, guiones largos y ... a ASCII
std::string StripColors(const std::string& s);   // quita los codigos {RRGGBB}
std::vector<std::string> ColorCodes(const std::string& s);
bool HasLetters(const std::string& s);           // false: linea vacia o solo simbolos/numeros
// Corta por palabras en trozos de <= max bytes. Cada trozo siguiente arranca con el ultimo color activo.
std::vector<std::string> SplitChat(const std::string& s, size_t max);

// Lo que escribe el jugador. kind vacio = no se traduce (comando que no es de rol, o sin texto).
// "/w 12 hola" -> cmd="w", head="12", body="hola", kind="ic".  "hola" -> cmd="", body="hola", kind="ic".
struct Outgoing {
    std::string cmd, head, body, kind;
};
Outgoing ParseOutgoing(const std::string& text);
std::string BuildOutgoing(const Outgoing& o, const std::string& body);  // "/w 12 " + body

// ---------- Claude ----------
// Busca la key en SAMP_TRANSLATE_KEY (entorno del proceso o HKCU\Environment). Devuelve donde, o nullptr.
const char* FindKey(std::string& key);

struct Usage {
    long in = 0, out = 0, cacheRead = 0, cacheWrite = 0;
};

struct Request {
    bool toEnglish = false;            // false: ingles -> espanol (entrante). true: espanol -> ingles (saliente)
    std::string kind;                  // solo saliente: ic, me, do, ooc
    std::vector<std::string> context;  // lineas recientes (UTF-8), solo para dar sentido
    std::vector<std::string> lines;    // lineas a traducir (UTF-8)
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
Result TranslateGoogle(const Request& req);  // Google gratis (sin key): respaldo cuando Claude no esta

// ---------- IA local ----------
// Cualquier servidor con la API de chat de OpenAI: Ollama, LM Studio, llama.cpp (llama-server), KoboldCpp, Jan...
// url: endpoint completo, p. ej. http://127.0.0.1:11434/v1/chat/completions. model: nombre en ese servidor.
// extra: objeto JSON opcional que se mezcla en cada peticion ({"temperature":0.2}, {"think":false}...).
// Llamar despues de Init. false + err si la url o extra no sirven.
bool InitLocal(const std::string& url, const std::string& model, const std::string& extra, std::string& err);
// Mismo preparado que Google (colores fuera, nombres protegidos, jerga expandida): el modelo solo traduce texto
// plano, asi sirven hasta modelos chicos hechos solo para traducir.
Result TranslateLocal(const Request& req);

}  // namespace tr
