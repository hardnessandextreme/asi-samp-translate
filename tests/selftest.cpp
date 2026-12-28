// Pruebas del motor fuera del juego.
//   selftest.exe          -> solo pruebas de texto (sin red, sin costo)
//   selftest.exe --google -> ademas traduce ejemplos con Google (gratis)
//   selftest.exe --live   -> Google y tambien Claude (gasta centavos)
#include <cassert>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../src/engine.h"

using namespace tr;

static void TestText() {
    assert(StripColors("{FFFFFF}SA-MP {B9C9BF}0.3.DL") == "SA-MP 0.3.DL");
    assert(StripColors("{xyz} hola") == "{xyz} hola");
    assert(ColorCodes("* John{A08CB8} se rasca.").size() == 1);
    assert(!HasLetters(" "));
    assert(!HasLetters("{FFFFFF} 123 !!"));
    assert(HasLetters("\xE1"));  // a con tilde en Windows-1252

    assert(Cp1252ToUtf8("est\xE1") == "est\xC3\xA1");
    assert(Utf8ToCp1252("est\xC3\xA1") == "est\xE1");
    assert(Utf8ToCp1252("\xE2\x80\x9Chi\xE2\x80\x9D \xE2\x80\x94 ok\xE2\x80\xA6") == "\"hi\" - ok...");

    Outgoing o = ParseOutgoing("/me saca su telefono");
    assert(o.cmd == "me" && o.kind == "me" && o.body == "saca su telefono" && o.head.empty());
    o = ParseOutgoing("/W 12 ven aca");
    assert(o.cmd == "W" && o.kind == "ic" && o.head == "12" && o.body == "ven aca");
    assert(BuildOutgoing(o, "come here") == "/W 12 come here");
    o = ParseOutgoing("hola amigo");
    assert(o.cmd.empty() && o.kind == "ic" && BuildOutgoing(o, "hi friend") == "hi friend");
    assert(ParseOutgoing("/pay 3 500").kind.empty());  // no es de rol
    assert(ParseOutgoing("/me").kind.empty());         // sin texto
    assert(ParseOutgoing("/pm 5").kind.empty());       // solo el ID
    assert(ParseOutgoing("jaja").kind == "ic");
    assert(ParseOutgoing(":)").kind.empty());
    o = ParseOutgoing("/report 7 me esta matando sin rol");
    assert(o.kind == "ooc" && o.head == "7" && o.body == "me esta matando sin rol");
    assert(ParseOutgoing("/question por que no veo las calles").kind == "ooc");

    auto parts = SplitChat("{FF0000}uno dos tres cuatro cinco seis", 20);
    for (auto& p : parts) assert(p.size() <= 20);
    assert(parts.size() > 1 && parts[1].rfind("{FF0000}", 0) == 0);  // la continuacion conserva el color
    assert(SplitChat("corto", 143).size() == 1);
    std::string longWord(300, 'a');
    for (auto& p : SplitChat(longWord, 143)) assert(p.size() <= 143);
    puts("texto: OK");
}

static void Show(const char* title, const Request& req, bool google = false) {
    Result r = google ? TranslateGoogle(req) : Translate(req);
    printf("\n== %s: %s en %lu ms (HTTP %d) tokens in=%ld out=%ld cache_leidos=%ld cache_escritos=%ld\n", title,
           r.ok ? "OK" : "FALLO", r.ms, r.status, r.usage.in, r.usage.out, r.usage.cacheRead, r.usage.cacheWrite);
    if (!r.ok) {
        printf("   error: %s\n", r.error.c_str());
        return;
    }
    for (size_t i = 0; i < req.lines.size(); ++i)
        printf("   %s\n=> %s\n", Utf8ToCp1252(req.lines[i]).c_str(), Utf8ToCp1252(r.lines[i]).c_str());
}

static Request Sample(bool toEnglish, const char* kind, const std::string& line) {
    Request r;
    r.toEnglish = toEnglish;
    r.kind = kind;
    r.lines = {Cp1252ToUtf8(line)};
    return r;
}

static void TestGoogle() {
    Init("", "", "male");
    Request in;
    in.lines = {"Jake Morrison{F2EADE} says: Hey, stop right there. I need to ask you something.",
                "* Mike Ross pulls out a pack of cigarettes and lights one up.",
                "[MOTD]: {F2EADE}Always check #changelogs on discord to keep up with the new updates.",
                "{FF6347}You don't have enough money to buy this."};
    Request google = in;
    Show("Google entrante", google, true);
    Result r = TranslateGoogle(in);
    assert(r.ok && r.lines.size() == in.lines.size());
    for (size_t i = 0; i < in.lines.size(); ++i) assert(ColorCodes(r.lines[i]) == ColorCodes(in.lines[i]));  // colores intactos
    assert(r.lines[2].rfind("[MOTD]: {F2EADE}", 0) == 0);
    assert(r.lines[0].rfind("Jake Morrison{F2EADE} ", 0) == 0);  // nombres intactos
    assert(r.lines[2].find("Discord") != std::string::npos);
    assert(r.lines[1].rfind("* Mike Ross ", 0) == 0 && islower((unsigned char)r.lines[1][12]));  // "saca", no "Saca"
    Request rp;  // lineas reales de una sesion
    rp.lines = {"** Marcus Delgado{907EA5} twists the key, turning the engine of the Willard Majestic '82 off.",
                "(( (21) Luis Fernandez{B6AFA7}: brb bro wait me a lil ))",
                "(( PM from Marcus Delgado (32): im around el corona, meet around Pizza Stack. ))",
                "(Windows Open) Luis Fernandez{F2EADE} says: how much you have holmes",
                "> Jake Morrison pushes the trunk of the Bravado Manana closed.",
                "[Confirm]{B6AFA7} Click Tacos again to confirm.",
                "(( (32) Marcus Delgado{A69F98}: water them N ))",
                "Command: {B6AFA7}/trash [choice]"};
    Show("Google entrante (sesion)", rp, true);
    r = TranslateGoogle(rp);
    assert(r.ok);
    assert(r.lines[0].rfind("** Marcus Delgado{907EA5} ", 0) == 0 && islower((unsigned char)r.lines[0][26]));
    assert(r.lines[0].find("Willard Majestic") != std::string::npos);
    assert(r.lines[1].rfind("(( (21) Luis Fernandez{B6AFA7}:", 0) == 0 && r.lines[1].find(" ))") != std::string::npos);
    assert(r.lines[2].find("PM") != std::string::npos && r.lines[2].find("Marcus Delgado (32)") != std::string::npos);
    assert(r.lines[3].find("Luis Fernandez{F2EADE}") != std::string::npos);
    assert(r.lines[4].find("Jake Morrison") != std::string::npos && r.lines[4].find("Bravado Manana") != std::string::npos);
    assert(r.lines[5].find("Tacos") != std::string::npos && r.lines[5].find("again") == std::string::npos);
    assert(r.lines[3].find("(ventanas abiertas) ") == 0);  // no "(Windows abierto)"
    assert(r.lines[6].find(" N ))") != std::string::npos && r.lines[7].find("/trash") != std::string::npos);
    Request bro = Sample(true, "ic", "¿" "Como puedo conseguir un auto hermano?");
    Show("Google saliente hermano", bro, true);
    r = TranslateGoogle(bro);
    assert(r.ok && r.lines[0].find(", bro") != std::string::npos && r.lines[0].find("sister") == std::string::npos);
    r = TranslateGoogle(Sample(true, "ic", "yo veo el suelo negro"));
    assert(r.ok && r.lines[0].rfind("I ", 0) == 0);  // minuscula del original, pero "I" sigue mayuscula

    Request me = Sample(true, "me", "saca su tel\xE9" "fono y marca un n\xFA" "mero");
    Show("Google saliente /me", me, true);
    r = TranslateGoogle(me);
    assert(r.ok && r.lines[0].rfind("He ", 0) != 0 && r.lines[0].rfind("he ", 0) != 0);  // sin sujeto: el servidor pone el nombre
    Show("Google saliente IC", Sample(true, "ic", "estoy en Grove Street, ven r\xE1" "pido que hay problemas"), true);
}

static void TestLive() {
    std::string key;
    const char* where = FindKey(key);
    if (!where) {
        puts("No hay SAMP_TRANSLATE_KEY: omito la prueba en vivo.");
        return;
    }
    printf("key encontrada en %s\n", where);
    Init(key, "claude-haiku-5-5", "male");

    Request in;
    in.context = {"Mike Ross says: yo where u at"};
    in.lines = {"John Smith says: I'm at Grove Street, brb gotta grab my phone",
                "* Mike Ross pulls out a pack of cigarettes and lights one up.",
                "[MOTD]: {F2EADE}Always check #changelogs on discord to keep up with the new updates.",
                "{FF6347}You don't have enough money to buy this."};
    Show("entrante", in);
    Show("entrante otra vez (cache del prompt)", in);

    Request me;
    me.toEnglish = true;
    me.kind = "me";
    me.lines = {Cp1252ToUtf8("saca su tel\xE9" "fono y marca un n\xFA" "mero")};
    Show("saliente /me", me);

    Request ic;
    ic.toEnglish = true;
    ic.kind = "ic";
    ic.context = {"Mike Ross says: yo where u at"};
    ic.lines = {Cp1252ToUtf8("estoy en Grove Street, ven r\xE1pido que hay problemas")};
    Show("saliente IC", ic);
}

// Compara Google con las traducciones de Claude de una sesion real.
// Entrada (Windows-1252, TSV): in|out <tab> kind <tab> original <tab> traduccion de Claude.
// Salida: la misma fila con la traduccion de Google al final.
// Motor: Google, o la IA local si se da modelo (selftest.exe --compare pares.tsv modelo [url]).
// Al final: tiempos por lote, para ver si alcanza el limite de 3 s del juego.
static void Compare(const char* path, const char* localModel, const char* url) {
    Init("", "", "male");
    std::string err;
    if (localModel && !InitLocal(url ? url : "http://127.0.0.1:11434/v1/chat/completions", localModel, "", err)) {
        fprintf(stderr, "%s\n", err.c_str());
        return;
    }
    auto translate = [&](const Request& q) { return localModel ? TranslateLocal(q) : TranslateGoogle(q); };
    std::vector<unsigned long> times;
    FILE* f = fopen(path, "rb");
    if (!f) return;
    std::vector<std::vector<std::string>> rows;
    char buf[4096];
    while (fgets(buf, sizeof buf, f)) {
        std::vector<std::string> cols(1);
        for (char* c = buf; *c && *c != '\n' && *c != '\r'; ++c) {
            if (*c == '\t') cols.emplace_back();
            else cols.back() += *c;
        }
        if (cols.size() == 4) rows.push_back(cols);
    }
    fclose(f);
    for (size_t i = 0; i < rows.size();) {
        if (rows[i][0] == "out") {
            Outgoing o = ParseOutgoing(rows[i][2]);
            Request req = Sample(true, o.kind.c_str(), o.body);
            Result r = translate(req);
            times.push_back(r.ms);
            rows[i].push_back(r.ok ? BuildOutgoing(o, Utf8ToCp1252(r.lines[0])) : "FALLO " + r.error);
            ++i;
            continue;
        }
        Request req;  // entrantes en lotes, como en el juego
        size_t start = i;
        size_t batch = localModel ? 1 : 10;  // como en el juego
        while (i < rows.size() && rows[i][0] == "in" && req.lines.size() < batch) req.lines.push_back(Cp1252ToUtf8(rows[i++][2]));
        Result r = translate(req);
        times.push_back(r.ms);
        for (size_t k = start; k < i; ++k) rows[k].push_back(r.ok ? Utf8ToCp1252(r.lines[k - start]) : "FALLO " + r.error);
    }
    for (auto& row : rows) printf("%s\t%s\t%s\t%s\t%s\n", row[0].c_str(), row[1].c_str(), row[2].c_str(), row[3].c_str(), row[4].c_str());
    std::sort(times.begin(), times.end());
    if (!times.empty())
        fprintf(stderr, "%zu peticiones: mediana %lu ms, p90 %lu ms, max %lu ms\n", times.size(), times[times.size() / 2],
                times[times.size() * 9 / 10], times.back());
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);  // que un assert no se lleve la salida
    if (argc > 2 && strcmp(argv[1], "--compare") == 0)
        return Compare(argv[2], argc > 3 ? argv[3] : nullptr, argc > 4 ? argv[4] : nullptr), 0;
    TestText();
    bool live = argc > 1 && strcmp(argv[1], "--live") == 0;
    if (live || (argc > 1 && strcmp(argv[1], "--google") == 0)) TestGoogle();
    if (live) TestLive();
    return 0;
}
