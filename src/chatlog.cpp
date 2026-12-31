#define _CRT_SECURE_NO_WARNINGS
#include "chatlog.h"

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include "engine.h"

namespace chatlog {

namespace {

constexpr int kTypeDebug = 8;        // mensajes del cliente: "Connecting to ...", "Connected to ..."
constexpr size_t kMaxPending = 50;   // sin "Connected to" tras tantas lineas: se abre igual

std::string g_base, g_header, g_server, g_fallback = "Sin servidor";
std::vector<std::string> g_pending;
FILE* g_file;

std::string Clean(const std::string& cp1252) { return tr::Cp1252ToUtf8(tr::StripColors(cp1252)); }

void Open(const std::string& server) {
    if (g_file) fclose(g_file);
    g_file = nullptr;
    g_server = server;
    std::string dir = g_base + "\\" + SafeName(server);
    CreateDirectoryA(g_base.c_str(), nullptr);
    CreateDirectoryA(dir.c_str(), nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char name[64], start[64];
    snprintf(name, sizeof name, "\\%04d-%02d-%02d %02d.%02d.%02d.txt", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    snprintf(start, sizeof start, "%02d/%02d/%04d %02d:%02d:%02d", t.wDay, t.wMonth, t.wYear, t.wHour, t.wMinute, t.wSecond);
    if (!(g_file = fopen((dir + name).c_str(), "ab"))) return;
    std::string head = "\xEF\xBB\xBF" + std::string(u8"samp-translate · registro de chat\r\n") + "Servidor: " + Clean(server) +
                       "\r\n" + g_header + "Inicio:   " + start + "\r\n" + std::string(60, '=') + "\r\n\r\n";
    fputs(head.c_str(), g_file);
    for (const auto& l : g_pending) fputs(l.c_str(), g_file);
    g_pending.clear();
    fflush(g_file);
}

}  // namespace

void Init(const std::string& base, const std::string& header) {
    g_base = base;
    g_header = header;
}

void Write(int type, const std::string& prefix, const std::string& shown, const std::string& original, const std::string& lang) {
    if (g_base.empty()) return;
    std::string text = Clean(shown);
    if (text.find_first_not_of(' ') == std::string::npos) return;

    SYSTEMTIME t;
    GetLocalTime(&t);
    char stamp[16];
    snprintf(stamp, sizeof stamp, "[%02d:%02d:%02d] ", t.wHour, t.wMinute, t.wSecond);
    std::string line = stamp + (prefix.empty() ? "" : Clean(prefix) + " ") + text + "\r\n";
    if (!original.empty()) line += std::string(11, ' ') + lang + u8" › " + Clean(original) + "\r\n";

    if (type == kTypeDebug) {
        std::string plain = tr::StripColors(shown);
        if (plain.rfind("Connecting to ", 0) == 0) {  // "Connecting to 1.2.3.4:7777..." por si el nombre no llega
            g_fallback = plain.substr(14);
            while (!g_fallback.empty() && g_fallback.back() == '.') g_fallback.pop_back();
        } else if (plain.rfind("Connected to ", 0) == 0 && plain.substr(13) != g_server) {
            Open(plain.substr(13));  // reconectar al mismo servidor sigue en el mismo archivo
        }
    }
    if (!g_file) {
        g_pending.push_back(line);
        if (g_pending.size() < kMaxPending) return;
        Open(g_fallback);
        return;
    }
    fputs(line.c_str(), g_file);
    fflush(g_file);  // si el juego se cierra de golpe, el registro queda completo
}

std::string SafeName(const std::string& server) {
    std::string out;
    for (char c : tr::StripColors(server)) {
        bool bad = (unsigned char)c < 32 || strchr("\\/:*?\"<>|", c);
        if (bad) c = ' ';
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        out += c;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.size() > 80) out.resize(80);
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? "Sin nombre" : out;
}

}  // namespace chatlog
