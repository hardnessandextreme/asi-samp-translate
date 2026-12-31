# asi-samp-translate

Traductor de chat en tiempo real para **SA-MP**, como plugin `.asi`. Juega rol en servidores en inglés o portugués escribiendo en español (o al revés):

- Lo que llega por el chat se ve **en tu idioma**, con sus colores y formato.
- Lo que escribes en tu idioma se envía **en el idioma del servidor**.
- En los comandos de rol (`/me`, `/do`, `/s`, `/b`, `/pm`…) solo se traduce el texto. Los demás comandos pasan intactos.
- Los **diálogos** del servidor (menús, reglas, ayuda, registro) se ven traducidos: título, texto, filas y botones. Al elegir una fila, el servidor recibe el texto original, así que los menús siguen funcionando igual.
- Todo ocurre dentro del chat normal de SA-MP: sin ventanas externas ni teclas nuevas.

*English: real-time chat translator for SA-MP 0.3.7 (R1, R3, R4, R5) and 0.3.DL, as an ASI plugin. Translates between English, Spanish and Portuguese in both directions. Engines: Claude (paid, best), any OpenAI-compatible AI (local through Ollama/LM Studio, or free cloud tiers such as Gemini or Groq), or Google Translate (free). Falls back automatically when one fails.*

## Versiones de SA-MP

| Versión | Estado |
|---|---|
| 0.3.7-R1 | Soportada |
| 0.3.7-R3 y R3-1 | Soportada |
| 0.3.7-R4 | Soportada |
| 0.3.7-R5 | Soportada |
| 0.3.DL-R1 | Soportada |
| 0.3.7-R2 | No (su código de red está ofuscado) |

El mod reconoce la versión solo. Antes de tocar nada revisa los primeros bytes de cada función; si algo no coincide, se apaga sin enganchar nada y lo anota en `samp-translate.log`.

## Idiomas

Español, inglés y portugués de Brasil, en cualquier combinación. En `samp-translate.ini`:

```ini
[translate]
my_lang=es        ; tu idioma
server_lang=pt    ; el del servidor
```

En el juego, `/tr en`, `/tr pt` o `/tr es` cambian el idioma del servidor al momento. La jerga de chat se entiende en los dos sentidos: `brb`, `idk`, `aight` en inglés; `vc`, `tbm`, `blz`, `kkkk` en portugués.

## Motores de traducción

| Motor | Costo | Calidad |
|---|---|---|
| **Claude** (Haiku 5.5) | De pago, centavos por sesión (`/tr stats` muestra el gasto) | La mejor: entiende la jerga de rol y el contexto |
| **IA modo full** (modelo mediano o grande, o en la nube) | Gratis | Recibe el mismo prompt de rol que Claude. Con un buen modelo queda muy cerca |
| **IA modo simple** (Hy-MT2 en tu PC) | Gratis, sin límites, el texto no sale de tu PC | Más natural que Google; a veces inventa detalles |
| **Google** (sin cuenta) | Gratis | Literal pero casi nunca inventa. La más rápida |

Respaldo automático: **Claude → IA → Google**. Si Claude se queda sin saldo, sigues con la IA gratis sin hacer nada (si la IA respondía al abrir el juego); si la IA no responde, Google. El motor se elige con `engine=` en el `.ini` (`claude`, `ia`, `google`) o en el juego con `/tr claude`, `/tr ia`, `/tr google`.

## ¿Qué IA uso según mi PC?

GTA San Andreas casi no usa la tarjeta de video, así que el modelo tiene casi toda la VRAM para él.

| Tu PC | Modelo | `mode` | Cómo traduce |
|---|---|---|---|
| Sin tarjeta de video dedicada (laptop, gráficos Intel) | `hy-mt2` (1.1 GB) | `simple` | 0.6 s por línea en un i5 de 11.ª gen. Para calidad tipo Claude gratis, usa la nube (abajo) |
| GPU de 4–6 GB | `qwen3.5:4b` (3.3 GB) | `full` | Buena calidad de rol |
| GPU de 8 GB (RTX 3060/4060…) | `qwen3.5:9b` (6.6 GB) | `full` | Muy buena |
| GPU de 12–16 GB | `gemma4:12b` (8 GB) | `full` | Muy buena |
| GPU de 24 GB | `qwen3.5:27b` o `gemma4:31b` | `full` | Lo más cerca de Claude que corre en casa |
| Cualquier PC, con internet | Gemini o Groq (key gratis) | `full` | Muy buena y rápida, con cupo diario gratis |

Medido en este proyecto: `hy-mt2` en CPU, y `qwen3.5:4b` en modo full (traduce bien, pero en CPU sin GPU tarda 16–20 s por línea; con GPU baja a menos de un segundo). El resto de la tabla son recomendaciones por tamaño, sin medir.

## Instalación

1. Necesitas GTA San Andreas con una versión de SA-MP de la tabla y un cargador de ASI (Silent's ASI Loader, modloader…).
2. Descarga el zip de la [última versión](https://github.com/hardnessandextreme/asi-samp-translate/releases/latest).
3. Copia `samp-translate.asi` y `samp-translate.ini` a la carpeta del juego, junto a `gta_sa.exe`.
4. Pon tus idiomas en `[translate]` y elige el motor:
   - **Google (gratis):** no configures nada. Sin key ni IA, el mod usa Google.
   - **Claude (de pago):** crea una API key en la [Claude Console](https://platform.claude.com), sección API Keys (la API se paga aparte de la suscripción de claude.ai). Guárdala en una **variable de entorno de usuario** llamada `SAMP_TRANSLATE_KEY` y reinicia el juego. Desde PowerShell:

     ```powershell
     [Environment]::SetEnvironmentVariable("SAMP_TRANSLATE_KEY", "sk-ant-...", "User")
     ```

     También se puede desde Windows: busca "variables de entorno", abre "Editar las variables de entorno de esta cuenta" y pulsa "Nueva...".
   - **IA (gratis):** mira la sección siguiente.

Las keys **nunca** van en el `.ini` ni en archivos del juego, así que los anticheat que revisan la carpeta no las ven.

## IA en tu PC (Ollama)

El mod habla con cualquier programa que use la API de chat de OpenAI: Ollama, LM Studio, llama.cpp (`llama-server`), KoboldCpp, Jan…

**PC sin GPU — Hy-MT2 (modo simple):**

1. Instala [Ollama](https://ollama.com/download).
2. Abre una terminal en la carpeta `local` del zip y ejecuta `ollama create hy-mt2 -f Modelfile`. Descarga el modelo con la plantilla correcta (la que Ollama arma sola está rota).
3. En el `.ini`: `engine=ia`, y en `[local]` deja `model=hy-mt2` y `mode=simple` (vienen así). Sube `wait_ms=5000` si tu PC es lenta.

**PC con GPU — modelo general (modo full):**

1. Instala Ollama y baja el modelo de la tabla, por ejemplo `ollama pull qwen3.5:9b`.
2. En el `.ini`:

   ```ini
   [api]
   engine=ia

   [local]
   model=qwen3.5:9b
   mode=full
   ```

Ollama tiene que estar abierto mientras juegas (se abre solo con Windows). El mod apaga el "razonamiento" de los modelos que piensan antes de responder, porque tarda más que la espera del chat.

## IA gratis en la nube (para PCs sin GPU)

Servicios con API compatible con OpenAI y cupo diario gratis. Con `batch=15` cada petición lleva hasta 15 líneas, así que el cupo rinde. El texto del chat sale hacia ese servicio.

1. Crea una key gratis: [Google AI Studio](https://aistudio.google.com) (Gemini) o [GroqCloud](https://console.groq.com) (Groq).
2. Guárdala en la variable de usuario `SAMP_TRANSLATE_AI_KEY`:

   ```powershell
   [Environment]::SetEnvironmentVariable("SAMP_TRANSLATE_AI_KEY", "tu-key", "User")
   ```

3. En el `.ini` (ejemplo con Gemini; copia el nombre exacto del modelo desde AI Studio, por ejemplo el Flash-Lite actual):

   ```ini
   [api]
   engine=ia            ; o deja engine=claude: la IA entra sola cuando Claude no tenga saldo

   [local]
   url=https://generativelanguage.googleapis.com/v1beta/openai/chat/completions
   model=gemini-...-flash-lite
   mode=full
   batch=15
   ```

   Groq: `url=https://api.groq.com/openai/v1/chat/completions` y un modelo de su lista.

Los cupos gratis cambian seguido; si se acaban, el mod pasa a Google hasta el minuto siguiente y vuelve a probar.

## Uso en el juego

| Comando | Qué hace |
|---|---|
| `/tr` | Enciende o apaga el traductor |
| `/tr in` / `/tr out` | Solo lo que llega o solo lo que envías |
| `/tr dialogos` | Traduce o no los diálogos del servidor |
| `/tr claude` / `/tr ia` / `/tr google` | Cambia de motor |
| `/tr en` / `/tr pt` / `/tr es` | Cambia el idioma del servidor |
| `/tr stats` | Versión, motor, idiomas, peticiones y gasto |
| `/tr ayuda` | Lista de comandos |
| `\texto` | Envía el texto tal cual, sin traducir |

Un diálogo espera su traducción como el chat (`wait_ms`); si tarda más, sale como llegó y se cambia a la traducción cuando llega, mientras siga abierto. En los diálogos donde se escribe (contraseña, registro) no se cambia tarde, para no borrar lo que escribiste.

Si una traducción saliente falla, el mensaje **no se envía**: nunca sale tu idioma sin traducir por accidente. Los errores y tiempos quedan en `samp-translate.log`, en la carpeta del juego.

### Registro del chat

El `chatlog.txt` de SA-MP se borra cada vez que entras. El mod guarda todo el chat aparte, una carpeta por servidor y un archivo por sesión, que nunca se sobreescribe:

```
Documentos\GTA San Andreas User Files\SAMP\chatlogs\
  [BRASIL] WAR EM LAS VEGAS MINIGAMES PVP\
    2026-12-30 17.04.03.txt
```

```
[17:06:20] Fernando_c (12): jaja
           pt › Fernando_c (12): kkkkk
```

Lo traducido va con el original debajo. Para apagarlo: `save=0` en `[chatlog]`.

## Privacidad

El texto del chat se envía al motor activo para traducirlo: Anthropic (Claude), Google, el servicio de IA en la nube que configures, o tu propia IA local, que no sale de tu PC. No se envía nada más.

## Compilar

Requiere Visual Studio 2022 o sus Build Tools con C++ (x86).

```bat
build.bat          :: pruebas sin red y build\samp-translate.asi
build.bat live     :: además prueba traducciones reales con Google y Claude
set GTA_SA_DIR=C:\ruta\al\juego & build.bat   :: además lo copia al juego
```

- `build\selftest.exe --google`: traduce ejemplos con Google en los tres idiomas.
- `build\selftest.exe --ia modelo [url] [full]`: traduce ejemplos con tu IA.
- `build\selftest.exe --samp ruta\samp.dll`: dice si esa versión de SA-MP está soportada y revisa sus bytes.
- `build\selftest.exe --compare pares.tsv [modelo]`: traduce un archivo de líneas reales con Google o la IA y muestra los tiempos.

El diseño completo está en [ARQUITECTURA.md](ARQUITECTURA.md).

## Aviso

- Úsalo bajo tu responsabilidad. Algunos servidores prohíben ciertos mods; revisa sus reglas.
- El endpoint de Google no es oficial y podría dejar de funcionar.

## Créditos

- [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause), en `third_party/minhook`.
- [JSON for Modern C++](https://github.com/nlohmann/json) (MIT), en `third_party/nlohmann`.
- Offsets de SA-MP basados en [BlastHack sampapi](https://github.com/BlastHackNet/SAMP-API), completados y verificados con los clientes oficiales que distribuye [open.mp](https://open.mp).

Licencia: [MIT](LICENSE).
