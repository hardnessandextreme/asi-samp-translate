# asi-samp-translate

Traductor en tiempo real para **SA-MP 0.3.DL-R1**, como plugin `.asi`. Está pensado para hispanohablantes que juegan rol en servidores en inglés:

- Lo que llega por el chat se ve **en español**, con sus colores y formato.
- Lo que escribes **en español** se envía **en inglés**.
- En los comandos de rol (`/me`, `/do`, `/s`, `/b`, `/pm`…) solo se traduce el texto. Los demás comandos pasan intactos.

Todo ocurre dentro del chat normal de SA-MP: no hay ventanas externas ni teclas nuevas.

*English: real-time Spanish/English chat translator for SA-MP 0.3.DL-R1 (ASI plugin). Incoming chat is shown in Spanish and your Spanish messages are sent in English. It uses Claude (paid, best quality), a local AI model on your PC through any OpenAI-compatible server such as Ollama (free), or Google Translate (free).*

## Motores de traducción

| Motor | Costo | Calidad |
|---|---|---|
| **Claude** (Haiku 5.5) | De pago, centavos por sesión (`/tr stats` muestra el gasto) | Entiende la jerga de rol y el contexto de la conversación |
| **IA local** (en tu PC) | Gratis, sin límites, el texto no sale de tu PC | Con un modelo chico suena más natural que Google, pero a veces inventa detalles. Mejora con modelos más grandes si tu PC aguanta |
| **Google** (sin cuenta) | Gratis | Literal y rígida, pero casi nunca inventa. La más rápida |

Comparación con 311 líneas reales de una sesión de rol:

| Original | Claude | Google | IA local (Hy-MT2 1.8B) |
|---|---|---|---|
| ¿Qué crees que haces? | What do you think you're doing? | What do you think you do? | What do you think you're doing? |
| wassup with that shit | ¿qué onda con esa mierda? | que pasa con esa mierda | ¿qué pasa con esa mierda? |
| /me saca un billete de 5 arrugado… | a crumpled $5 bill… | a crumpled 5 bill… | a wrinkled 5-paise note… |

- El motor se elige con `engine=` en `samp-translate.ini` (`claude`, `local` o `google`), o en el juego con `/tr claude`, `/tr local` y `/tr google`.
- Si Claude o la IA local fallan, o no están configurados, el mod pasa solo a Google.

## Instalación

1. Necesitas GTA San Andreas con **SA-MP 0.3.DL-R1** y un cargador de ASI (Silent's ASI Loader, modloader…).
2. Descarga el zip de la [última versión](https://github.com/hardnessandextreme/asi-samp-translate/releases/latest).
3. Copia `samp-translate.asi` y `samp-translate.ini` a la carpeta del juego, junto a `gta_sa.exe`.
4. Elige el motor:
   - **Google (gratis):** no configures nada. Sin API key, el mod usa Google solo. Para usar siempre Google aunque tengas key, pon `engine=google` en `samp-translate.ini`.
   - **Claude (de pago):** crea una API key en la [Claude Console](https://platform.claude.com), sección API Keys. La API se paga aparte de la suscripción de claude.ai. Guárdala en una **variable de entorno de usuario** llamada `SAMP_TRANSLATE_KEY` y reinicia el juego. Desde PowerShell:

     ```powershell
     [Environment]::SetEnvironmentVariable("SAMP_TRANSLATE_KEY", "sk-ant-...", "User")
     ```

     También se puede desde Windows: busca "variables de entorno", abre "Editar las variables de entorno de esta cuenta" y pulsa "Nueva...".
     Deja `engine=claude` en el `.ini` (viene así).

   - **IA local (gratis):** mira la sección siguiente.

La key **nunca** va en el `.ini` ni en archivos del juego, así que los anticheat que revisan la carpeta no la ven. El `LEEME.txt` del zip trae estos pasos.

## IA local

El mod habla con cualquier programa de IA local que use la API de chat de OpenAI: Ollama, LM Studio, llama.cpp (`llama-server`), KoboldCpp, Jan… Cada quien elige el modelo que su PC pueda mover.

El modelo recibe solo texto limpio, igual que Google: el mod quita los colores, protege nombres, comandos y teclas, y expande la jerga. Por eso alcanza un modelo chico hecho solo para traducir.

**Recomendado para empezar: [Hy-MT2 1.8B](https://huggingface.co/tencent/Hy-MT2-1.8B-GGUF)** de Tencent (Apache-2.0, ~1.1 GB). En una laptop con un i5 de 11.ª generación, sin tarjeta de video dedicada, tarda 0.6 s por línea de chat (mediana; el 90 % baja de 1.5 s). Cada línea va en su propia petición y aparece apenas está lista.

1. Instala [Ollama](https://ollama.com/download).
2. Abre una terminal en la carpeta `local` del zip y ejecuta:

   ```bat
   ollama create hy-mt2 -f Modelfile
   ```

   Descarga el modelo y le pone la plantilla correcta. La que Ollama arma sola para este modelo está rota y le hace responder basura.
3. En el juego escribe `/tr local`, o déjalo fijo en `samp-translate.ini`:

   ```ini
   [api]
   engine=local

   [local]
   model=hy-mt2

   [translate]
   wait_ms=5000
   ```

   `model=hy-mt2` ya es el valor por defecto. `wait_ms` es cuánto se espera una traducción antes de mostrar el original en inglés; súbelo si tu PC es lenta.
4. Ollama tiene que estar abierto mientras juegas (se abre solo con Windows).

Si Ollama no está abierto o el modelo falla, el mod usa Google y vuelve a probar la IA local al minuto.

**Otro programa u otro modelo:** cambia `url` y `model` en `[local]`. Por ejemplo, LM Studio usa `url=http://127.0.0.1:1234/v1/chat/completions`. Los modelos más grandes traducen mejor pero tardan más. Para pasar parámetros propios del programa, usa `extra=` con un JSON, por ejemplo `extra={"temperature":0.2}`.

## Uso en el juego

| Comando | Qué hace |
|---|---|
| `/tr` | Enciende o apaga el traductor |
| `/tr in` / `/tr out` | Solo el entrante o solo el saliente |
| `/tr claude` / `/tr local` / `/tr google` | Cambia de motor |
| `/tr stats` | Peticiones y gasto de la sesión |
| `\texto` | Envía el texto tal cual, sin traducir |

Si una traducción saliente falla, el mensaje **no se envía**: nunca sale español sin traducir por accidente. Los errores y tiempos quedan en `samp-translate.log`, en la carpeta del juego.

## Privacidad

El texto del chat se envía al motor activo para traducirlo: Anthropic (Claude), Google o tu propia IA local, que no sale de tu PC. No se envía nada más.

## Compilar

Requiere Visual Studio 2022 o sus Build Tools con C++ (x86).

```bat
build.bat          :: pruebas sin red y build\samp-translate.asi
build.bat live     :: además prueba traducciones reales con Google y Claude
set GTA_SA_DIR=C:\ruta\al\juego & build.bat   :: además lo copia al juego
```

`build\selftest.exe --compare pares.tsv [modelo]` traduce un archivo de líneas reales con Google, o con la IA local si das un modelo, y muestra los tiempos.

El diseño completo está en [ARQUITECTURA.md](ARQUITECTURA.md): hooks en `samp.dll`, hilos, colas y el preparado del texto para Google y la IA local.

## Aviso

- Úsalo bajo tu responsabilidad. Algunos servidores prohíben ciertos mods; revisa sus reglas.
- El endpoint de Google no es oficial y podría dejar de funcionar.

## Créditos

- [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause), en `third_party/minhook`.
- [JSON for Modern C++](https://github.com/nlohmann/json) (MIT), en `third_party/nlohmann`.
- Offsets de SA-MP 0.3.DL-R1 basados en [BlastHack sampapi](https://github.com/BlastHackNet/SAMP-API).

Licencia: [MIT](LICENSE).
