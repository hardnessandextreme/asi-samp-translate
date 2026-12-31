#define _CRT_SECURE_NO_WARNINGS
// Pruebas del motor fuera del juego.
//   selftest.exe                  -> solo pruebas de texto (sin red, sin costo)
//   selftest.exe --google         -> ademas traduce ejemplos con Google (gratis)
//   selftest.exe --live           -> Google y tambien Claude (gasta centavos)
//   selftest.exe --samp samp.dll  -> revisa que esa version de SA-MP este soportada y sus bytes coincidan
//   selftest.exe --ia modelo [url] [full] -> traduce ejemplos con la IA (Ollama por defecto)
#include <windows.h>
#include <cassert>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../src/chatlog.h"
#include "../src/engine.h"
#include "../src/samp_versions.h"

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
    assert(FindLang("pt") && FindLang("es") && FindLang("en") && !FindLang("fr"));

    auto parts = SplitChat("{FF0000}uno dos tres cuatro cinco seis", 20);
    for (auto& p : parts) assert(p.size() <= 20);
    assert(parts.size() > 1 && parts[1].rfind("{FF0000}", 0) == 0);  // la continuacion conserva el color
    assert(SplitChat("corto", 143).size() == 1);
    std::string longWord(300, 'a');
    for (auto& p : SplitChat(longWord, 143)) assert(p.size() <= 143);
    // dialogo: cada linea y cada columna por separado; lo que no tiene letras no se toca
    assert(KeepNick("{F0F0F0}Betrayal. (96): {FFFFFF}I guess", "{F0F0F0}Traicion. (96): {FFFFFF}supongo") ==
           "{F0F0F0}Betrayal. (96): {FFFFFF}supongo");
    assert(KeepNick("{F0F0F0}known (106) (GLOBAL): hi", "{F0F0F0}conocido (106) (MUNDIAL): hola") ==
           "{F0F0F0}known (106) (GLOBAL): hola");
    assert(KeepNick("{F0F0F0}x (7): {FFFFFF}bad", "{F0F0F0}[Mensaje no traducido]") == "{F0F0F0}x (7): {FFFFFF}bad");
    assert(KeepNick("Welcome to the server", "Bienvenido al servidor") == "Bienvenido al servidor");
    assert(MapCells("{FFFFFF}Buy\t$500\nSell car\n\n123", [](const std::string& c) { return "<" + c + ">"; }) ==
           "<{FFFFFF}Buy>\t$500\n<Sell car>\n\n123");
    puts("texto: OK");
}

// Una sesion falsa en una carpeta temporal: carpeta por servidor, archivo por sesion, original bajo lo traducido.
static void TestChatlog() {
    assert(chatlog::SafeName("{B9C9BF}[BRASIL] WAR EM LAS VEGAS | MINIGAMES / PVP |") == "[BRASIL] WAR EM LAS VEGAS MINIGAMES PVP");
    assert(chatlog::SafeName("a:b*c?. ") == "a b c" && chatlog::SafeName(" ") == "Sin nombre");
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    std::string base = std::string(tmp) + "samp-translate-test-" + std::to_string(GetTickCount());
    chatlog::Init(base, "SA-MP:    0.3.7-R4\r\n");
    chatlog::Write(8, "", "{FFFFFF}SA-MP {B9C9BF}0.3.7-R4 {FFFFFF}Started", "", "");
    chatlog::Write(8, "", "Connecting to 135.148.159.205:7777...", "", "");
    chatlog::Write(8, "", "Connected to {B9C9BF}[BRASIL] WAR EM LAS VEGAS | MINIGAMES / PVP |", "", "");
    chatlog::Write(4, "", "Fernando_c {FFFFFF}(12): jaja", "Fernando_c {FFFFFF}(12): kkkkk", "pt");
    chatlog::Write(4, "", " ", "", "");  // en blanco: no se guarda
    std::string dir = base + "\\[BRASIL] WAR EM LAS VEGAS MINIGAMES PVP";
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*.txt").c_str(), &fd);
    assert(h != INVALID_HANDLE_VALUE);
    FindClose(h);
    std::string path = dir + "\\" + fd.cFileName, content;
    FILE* f = fopen(path.c_str(), "rb");
    assert(f);
    for (int c; (c = fgetc(f)) != EOF;) content += (char)c;
    fclose(f);
    assert(content.find("Servidor: [BRASIL] WAR EM LAS VEGAS | MINIGAMES / PVP |") != std::string::npos);
    assert(content.find("SA-MP 0.3.7-R4 Started") != std::string::npos);  // lo de antes de conectar tambien queda
    assert(content.find("Fernando_c (12): jaja\r\n") != std::string::npos);
    assert(content.find("pt \xE2\x80\xBA Fernando_c (12): kkkkk") != std::string::npos);
    printf("chatlog: OK (%s)\n", path.c_str());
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

// Saliente (outgoing) va de from a to; entrante, al reves de los idiomas del jugador.
static Request Sample(bool outgoing, const char* kind, const std::string& line, const char* from = nullptr, const char* to = nullptr) {
    Request r;
    r.outgoing = outgoing;
    if (outgoing) r.from = "es", r.to = "en";
    if (from) r.from = from;
    if (to) r.to = to;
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
                "Command: {B6AFA7}/trash [choice]",
                "{F0F0F0}known (106) (GLOBAL): {FFFFFF}selling a house",
                "{F0F0F0}Gantz. (153): {FFFFFF}level (5) is low"};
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
    assert(r.lines[8].rfind("{F0F0F0}known (106) (GLOBAL): ", 0) == 0);  // apodo antes del ID: no "conocido"
    assert(r.lines[9].rfind("{F0F0F0}Gantz. (153): ", 0) == 0 && r.lines[9].find("level") == std::string::npos);  // "level (5) is" si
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

    // Portugues <-> espanol
    Request pt = Sample(false, "", "", "pt", "es");
    pt.lines = {"Lucas Silva{F2EADE} diz: vc tem grana ai mano? kkkk",
                "* Lucas Silva tira o celular do bolso.",
                "{FF6347}Voc\xC3\xAA n\xC3\xA3o tem dinheiro suficiente."};
    Show("Google entrante pt->es", pt, true);
    r = TranslateGoogle(pt);
    assert(r.ok && r.lines[0].rfind("Lucas Silva{F2EADE} ", 0) == 0 && r.lines[0].find("kkkk") == std::string::npos);
    assert(r.lines[1].rfind("* Lucas Silva ", 0) == 0 && ColorCodes(r.lines[2]) == ColorCodes(pt.lines[2]));
    me = Sample(true, "me", "saca su tel\xE9" "fono y marca un n\xFA" "mero", "es", "pt");
    Show("Google saliente /me es->pt", me, true);
    r = TranslateGoogle(me);
    assert(r.ok && r.lines[0].rfind("Ele ", 0) != 0 && r.lines[0].rfind("ele ", 0) != 0);
    Show("Google saliente IC es->pt", Sample(true, "ic", "hermano, nos vemos en el banco en 5 minutos", "es", "pt"), true);
    me = Sample(true, "me", "tira o celular do bolso e liga pra algu\xE9m", "pt", "es");
    r = TranslateGoogle(me);
    Show("Google saliente /me pt->es", me, true);
    assert(r.ok && r.lines[0].rfind("\xC3\x89l ", 0) != 0 && r.lines[0].rfind("\xC3\xA9l ", 0) != 0);
}

static void TestLive() {
    std::string key;
    const char* where = FindKey("SAMP_TRANSLATE_KEY", key);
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
                "{FF6347}You don't have enough money to buy this.",
                "{F0F0F0}known (106) (GLOBAL): {FFFFFF}/poker 1m all in",
                "{F0F0F0}Xx_Mr.OMAR_xX (103): {FFFFFF}guys btw there is free limited time valkyire in roblox if anyone",
                "{FFFFFF}cares to grab it  "};  // mensaje largo partido en 2: no juntarlas
    Show("entrante", in);
    Show("entrante otra vez (cache del prompt)", in);

    Request me;
    me.outgoing = true;
    me.from = "es", me.to = "en";
    me.kind = "me";
    me.lines = {Cp1252ToUtf8("saca su tel\xE9" "fono y marca un n\xFA" "mero")};
    Show("saliente /me", me);

    Request dlg;  // un dialogo: titulo, filas y botones
    dlg.kind = "dialog";
    dlg.lines = {"Jobs", "Baggage handler {f0a000}3 players", "Select", "Cancel"};
    Show("dialogo", dlg);

    Request ic;
    ic.outgoing = true;
    ic.from = "es", ic.to = "en";
    ic.kind = "ic";
    ic.context = {"Mike Ross says: yo where u at"};
    ic.lines = {Cp1252ToUtf8("estoy en Grove Street, ven r\xE1pido que hay problemas")};
    Show("saliente IC", ic);

    Request pt;
    pt.from = "pt", pt.to = "es";
    pt.lines = {"Lucas Silva diz: vc tem grana ai mano? kkkk", "* Lucas Silva tira o celular do bolso."};
    Show("entrante pt->es", pt);
    Show("saliente /me es->pt", Sample(true, "me", "saca su tel\xE9" "fono y marca un n\xFA" "mero", "es", "pt"));
}

// Revisa un samp.dll en disco: version conocida, primeros bytes de cada funcion y RefNetGame.
static int CheckSamp(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return fprintf(stderr, "no puedo abrir %s\n", path), 1;
    std::vector<unsigned char> b;
    for (int c; (c = fgetc(f)) != EOF;) b.push_back((unsigned char)c);
    fclose(f);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(b.data() + reinterpret_cast<IMAGE_DOS_HEADER*>(b.data())->e_lfanew);
    const SampVersion* v = FindSampVersion(nt->OptionalHeader.AddressOfEntryPoint);
    if (!v) return printf("%s: entry 0x%lX, version NO soportada\n", path, nt->OptionalHeader.AddressOfEntryPoint), 1;
    auto* sec = IMAGE_FIRST_SECTION(nt);
    auto at = [&](unsigned long rva) -> const unsigned char* {
        for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
            if (rva >= sec[i].VirtualAddress && rva < sec[i].VirtualAddress + sec[i].SizeOfRawData)
                return b.data() + rva - sec[i].VirtualAddress + sec[i].PointerToRawData;
        return nullptr;
    };
    int bad = 0;
    for (const auto& p : kSampPrologues) {
        const unsigned char* code = at(v->*p.offset);
        bool ok = code && memcmp(code, p.bytes, p.size) == 0;
        bad += !ok;
        printf("  %-28s +0x%05lX %s\n", p.name, v->*p.offset, ok ? "OK" : "DISTINTO");
    }
    const unsigned char* ref = at(v->inputSend + kSendRefNetGameAt);
    bool refOk = ref && ref[0] == 0xA1 && *reinterpret_cast<const unsigned long*>(ref + 1) == nt->OptionalHeader.ImageBase + v->refNetGame;
    bad += !refOk;
    printf("  %-28s +0x%05lX %s\n%s: SA-MP %s, %s\n", "RefNetGame", v->refNetGame, refOk ? "OK" : "DISTINTO", path, v->name,
           bad ? "FALLA" : "soportada");
    return bad ? 1 : 0;
}

// Ejemplos con la IA: lo que llega y lo que envias, en los tres pares de idiomas.
static void TestIa(const char* model, const char* url, bool full) {
    Init("", "", "male");
    LocalConfig cfg;
    cfg.url = url ? url : "http://127.0.0.1:11434/v1/chat/completions";
    cfg.model = model;
    cfg.full = full;
    FindKey("SAMP_TRANSLATE_AI_KEY", cfg.key);  // como en el juego: IA en la nube
    std::string err;
    if (!InitLocal(cfg, err)) {
        fprintf(stderr, "%s\n", err.c_str());
        return;
    }
    bool alive = ProbeLocal(err);
    printf("ProbeLocal: %s %s\n", alive ? "responde" : "NO responde", alive ? "" : err.c_str());
    auto show = [](const char* title, const Request& req) {
        Result r = TranslateLocal(req);
        printf("\n== IA %s: %s en %lu ms (tokens in=%ld out=%ld)\n", title, r.ok ? "OK" : "FALLO", r.ms, r.usage.in, r.usage.out);
        if (!r.ok) return (void)printf("   error: %s\n", r.error.c_str());
        for (size_t i = 0; i < req.lines.size(); ++i)
            printf("   %s\n=> %s\n", Utf8ToCp1252(req.lines[i]).c_str(), Utf8ToCp1252(r.lines[i]).c_str());
    };
    Request in;
    in.context = {"Mike Ross says: yo where u at"};
    in.lines = {"John Smith{F2EADE} says: I'm at Grove Street, brb gotta grab my phone",
                "* Mike Ross pulls out a pack of cigarettes and lights one up.",
                "(( (21) Luis Fernandez{B6AFA7}: aight holmes wait me a lil ))"};
    show("en->es", in);
    show("es->en /me", Sample(true, "me", "saca su tel\xE9" "fono y marca un n\xFA" "mero"));
    show("es->en IC", Sample(true, "ic", "\xBF" "Qu\xE9 onda carnal, tienes la feria que me debes?"));
    Request pt = Sample(false, "", "", "pt", "es");
    pt.lines = {"Lucas Silva diz: vc tem grana ai mano? kkkk", "* Lucas Silva tira o celular do bolso."};
    show("pt->es", pt);
    show("es->pt /me", Sample(true, "me", "se rasca la cabeza y mira alrededor", "es", "pt"));
    show("es->pt OOC", Sample(true, "ooc", "perdon, se me fue el internet jaja", "es", "pt"));
}

// Compara Google con las traducciones de Claude de una sesion real.
// Entrada (Windows-1252, TSV): in|out <tab> kind <tab> original <tab> traduccion de Claude.
// Salida: la misma fila con la traduccion de Google al final.
// Motor: Google, o la IA local si se da modelo (selftest.exe --compare pares.tsv modelo [url]).
// Al final: tiempos por lote, para ver si alcanza el limite de 3 s del juego.
static void Compare(const char* path, const char* localModel, const char* url) {
    Init("", "", "male");
    std::string err;
    LocalConfig cfg;
    cfg.url = url ? url : "http://127.0.0.1:11434/v1/chat/completions";
    cfg.model = localModel ? localModel : "";
    if (localModel && !InitLocal(cfg, err)) {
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
    if (argc > 2 && strcmp(argv[1], "--samp") == 0) {
        int bad = 0;
        for (int i = 2; i < argc; ++i) bad += CheckSamp(argv[i]);
        return bad;
    }
    if (argc > 2 && strcmp(argv[1], "--ia") == 0)
        return TestIa(argv[2], argc > 3 && strcmp(argv[3], "full") ? argv[3] : nullptr,
                      strcmp(argv[argc - 1], "full") == 0), 0;
    TestText();
    TestChatlog();
    bool live = argc > 1 && strcmp(argv[1], "--live") == 0;
    if (live || (argc > 1 && strcmp(argv[1], "--google") == 0)) TestGoogle();
    if (live) TestLive();
    return 0;
}
