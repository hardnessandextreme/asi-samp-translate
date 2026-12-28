# asi-samp-translate

Traductor en tiempo real para **SA-MP 0.3.DL-R1**, como plugin `.asi`. Está pensado para hispanohablantes que juegan rol en servidores en inglés:

- Lo que llega por el chat se ve **en español**, con sus colores y formato.
- Lo que escribes **en español** se envía **en inglés**.
- En los comandos de rol (`/me`, `/do`, `/s`, `/b`, `/pm`…) solo se traduce el texto. Los demás comandos pasan intactos.

Todo ocurre dentro del chat normal de SA-MP: no hay ventanas externas ni teclas nuevas.

*English: real-time Spanish/English chat translator for SA-MP 0.3.DL-R1 (ASI plugin). Incoming chat is shown in Spanish and your Spanish messages are sent in English. It uses Claude (paid, best quality) or Google Translate (free).*

## Motores de traducción

| Motor | Costo | Calidad |
|---|---|---|
| **Claude** (Haiku 5.5) | De pago, centavos por sesión (`/tr stats` muestra el gasto) | Entiende la jerga de rol y el contexto de la conversación |
| **Google** (sin cuenta) | Gratis | Buena para mensajes del servidor; floja con la jerga |

- Si hay una API key de Claude, se usa Claude y Google queda de respaldo.
- Si Claude falla, se queda sin saldo o no hay key, el mod pasa solo a Google.

## Instalación

1. Necesitas GTA San Andreas con **SA-MP 0.3.DL-R1** y un cargador de ASI (Silent's ASI Loader, modloader…).
2. Copia `samp-translate.asi` a la carpeta del juego, junto a `gta_sa.exe`.
3. Opcional: copia `samp-translate.ini.example` como `samp-translate.ini` para cambiar el motor, el modelo o el género de tu personaje.
4. Opcional, para usar Claude: crea una **variable de entorno de usuario** `SAMP_TRANSLATE_KEY` con tu API key de Anthropic, y reinicia el juego.
   - La key nunca va en el `.ini` ni en archivos del juego, así que los anticheat que revisan la carpeta no la ven.

## Uso en el juego

| Comando | Qué hace |
|---|---|
| `/tr` | Enciende o apaga el traductor |
| `/tr in` / `/tr out` | Solo el entrante o solo el saliente |
| `/tr claude` / `/tr google` | Cambia de motor |
| `/tr stats` | Peticiones y gasto de la sesión |
| `\texto` | Envía el texto tal cual, sin traducir |

Si una traducción saliente falla, el mensaje **no se envía**: nunca sale español sin traducir por accidente. Los errores y tiempos quedan en `samp-translate.log`, en la carpeta del juego.

## Privacidad

El texto del chat se envía al motor activo, Anthropic (Claude) o Google, para traducirlo. No se envía nada más.

## Compilar

Requiere Visual Studio 2022 o sus Build Tools con C++ (x86).

```bat
build.bat          :: pruebas sin red y build\samp-translate.asi
build.bat live     :: además prueba traducciones reales con Google y Claude
set GTA_SA_DIR=C:\ruta\al\juego & build.bat   :: además lo copia al juego
```

El diseño completo está en [ARQUITECTURA.md](ARQUITECTURA.md): hooks en `samp.dll`, hilos, colas y la protección de nombres en Google.

## Aviso

- Úsalo bajo tu responsabilidad. Algunos servidores prohíben ciertos mods; revisa sus reglas.
- El endpoint de Google no es oficial y podría dejar de funcionar.

## Créditos

- [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause), en `third_party/minhook`.
- [JSON for Modern C++](https://github.com/nlohmann/json) (MIT), en `third_party/nlohmann`.
- Offsets de SA-MP 0.3.DL-R1 basados en [BlastHack sampapi](https://github.com/BlastHackNet/SAMP-API).

Licencia: [MIT](LICENSE).
