#pragma once
// Registro del chat: un archivo por sesion, en una carpeta por servidor, que nunca se sobreescribe.
//   <base>\[BRASIL] WAR EM LAS VEGAS MINIGAMES PVP\2026-12-30 17.04.03.txt   (UTF-8)
// Lo traducido va con el original debajo. Solo se llama desde el hilo del juego (y Init antes de los hooks).
#include <string>

namespace chatlog {

// base: carpeta raiz (se crea si falta). header: lineas para la cabecera de cada archivo (UTF-8).
void Init(const std::string& base, const std::string& header);
// Una linea tal como se muestra (Windows-1252, con colores). original: lo que llego si se tradujo, o vacio;
// lang: su idioma. El archivo se abre con el "Connected to <servidor>" del cliente; lo anterior espera en memoria.
void Write(int type, const std::string& prefix, const std::string& shown, const std::string& original, const std::string& lang);
// Nombre de carpeta valido en Windows: sin colores ni \ / : * ? " < > |, espacios simples, sin punto final.
std::string SafeName(const std::string& server);

}  // namespace chatlog
