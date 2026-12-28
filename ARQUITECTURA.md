# SAMP Translate: arquitectura

Traductor en tiempo real dentro de SA-MP. Lo que llega por chat se ve en español. Lo que escribes en español sale en inglés.

## 1. Entorno de referencia

| Cosa | Valor |
|---|---|
| Juego | GTA San Andreas 1.0 US (`gta_sa.exe`, 32 bits) |
| SA-MP | **0.3.DL-R1** (entry point `0xFDB60`, string `0.3.DL-R1` en `samp.dll`) |
| Cargador ASI | Silent's ASI Loader (`vorbisFile.dll` + `vorbisHooked.dll`), además modloader y CLEO 5 |
| Otros mods que conviven | `cef.asi`, `coop.asi`, `CrashInfo.SA.asi`, `III.VC.SA.WindowedMode.asi` |
| Modo de video | Pantalla completa (`mode=3`), así que una ventana externa encima no se vería |
| Compilador | MSVC (VS 2022 Build Tools), objetivo **x86 32 bits** (gta_sa.exe es 32 bits) |

## 2. Idea general

Un solo archivo `samp-translate.asi` y su `samp-translate.ini` en la carpeta del juego. Todo pasa **dentro del chat normal de SA-MP**: sin ventanas, sin teclas raras.

- **Entrante (EN→ES):** cada línea se intercepta antes de dibujarse, se traduce y se muestra en español con el mismo color y formato.
- **Saliente (ES→EN):** escribes en la caja de chat normal (T o F6) en español y pulsas Enter. Se traduce y se envía en inglés. En los comandos de rol (`/me`, `/do`, `/s`, `/b`, `/w`…) se traduce solo el texto. Los demás comandos (`/ayuda`, `/pay`, `/engine`…) pasan intactos y al instante.

```
                     gta_sa.exe (proceso 32 bits)
┌──────────────────────────────────────────────────────────────────┐
│ samp.dll 0.3.DL-R1                                               │
│   CChat::AddEntry ──hook──► cola ENTRANTE (ordenada) ──┐         │
│   CInput::Send    ──hook──► cola SALIENTE (prioridad) ─┤         │
│                                                        ▼         │
│ samp-translate.asi                         hilos traductores     │
│   hook por frame (hilo principal) ◄─────── WinHTTP keep-alive    │
│    · muestra líneas traducidas en orden    ──► Claude API (HTTPS)│
│    · envía mensajes ya traducidos                                │
└──────────────────────────────────────────────────────────────────┘
```

Regla de oro: **el hilo del juego nunca espera a la red.** La red vive en hilos aparte. El juego solo toca colas, y en cada frame eso son microsegundos.

## 3. Componentes

### 3.1 Arranque

1. `DllMain`: solo guarda el handle del módulo. Nada pesado aquí, porque corre bajo el loader lock.
2. Instala un hook por frame en `gta_sa.exe` 1.0 US (`CTimer::Update`, `0x561B10`, a verificar en la fase 1). Corre en el hilo principal en cada frame.
3. En cada frame, mientras no exista `samp.dll`, no hace nada. Así, en un jugador o con SA-COOP, el mod no toca nada.
4. Cuando aparece `samp.dll`, revisa la versión por el entry point. Si no es DL-R1, se apaga sin tocar nada. Si lo es, espera a que exista el objeto de chat (puntero no nulo), lee el `.ini`, instala los hooks y arranca los hilos.
5. Si algo no cuadra (falta la key, otra versión, el prólogo de una función distinto al esperado), se desactiva, avisa con una línea en el chat y el juego sigue normal.

### 3.2 Hooks en samp.dll (MinHook)

| Función | Por qué ahí |
|---|---|
| `CChat::AddEntry(type, text, prefix, textColor, prefixColor)` | Por aquí pasa todo lo que se ve en el chat: servidor, jugadores, `/me`, errores. |
| `CInput::Send(const char*)` | Por aquí sale todo lo que escribes en la caja: texto y comandos. |

Los offsets de 0.3.DL-R1 salen de sampapi (BlastHack, MIT) y se **verifican desensamblando tu `samp.dll`** antes de activar nada. Además, en tiempo de ejecución se comparan los primeros bytes de cada función. Si no coinciden, no se instala el hook.

### 3.3 Entrante (EN→ES)

1. El hook de `AddEntry` deja pasar al instante:
   - las líneas que ya están en caché (servidor repetido),
   - las vacías o de solo símbolos y números,
   - todo, si la traducción está apagada.
2. El resto entra a la cola con `{seq, tipo, prefijo, colores, texto, deadline = ahora + 2.5 s}` y todavía no se muestra.
3. El hilo entrante junta lo que llegue en unos 80 ms (máximo 15 líneas) y hace **una sola petición** por lote.
4. En cada frame se liberan las líneas **en orden estricto**. La primera sale cuando ya tiene traducción o cuando vence su deadline; en ese caso sale el original en inglés. **Nunca se pierde un mensaje.**
5. Se llama al `AddEntry` original con el español. Si pasa de 143 caracteres, se parte en dos líneas por palabras.

Detalles:
- **Nombres:** el prefijo del chat de jugador (el nombre) nunca se manda a traducir.
- **Colores `{RRGGBB}` a mitad de línea:** se cambian por marcadores `⟦1⟧` y se restauran después. Si el modelo los rompe, se quitan y la línea queda en su color base.
- **Contexto:** con cada lote van las últimas unas 8 líneas ya traducidas. Así salen bien los pronombres, la jerga y la continuidad de la escena.
- **Tus propios mensajes:** cuando el servidor te devuelve tu mensaje en inglés, se reconoce por el mapa de lo que enviaste y se muestra tu español original. No gasta petición.
- **Codificación:** el chat de SA-MP usa Windows-1252. Se convierte entre 1252 y UTF-8 en los bordes, y las comillas tipográficas u otros caracteres raros se pasan a ASCII.
- **Caché persistente** (`samp-translate\cache.tsv`): los mensajes de servidor que se repiten salen al instante y sin costo.

### 3.4 Saliente (ES→EN)

Clasificación al pulsar Enter:

| Escribes | Qué pasa |
|---|---|
| `\texto` (prefijo de escape, configurable) | Se envía tal cual, sin el `\` |
| `/tr …` | Comando local del traductor; no llega al servidor |
| Comando que no es de rol (`/ayuda`, `/pay 3 500`, `/pagesize 20`) | Se envía al instante, sin traducir |
| Comando de rol de la lista del ini (`/me`, `/do`, `/s`, `/l`, `/b`, `/o`, `/r`, `/f`…) | Se traduce el texto. `/w` y `/pm` conservan el ID o nombre |
| Texto normal | Se traduce completo |

1. La caja de chat se cierra al instante. El **hilo saliente** es aparte y no hace cola detrás del entrante; traduce y, en el frame siguiente, llama al `Send` original con el inglés.
2. Si falla o tarda más de 4 s, **no se envía**, porque mandar español en un servidor English-only suele ser sancionable. Sale un aviso local: `[Traductor] No se envió: <tu texto>`.
3. SA-MP corta en 128 caracteres. Si la traducción es más larga, se parte en 2 mensajes con el mismo comando y `...` al final del primero.

Estilo que se le pide al modelo según el comando:
- `/me` y `/ame`: tercera persona sin sujeto ("saca su teléfono" → "takes out his phone"). El género del personaje sale del ini, para elegir his o her.
- `/do`: descripción del entorno.
- `/b` y `/o` (OOC): inglés casual de chat.
- Texto IC: inglés natural de rol, en el mismo registro que tu español.

### 3.5 Comandos locales `/tr` (nunca llegan al servidor)

| Comando | Acción |
|---|---|
| `/tr` | Enciende o apaga todo |
| `/tr in` / `/tr out` | Enciende o apaga solo el entrante o solo el saliente |
| `/tr claude` / `/tr google` | Cambia de motor (Google es gratis) |
| `/tr stats` | Peticiones, tokens y costo estimado de la sesión |

## 4. Motor de traducción: Claude API

Por qué no Google ni DeepL:
- Claude entiende el rol de SA-MP: `/me` en tercera persona, OOC, abreviaturas (brb, afk, ty, wyd) y jerga callejera.
- Usa el **contexto de la conversación**. Google y DeepL traducen cada línea suelta.
- Respeta los nombres propios y los marcadores de color.
- DeepL Free da 500k caracteres al mes, que se acaban en pocas horas de servidor lleno. Y no sabe nada de rol.

La petición es `POST https://api.anthropic.com/v1/messages` con **WinHTTP** (viene con Windows, TLS incluido, conexión keep-alive reutilizada):
- `system`: instrucciones fijas y un glosario de rol. Con 512 tokens o más se cachea con `cache_control`, así que sale más barato y más rápido.
- `messages`: el contexto reciente y las líneas numeradas.
- `output_config.format`: un JSON schema `{"t": [string, …]}`. La respuesta siempre se puede leer y trae una traducción por línea.
- Si `stop_reason` no es `end_turn` (`refusal`, `schema_enforcement_failed`, `max_tokens`) o el número de líneas no cuadra, se usa el original.

### Modelo (configurable en el ini, lo eliges tú)

| | Claude Opus 5.6 (`claude-opus-5-6`) | Claude Haiku 5.5 (`claude-haiku-5-5`) |
|---|---|---|
| Calidad | La más alta | Buena para frases de chat |
| Latencia | Mayor: el razonamiento no se puede apagar (se usa `effort: low`) | Menor: se puede desactivar el razonamiento |
| Precio (entrada / salida por 1M tokens) | $4 / $20 | $0.10 / $0.50 |
| Costo estimado con servidor lleno* | ~US$2–4 por hora | ~US$0.05–0.10 por hora |
| Nota | Requiere que la cuenta tenga retención de datos de 30 días | |

\* Supuesto: unas 1500 líneas por hora en lotes, alrededor de 600 peticiones. Con poca gente cuesta mucho menos. La latencia real se mide en la fase 3, antes de decidir.

**Decidido (27-dic-2026):** Claude Haiku 5.5, entrante solo en español (sin modo doble por defecto), español latino neutro.

**Credenciales:** hace falta una cuenta en la Claude Console (platform.claude.com, distinta de claude.ai), con saldo y una API key. La key va en la variable de entorno de usuario `SAMP_TRANSLATE_KEY`, fuera de la carpeta del juego. Así, un anti-cheat que escanee o suba archivos de esa carpeta no la encuentra. El nombre es propio a propósito: `ANTHROPIC_API_KEY` la leerían Claude Code y otras herramientas, que empezarían a cobrar a esa key. El ASI la lee con `GetEnvironmentVariable` y, si no la encuentra, de `HKCU\Environment`, por si el juego se abrió desde un launcher que ya estaba abierto antes de crear la variable. Ojo: esto no la oculta de código que corra dentro del propio juego, como un `.asi` anti-cheat. La protección real es una key dedicada con límite de gasto bajo en la Console. El log nunca imprime la key.

### Respaldo gratis: Google (sin cuenta)

Endpoint no oficial `translate.googleapis.com/translate_a/single?client=gtx`: sin key ni costo, puede dejar de funcionar.

- Se usa si no hay key, si Claude se apaga (key inválida o sin saldo) o durante 60 s tras un fallo pasajero de Claude.
- `/tr google` y `/tr claude` cambian de motor a mano; `[api] engine=google` en el ini lo deja fijo.
- Lo que el prompt hace en Claude, aquí lo hace el código (`TranslateGoogle` en `src/engine.cpp`):
  - Los `{RRGGBB}` y los trozos sin letras no se envían.
  - Nombres de 2-4 palabras con mayúscula (jugadores, autos, lugares), `/comandos` y teclas sueltas van como `ZQ1`, `ZQ2`... y se reponen después.
  - Jerga inglesa (`im`, `aight`, `brb`, `holmes`...) se expande antes de traducir; "hermano" vocativo sale como "bro".
  - `/me` se traduce con sujeto ("Él ...") y después se le quita.
  - Se conservan `** `, `> `, `(( `, ` ))` y la mayúscula o minúscula inicial del original.
- `selftest.exe --compare pares.tsv` traduce con Google las líneas de una sesión real para compararlas con Claude.

### IA local (cualquier servidor compatible con OpenAI)

- `[local] url` + `model` (+ `extra` JSON opcional). `POST` a `/v1/chat/completions`, sin streaming.
- Usa el mismo preparado que Google (`TranslatePlain` en `src/engine.cpp`): el modelo solo recibe texto plano con el prompt "Default Translation" de Hy-MT2, así sirven modelos chicos especializados en traducción.
- Quita `<think>…</think>` de modelos que razonan y las comillas que el modelo agrega si el original no tenía.
- Al arrancar se manda una traducción de calentamiento para que el servidor cargue el modelo antes del primer chat.
- Si falla, Google por 60 s y se vuelve a intentar. `[translate] wait_ms` sube la espera del entrante para PCs lentas.
- `local/Modelfile` crea `hy-mt2` en Ollama con la plantilla oficial de Tencent; la que Ollama genera sola para ese GGUF no pasa el texto al modelo.

## 5. Hilos y estabilidad

- **Hilo principal (juego):** los hooks y el bombeo por frame. No espera red ni hace I/O de disco.
- **Hilo entrante y hilo saliente:** WinHTTP síncrono, con timeouts cortos (conexión 3 s, total 6 s).
- Las colas van protegidas con mutex. A samp.dll solo se le llama desde el hilo principal, porque `CChat` no es thread-safe.
- Al cerrar el juego no se bloquea la salida esperando a la red.
- Hay un log en `samp-translate\log.txt`, sin la API key.

## 6. Archivos

Instalación (carpeta del juego):
```
samp-translate.asi          DLL x86
samp-translate.ini          key, modelo, comandos, opciones
samp-translate\cache.tsv    caché persistente
samp-translate\log.txt
```

Ejemplo de `samp-translate.ini`:
```ini
[api]
; la key NO va aqui: variable de entorno de usuario SAMP_TRANSLATE_KEY
model=claude-haiku-5-5        ; o claude-opus-5-6

[translate]
incoming=1
outgoing=1
spanish=latino                ; variante de español
gender=male                   ; his/her en /me
bypass=\                      ; prefijo para enviar sin traducir
max_wait_ms=2500              ; espera máxima de una línea entrante

[commands]
; comando:argumentos que NO se traducen antes del texto
rp=me:0,ame:0,do:0,ado:0,s:0,shout:0,l:0,low:0,b:0,o:0,ooc:0,r:0,f:0,d:0,w:1,pm:1,sms:1
```

Código fuente (este repo):
```
src\main.cpp        arranque, hook por frame, detección de samp, hooks
src\translate.cpp   colas, lotes, caché, WinHTTP y Claude
src\text.cpp        1252↔UTF-8, colores, cortes 128/144, parseo de comandos (con self-test)
third_party\        MinHook, nlohmann/json (un header)
build.bat           cl.exe x86 → samp-translate.asi
```

## 7. Riesgos

- **Anti-cheat:** es un `.asi` de chat, como los mods de timestamp o de chatbox. No da ventaja en el juego. Aun así, algunos servidores revisan los módulos cargados: lee las reglas del servidor.
- **Mods que hookean lo mismo** (`cef.asi`, mods de chat): MinHook encadena los hooks, pero hay que probarlo con tu combinación actual.
- **Retraso:** una línea nueva tarda alrededor de un segundo en aparecer, según el modelo. Las que están en caché salen al instante.
- **Privacidad:** el texto del chat, nombres de jugadores incluidos, se envía a la API de Anthropic.

## 8. Fases

1. **Esqueleto ASI:** carga, detección de DL-R1 y hook de `AddEntry` que solo antepone `[TR]`. Se prueba en un servidor, todavía sin red.
2. **Saliente sin red:** hook de `Send`, clasificador de comandos (con self-test) y reenvío diferido.
3. **Cliente Claude:** un `.exe` de prueba fuera del juego. Ahí se mide la latencia y el costo real de cada modelo.
4. **Integración:** colas, lotes, orden, deadline, caché y eco propio.
5. **Pulido:** `/tr`, cortes, colores, ini y log.
