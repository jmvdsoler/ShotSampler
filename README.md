# ShotSampler

![Gratis](https://img.shields.io/badge/precio-gratis-brightgreen) ![Windows x64](https://img.shields.io/badge/Windows-x64-blue) ![VST3](https://img.shields.io/badge/formato-VST3%20instrumento-orange) ![Licencia AGPL-3.0](https://img.shields.io/badge/licencia-AGPL--3.0-lightgrey)

Instrumento **VST3 gratuito** para FL Studio (Windows x64): un *layer / sampler* de hasta 30 samples con
**choke con fade**, **ventana de doble golpe**, **modo secuencial o random**, **gate por nota**,
**Resample / Stretch (vocoder de fase con bloqueo de fase)**, **Trim con corte físico del sample (estilo FL Studio)**
y edición individual integrada en una sola ventana. **Gratis.**

- Motor y UI: **C++20 + JUCE 8.0.15** (CMake, MSVC).
- Formato: **VST3 instrumento** (categorías *Instrument / Sampler*). También se compila una app
  Standalone para probar fuera de FL Studio.
- Sin dependencias externas en tiempo de ejecución.

![Interfaz de ShotSampler](docs/screenshot.png)

## Apoya el proyecto (ShotSampler es gratis)

**ShotSampler es 100 % gratuito**: sin registro, sin límites de uso y sin compras. Si te resulta útil,
la mejor forma de apoyarlo es descargar y usar mi app **AMI: MIDI Instruments**, un controlador MIDI
con varios instrumentos por USB o WiFi, ideal para FL Studio:

[![AMI: MIDI Instruments en Google Play](https://img.shields.io/badge/Google%20Play-AMI%3A%20MIDI%20Instruments-3DDC84?logo=googleplay&logoColor=white)](https://play.google.com/store/apps/details?id=com.jairosoler.ami)

👉 **[Descargar AMI: MIDI Instruments en Google Play](https://play.google.com/store/apps/details?id=com.jairosoler.ami)**

Recomiéndala a otros músicos y compártela: ese apoyo ayuda a que siga publicando herramientas
gratuitas como ShotSampler. ¡Gracias!

---

## 1. Instalación en FL Studio (fácil)

### Opción A — Instalador automático (recomendada)

1. Descarga **[ShotSampler-v1.2.2-Windows-x64.zip](https://github.com/jmvdsoler/ShotSampler/releases/download/v1.2.2/ShotSampler-v1.2.2-Windows-x64.zip)** (o descarga el repositorio y descomprímelo).
2. **Cierra FL Studio por completo.**
3. Descomprime el ZIP en una carpeta y ejecuta **`Instalar en FL Studio.cmd`**.
4. Acepta el aviso de permisos de administrador (UAC): el instalador copia `ShotSampler.vst3` a
   `C:\Program Files\Common Files\VST3\ShotSampler.vst3` y comprueba que la copia se completó.
5. Abre FL Studio → **Opciones → Gestionar plugins** → *Find plugins / rescanear*. El plugin aparece
   como generador VST3 llamado **ShotSampler**.
6. En el Channel Rack: **+ → Installed → ShotSampler** (o desde el navegador, en
   *Plugin database → Installed → Generators → VST3 → ShotSampler*).

> **Aviso de Windows SmartScreen:** el plugin y el instalador no están firmados con un certificado de
> pago, así que Windows puede mostrar «Windows protegió tu PC». Es normal en plugins independientes:
> pulsa *Más información → Ejecutar de todas formas*. El instalador es un `.cmd` + `.ps1` de texto
> visible (puedes revisarlo en `dist/`).

### Opción B — Instalación manual

Cierra FL Studio y copia la carpeta `ShotSampler.vst3` (de `dist/` o del ZIP) a
`C:\Program Files\Common Files\VST3\` con permisos de administrador. Después rescannea en FL Studio.

### Desinstalar / actualizar

- **Actualizar:** cierra FL Studio y ejecuta de nuevo `Instalar en FL Studio.cmd` con la versión nueva.
- **Desinstalar:** borra la carpeta `C:\Program Files\Common Files\VST3\ShotSampler.vst3` o ejecuta
  `powershell -ExecutionPolicy Bypass -File dist\Instalar-ShotSampler.ps1 -Uninstall`.
- FL Studio 2026 solo escanea por defecto `C:\Program Files\Common Files\VST3` y
  `C:\Program Files (x86)\Common Files\VST3` (comprobado en su log del Plugin Manager;
  `C:\ProgramData\VST3` **no** lo escanea), por eso el instalador usa la primera.
- La app **Standalone** (`dist\ShotSampler Standalone.exe`) es opcional y no necesita instalación.
- Si actualizas desde el código: cierra FL Studio (mientras `FL64.exe` está abierto, Windows bloquea el
  archivo del plugin), ejecuta `build.ps1` y luego `dist\Instalar en FL Studio.cmd`.

## 2. Cómo funciona

- **Un instrumento, hasta 30 samples:** arrastra samples a la ventana (o pulsa *+ Añadir*). Cada uno
  ocupa un slot con su color, su onda y sus propios parámetros; el estado del plugin **incrusta el audio
  original**, los parámetros y el orden, así que el proyecto abre aunque muevas o borres los archivos.
- **Disparo por nota:** cualquier nota MIDI dispara un sample. **C5 (MIDI 60)** suena a pitch original y
  el resto de notas siguen el tracking cromático; el pitch se puede ajustar por sample en semitonos y
  cents.
- **Secuencial o Random:** en secuencial recorre `1→2→…→N→1`; en Random usa una *bolsa aleatoria*
  (baraja todos los samples sin repetir ninguno hasta agotarla y nunca el mismo dos veces seguidas), con
  la opción *Permitir repetir* para azar puro. *Permitir repetir* solo se habilita cuando **Random**
  está activado; con Random apagado aparece deshabilitado y no responde a clics.
- **Choke con fade y doble golpe:** al disparar un sample nuevo, las voces anteriores se apagan con un
  fade de coseno (`Fade entre samples`, 0–500 ms) mientras el nuevo entra al 100 %, sin fade-in. Si el
  disparo cae dentro de la *Ventana de doble golpe* (0–300 ms), la voz anterior usa solo un micro-fade
  anti-click de ~3 ms; con Fade OFF el corte es seco. Hay 32 voces en un pool sin locks.
- **Resample vs Stretch:** *Resample* es varispeed con interpolación sinc polifásica y anti-alias (cambia
  pitch y duración). *Stretch* usa un vocoder de fase con bloqueo de fase por picos + sinc (cambia pitch
  manteniendo la duración, o duración manteniendo pitch, con *Time* bipolar **−200…0…+200 %**, donde
  `0` = duración original).
- **Gate, Trim, Reverse y más:** gate por nota con release global; un único knob **Trim** (0–100 %,
  estilo FL Studio) que **corta físicamente el sample** (no mueve los tiradores): quita el silencio
  del inicio y del final y la onda se recalcula sobre el sample recortado, con *Start / End* siempre
  en sus extremos; interruptor **Aplicar a todos** dentro de la tarjeta del **Trim** (debajo del knob)
  para poner el mismo Trim % en todos los samples a la vez; otro **Aplicar a todos** en la columna
  derecha (junto a **Modo**) que enlaza **Modo (Resample/Stretch), Reverse y Gate**; reverse, trim
  manual con tiradores *Start / End*, ganancia, pan, randomizadores de inicio (**Inicio RND** con
  anti-click automático de ~3 ms e interruptor **Permitir clic**) y de final (**Fade RND**, con máximo
  proporcional al 100 % de la duración del sample y mínimo de 500 ms, más **Curva RND** para hacer el
  fade-out más pronunciado), velocity y master.
- **Motor en tiempo real:** el hilo de audio no asigna memoria, no bloquea y no hace E/S; el audio
  decodificado es inmutable, la ventana de recorte del sample se publica con un único atómico de
  64 bits, las voces retiradas se liberan tras 3 s de gracia y el orden se publica con un *seqlock*.
- **Verificación:** 931 comprobaciones offline, pluginval strictness 5 (SUCCESS) y un banco de métricas
  de artefactos para Stretch/Resample (ver sección 5).
- **Código abierto:** licencia **AGPL-3.0**, avisos de terceros en
  [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) y guía de contribución en
  [`CONTRIBUTING.md`](CONTRIBUTING.md).

## 3. Uso rápido

1. Arrastra samples desde el navegador de FL Studio (o del Explorador de Windows) a la ventana del
   plugin, o pulsa **+ Añadir**. Se ordenan solos por nombre (orden natural: `Kick 2` antes que
   `Kick 10`), cada uno recibe un color aleatorio y como máximo hay 30. Cada sample se **recorta
   automáticamente** al cargar con el knob **Trim** (50 % por defecto): el silencio del inicio y del
   final se **corta del propio sample**, la onda se recalcula sobre el sample recortado y los
   tiradores *Start / End* quedan en sus extremos (no se mueven). Si aún queda silencio o ruido de
   fondo, sube **Trim** (hasta 100 %); con `0 %` el sample se reproduce completo. Para poner el mismo
   Trim % en todos los samples a la vez, activa **Aplicar a todos** (en la tarjeta del Trim, debajo del
   knob; el otro **Aplicar a todos** de la columna derecha enlaza Modo, Reverse y Gate): se aplica al
   momento el valor del sample seleccionado a toda la lista y, mientras esté activo, girar **Trim**
   cambia todos a la vez (los samples nuevos heredan ese valor). También puedes afinar a mano con
   los tiradores *Start / End*. **Quitar todo** (junto a
   *+ Añadir*) vacía la lista completa tras pedir confirmación. Formatos: WAV, AIFF, FLAC, MP3, OGG
   y **WavPack (`.wv`)**, el formato de los packs de FL Studio (p. ej. `Data\Patches\Packs\...`).
   Para reordenar la lista a mano, **arrastra una fila** y suéltala en la posición deseada (se muestra
   una línea naranja de inserción): al hacerlo la lista pasa a **orden manual** (los samples nuevos se
   añaden al final en lugar de reordenarse por nombre). Para volver al orden automático por nombre:
   clic derecho sobre cualquier fila → **Reordenar por nombre (automático)**. El orden manual (y el
   modo) se guarda en el proyecto.
   La ventana es **redimensionable** (arrastrando la esquina inferior derecha o desde el marco del
   host): mínimo 980×640, hasta 1900×1200; la lista se ensancha hasta 400 px y la onda y los paneles
   crecen con la ventana.
2. Cualquier nota dispara **un** sample. **C5** (MIDI 60, la nota por defecto del Step Sequencer) suena
   a pitch original; otras notas cambian el pitch siguiendo el MIDI.
3. **Clic en una fila** = seleccionar + escuchar (audition). Clic en la onda = escuchar.
   **×** a la derecha de cada fila = eliminar ese sample individualmente (si borras el que está
   seleccionado, la selección pasa automáticamente al vecino; el borrado doble accidental está
   bloqueado porque el segundo clic de un doble clic no repite la acción).
   **Clic derecho** en una fila = Escuchar / Reemplazar archivo / Reiniciar parámetros / Eliminar.
4. Los knobs de la derecha editan el sample seleccionado; los cambios se guardan solos en el estado
   del plugin (no hay ventanas por sample ni botón de guardar). **Doble clic** o **clic con el botón
   central del ratón (botón del scroll)** sobre un knob lo devuelve a su valor por defecto; en los
   tiradores *Start / End* de la onda ambos gestos reinician el tirador (Start → 0, End → 1).

### Barra global (arriba)

| Control | Qué hace |
|---|---|
| **Random** (interruptor) | ON = aleatorio; OFF = secuencial `1→2→…→N→1`. |
| **Permitir repetir** | **Solo disponible con Random activado** (con Random apagado el interruptor aparece atenuado y no se puede pulsar). OFF = *bolsa aleatoria*: no se repite ningún sample hasta que hayan sonado todos y nunca sale el mismo dos veces seguidas. ON = azar puro: cualquier sample en cada disparo, pudiendo repetirse. |
| **Fade entre samples** | ON = al disparar un sample nuevo, los anteriores se apagan con el *Fade* y el nuevo entra al 100 % (sin fade-in). OFF = corte seco instantáneo. |
| **Fade** (0–500 ms, def. 30) | Duración del fade-out del sample anterior. |
| **Doble golpe** (0–300 ms, def. 80) | Si el disparo llega dentro de esta ventana respecto al disparo anterior (doble kick / hat), el sample anterior usa solo un micro-fade anti-click de ~3 ms en lugar del fade completo. `0` lo desactiva. |
| **Release** (0–500 ms, def. 10) | Fade de release al soltar una nota con *Gate*. |
| **Velocity** (0–100 %, def. 70) | Cuánto afecta la velocity MIDI al volumen (100 % → lineal; 0 % → se ignora). |
| **Master** (±dB) | Volumen general de salida. |
| **Inicio RND** (0–200 ms, def. 0) | Randomizador de inicio para todos los samples: en cada disparo el sample empieza entre 0 y X ms **más adelante** que el tirador de *Start*, con un valor aleatorio nuevo cada vez (uniforme). No mueve el tirador ni cambia la onda; el offset se aplica solo en ese disparo y nunca pasa del tirador de *End* (si el rango es mayor que la región recortada, se limita a su último sample). En la onda, la zona rayada «RND X ms» muestra el rango posible. Con **Permitir clic** desactivado (por defecto), cada arranque aleatorio lleva un micro-fade-in de coseno realzado de **~3 ms** que evita el chasquido sin notarse como fade. `0` = desactivado (sin offset ni anti-click). |
| **Permitir clic** (interruptor, dentro de la tarjeta de Inicio RND) | **Solo disponible con Inicio RND > 0** (con Inicio RND en 0 aparece atenuado y no responde a clics). OFF (defecto) = anti-click automático de ~3 ms al arrancar en el punto aleatorio. ON = el sample arranca a nivel pleno en el punto aleatorio, permitiendo el clic a propósito. Se guarda en el proyecto (estado v10). |
| **Fade RND** (0–máx. proporcional, def. 0) | Randomizador de final para todos los samples: en cada disparo, los últimos 0–X ms antes del tirador de *End* hacen un **fade-out de duración aleatoria** (uniforme entre 0 y X ms) con curva de coseno realzado (o la forma que marque **Curva RND**), que siempre termina justo en el *End*. El máximo del knob es **proporcional a la duración del sample seleccionado: 100 % de su duración con un mínimo de 500 ms** (tope de seguridad 600 s); se recalcula al seleccionar otro sample y al cambiar **Trim**. Ejemplos: sample de 3 s → hasta 3000 ms (media muestra); sample de 15 s → hasta 15000 ms; samples de ≤ 0,5 s → rango clásico 0–500 ms. El valor guardado no se recorta al seleccionar un sample corto (solo se muestra limitado a su rango) y el motor limita cada disparo al máximo del sample que suena. El ataque y el resto del sample suenan a nivel completo; el fade se mide en tiempo del sample (como los tiradores), así que con *Time* al 120 % el fade dura 1,2× en tiempo real, y en modo Reverse se aplica al final de la reproducción. En la onda, la zona rayada «FADE RND X ms» (a la izquierda de *End*; junto a *Start* si el sample está en Reverse) usa el mismo límite proporcional. `0` = desactivado. |
| **Curva RND** (0–100 %, def. 0) | Forma del fade-out de **Fade RND**: `0 %` = coseno realzado suave (comportamiento clásico); cuanto más alto, **más pronunciado** es el fade (empieza a caer antes y baja más rápido en la misma duración). Matemáticamente la curva de coseno se eleva a `1 + 3·curva/100` (1× en 0 %, 4× en 100 %); la duración aleatoria de Fade RND no cambia. **Solo está habilitado si Fade RND > 0**; con Fade RND en 0 aparece atenuado, no responde a clics y no afecta al sonido. |

### Controles por sample (panel inferior derecho)

| Control | Rango | Notas |
|---|---|---|
| **Ganancia** | −24 … +12 dB | |
| **Pan** | L 100 … C … R 100 | Ley de pan equal-power. |
| **Pitch** | −24 … +24 semitonos | Se suma a la nota MIDI (C5 = 0). |
| **Cents** | −100 … +100 | Ajuste fino. |
| **Time** | −200 … 0 … +200 % (def. **0**) | Solo activo en **Stretch** (en Resample la duración va ligada al pitch). Es bipolar: **`0` = duración original**. Valores positivos alargan linealmente: `+50 %` = 150 % de duración, `+200 %` = 300 % (3× más largo). Valores negativos acortan: `-50 %` = 50 % de duración, `-99 %` = 1 %, y de `-100` a `-200` la duración baja de forma geométrica desde ~1 % hasta **0,1 %** (para moldear/acortar mucho samples largos; el motor recorta la salida exactamente a esa duración). El pitch se mantiene. Se guarda el porcentaje real de tiempo (0,1–300 %), así que los proyectos antiguos con Time 50–200 % abren con la misma duración (p. ej. el antiguo `50 %` se muestra como `-50 %`). |
| **Modo** | Resample / Stretch | *Resample*: varispeed con interpolación sinc polifásica y anti-alias al subir pitch (cambia pitch y duración). *Stretch*: vocoder de fase con bloqueo de fase por picos + resample sinc (cambia pitch manteniendo duración, o duración manteniendo pitch). Ver *Calidad del modo Stretch*. |
| **Trim** | 0–100 % (def. **50 %**) | **Un único knob, como el TRIM de FL Studio, que corta el sample físicamente** (no mueve los tiradores *Start / End*). `0 %` = sin recorte (sample completo). Por encima de 0 % sube el umbral de detección de silencio respecto al pico del sample: justo por encima de 0 % solo quita casi-silencio (−100 dB); **50 % = −60 dB** (recorte automático clásico, activo al cargar); **100 % = −24 dB** (lo más agresivo: también quita ruidos de fondo y colas bajas). Se considera audible lo que supera el umbral (con suelo absoluto de −100 dBFS: un sample silencioso se queda entero) y se dejan 2 ms de margen a cada lado para no cortar ataques ni colas. El sample recortado es el que se dibuja en la onda y el que suena (su duración en la cabecera cambia); si el ruido de fondo supera el umbral, el corte no se nota hasta que subes el knob. Los tiradores *Start / End* siguen siendo el recorte manual dentro del sample ya recortado: se quedan donde estén al mover **Trim** (si no los has movido, en los extremos). *Reiniciar parámetros* lo devuelve a 50 % y los tiradores a 0 / 1. Se guarda por sample en el estado (v8; el interruptor de Trim se guarda desde v9). |
| **Aplicar a todos** (Trim) | **Dentro de la tarjeta del Trim, debajo del knob.** OFF = Trim solo afecta al sample seleccionado. ON = el valor de Trim del sample seleccionado se aplica **inmediatamente a todos los samples** (recorte físico de cada uno, con sus tiradores intactos) y, mientras esté activo, mover el knob Trim pone ese mismo % en todos a la vez. Los samples que añadas con el interruptor activo heredan el Trim compartido. Al apagarlo, cada sample conserva su valor y el knob vuelve a afectar solo al seleccionado. El estado del interruptor se guarda (v9); los proyectos anteriores cargan con él desactivado. Es independiente del otro **Aplicar a todos** de la columna derecha. |
| **Aplicar a todos** (Modo / Reverse / Gate) | **En la columna derecha, debajo de Modo.** Enlaza **Modo (Resample/Stretch)**, **Reverse** y **Gate** (duración). Al activarlo se aplican **inmediatamente** los tres valores del sample seleccionado a todos los samples; mientras está activo, cambiar cualquiera de esos tres en el sample seleccionado lo cambia en todos, y los samples nuevos heredan esos valores. Al apagarlo, cada sample conserva lo suyo y los cambios vuelven a afectar solo al seleccionado. Se guarda en el proyecto (estado v10); los proyectos anteriores cargan con él desactivado. |
| **Reverse** | on/off | Invierte la reproducción del sample (y del recorte). |
| **Gate · duración** | on/off | ON = el sample suena solo mientras dura la nota (se corta con el fade de *Release*). OFF = one-shot. |
| **Start / End** | tiradores sobre la onda | Recorte; doble clic (o clic con el botón central del ratón) en un tirador lo reinicia. |

Etiquetas de la lista: `STRETCH` (modo Stretch), `GATE` (gate activo), `REV` (reverse).

### Detalles del corte (choke)

- Cada disparo (nota MIDI o clic de audition) inicia el fade-out de todas las voces que estén sonando.
- *Fade entre samples* activo ⇒ el sample anterior se apaga con una curva de coseno realzado durante
  **Fade** ms (o **~3 ms** si el disparo cae dentro de la **Ventana de doble golpe**). El nuevo sample
  empieza siempre a volumen completo, sin fade-in.
- *Fade entre samples* desactivado (o Fade = 0) ⇒ corte seco en el instante exacto del disparo.
- Los eventos MIDI se procesan con precisión de muestra (también dentro de un mismo bloque de audio).
- Hay 32 voces en el pool (con el choke activo lo normal es 1–2 voces sonando a la vez).

### Calidad del modo Stretch (y del Resample)

**Stretch** usa un vocoder de fase en tiempo real (`PvStretcher`): FFT 4096, hop de síntesis 1024
(75 % de solape), ventana de análisis Blackman–Harris de 4 términos (lóbulos laterales < −92 dB),
ventana de síntesis normalizada para que el overlap-add sea exactamente 1, y **bloqueo de fase por
identidad** (Laroche–Dolson): la fase se propaga por bin según su frecuencia instantánea y cada pico
espectral arrastra a todos los bins de su región, conservando la relación de fases del análisis
(es lo que mantiene estables acordes, voces y notas sostenidas). Los picos por debajo del 1,5 % del
máximo del frame se ignoran para que los lóbulos de la ventana no generen parciales falsos.
El **primer frame** se emite con ventana de análisis plana y ventana de síntesis complementaria: el
primer hop (≈21 ms) es la entrada sin procesar y los frames procesados entran con un crossfade de
una ventana, así el ataque de los one-shot (kicks, plucks, golpes) queda intacto.
La fase de síntesis se mantiene siempre envuelta en [−π, π) para no acumular error de redondeo
float (sin esto la frecuencia derivaba ~0,002 Hz).

**Resample** lee la fuente con un interpolador sinc polifásico con ventana de Blackman
(129 fases con interpolación lineal entre fases; 8 muestras de semiancho, radio creciente y
cutoff = 1/rate cuando se sube el pitch para evitar aliasing) — tanto en Resample como a la salida
del vocoder en Stretch.

Verificación objetiva (`ShotSamplerQuality.exe`, banco de pruebas del repo): se estira un tono puro,
un stack de armónicos y un acorde, se ajusta por mínimos cuadrados la señal ideal esperada y se mide
la energía residual (artefactos) en dB respecto a la señal:

| Caso (modo Stretch) | WSOLA v1 (antes) | WSOLA v2 | PV actual |
|---|---|---|---|
| 440 Hz, pitch +3 st / time 100 % | −34,2 dB | −113,1 dB | −91,7 dB |
| 440 Hz, time 120 % | −34,1 dB | −127,7 dB | −99,4 dB |
| 440 Hz, pitch +7 st | −34,2 dB | −117,7 dB | −92,4 dB |
| Armónicos ×8 (220 Hz), pitch +3 st | −33,7 dB | −95,2 dB | −85,6 dB |
| Armónicos ×8, time 120 % | −33,3 dB | −96,3 dB | −91,4 dB |
| Armónicos ×12 (110 Hz), pitch +7 st | −35,0 dB | −108,5 dB | −91,0 dB |
| Acorde Do–Mi–Sol, pitch +3 st | −6 dB (PV previo) | −6,0 dB | −37,8 dB |
| 2 tonos con batido (440+445 Hz), pitch +3 st | −0,1 dB | −1,3 dB | −1,4 dB |
| 1 kHz, pitch +3 st (Resample, sinc) | — | — | −95,6 dB |

- WSOLA v1 era el causante del sonido "robótico": usaba correlación sin normalizar (elegía el
  candidato más fuerte, no el mejor alineado) y colocaba los frames en muestras enteras (temblor de
  fase de ~1° por frame: suelo de −34 dB en cualquier tono). WSOLA v2 lo corrige (correlación
  normalizada sobre todo el solape + alineación subsample 1/16 con interpolación cúbica), pero
  falla en material polifónico (acordes) y el vocoder de fase es mejor opción global.
- Limitación conocida de ambos: parciales que caen dentro del mismo lóbulo principal (p. ej. dos
  tonos separados 5 Hz a 440 Hz) no se resuelven con una ventana de ~85 ms y el batido se deforma;
  intervalos resueltos (más de ~4 bins ≈ 47 Hz a 4096) salen limpios.
- El ataque del primer one-shot y los transientes tipo kick se conservan (medido con una ráfaga
  kick + ping: mismo pico y tiempo de subida que WSOLA).

### Formatos y guardado

- Formatos: **WAV, AIFF, FLAC, MP3, OGG y WavPack (`.wv`)** (mono o estéreo; cualquier sample rate,
  se convierte al vuelo). WavPack se decodifica con la librería oficial libwavpack 5.9.0 (BSD,
  incluida en `external/wavpack`): enteros de 8/16/24/32 bits, float, híbrido y multibloque. Los
  archivos se reconocen por su cabecera `wvpk`, así que los samples `.wv` incrustados en el estado se
  vuelven a decodificar al abrir el proyecto.
- El estado del plugin (`.flp`, presets `.fst` / `.vstpreset`) **incrusta el audio original** de cada
  sample, además de todos los parámetros y colores: el proyecto abre aunque muevas o borres los archivos.
- El estado guarda por sample el knob **Trim** (v8), los tiradores *Start / End* relativos al sample
  ya recortado, el interruptor **Aplicar a todos** de Trim (v9) y, desde **v10**, los interruptores
  **Permitir clic** (Inicio RND) y **Aplicar a todos** de Modo/Reverse/Gate. Los proyectos v9 (1.2.1)
  y anteriores cargan con los dos interruptores nuevos desactivados y conservan su Trim y su estado.
  Los proyectos anteriores (v1–v7) se migran al cargar: su región guardada (los antiguos marcadores)
  se convierte en el corte físico del sample, con la misma reproducción; el knob queda a 50 % si el
  Trim estaba activo, o a 0 % si estaba desactivado. **Time** se guarda como porcentaje real de
  duración (0,1–300 %) y **Fade RND** admite valores guardados grandes (hasta 600 s de tope, luego el
  motor los limita a la duración de cada sample).
- En modo automático la lista se ordena por nombre natural (al añadir uno nuevo se recoloca sola); tras
  arrastrar una fila pasa a orden manual y los nuevos se añaden al final hasta pulsar *Reordenar por
  nombre (automático)*. *Quitar todo* reinicia el modo a automático.

---

## 4. Compilar desde código

Requisitos: Windows x64, **Visual Studio 2022 o 2026** con la carga de trabajo *Desarrollo para
escritorio con C++* (MSVC + CMake) y PowerShell 5.1 o superior. No hace falta CMake en el PATH.

- `external/wavpack`: **libwavpack 5.9.0** ya incluida en el repo (licencia BSD-3, para los `.wv`).
- `external/JUCE`: **no** está en el repo; `build.ps1` descarga **JUCE 8.0.15** automáticamente la
  primera vez (~40 MB desde GitHub) si falta.

```powershell
# desde la raíz del proyecto
.\build.ps1
```

El script detecta Visual Studio, descarga JUCE si falta, compila (VST3, Standalone, tests y banco de
calidad), ejecuta los tests y copia los binarios a `dist\`. Para forzar otro generador:

```powershell
.\build.ps1 -Generator "Visual Studio 17 2022"
```

O a mano (con `external/JUCE` ya descargado):

```powershell
& cmake -S . -B build -G "Visual Studio 17 2022" -A x64
& cmake --build build --config Release
```

Artefactos:

- `build\ShotSampler_artefacts\Release\VST3\ShotSampler.vst3`
- `build\ShotSampler_artefacts\Release\Standalone\ShotSampler.exe`
- `build\ShotSamplerTests_artefacts\Release\ShotSamplerTests.exe`

### Estructura

```
Source/
  dsp/
    ShotTypes.h          parámetros (atómicos), SampleAsset, pan, orden natural
    PvStretcher.h        vocoder de fase con bloqueo de fase (motor de Stretch), FFT propia
    WsolaStretcher.h     WSOLA v2 (alternativa evaluada; la usa el banco de calidad para comparar)
    PlaybackVoice.h      voz: sinc polifásico / vocoder, fades, gate, trim, reverse
    Engine.h/.cpp        motor: slots, voces, selección secuencial/random, choke, estado
    SampleLoader.h/.cpp  decodificación WAV/AIFF/FLAC/MP3/OGG → SampleAsset
  ui/
    Theme.h              colores y fuentes
    Widgets.h/.cpp       KnobControl, SwitchButton, SegmentedSwitch, FlatButton
    WaveformView.h/.cpp  onda + tiradores Start/End + zona RND + cabecera
    SampleListPanel.h/.cpp lista con chips de color, badges, × por fila y scroll
  PluginProcessor.h/.cpp AudioProcessor (VST3) + estado
  PluginEditor.h/.cpp    ventana única redimensionable (980×640 mín.), drag & drop, timer de refresco
Tests/EngineTests.cpp    pruebas offline del motor (931 comprobaciones)
Tools/StretchQuality.cpp banco de calidad de Stretch/Resample (métricas de artefactos)
CMakeLists.txt           plugin VST3 + app Standalone + librería Core + tests + banco de calidad
build.ps1                compila, testea y actualiza dist\ (descarga JUCE 8.0.15 si falta)
dist/                    binarios listos para usar + instalador (Instalar en FL Studio.cmd / .ps1)
docs/screenshot.png      captura de la interfaz
external/wavpack         libwavpack 5.9.0 (decodificador .wv, BSD)
external/JUCE            JUCE 8.0.15 (se descarga con build.ps1; no está versionado)
LICENSE                  GNU AGPL v3.0 (licencia del proyecto)
LICENSES/                textos de licencia de JUCE y sus dependencias + libwavpack
THIRD_PARTY_NOTICES.md   avisos y atribuciones de componentes de terceros
CONTRIBUTING.md          cómo contribuir, compilar y enviar Pull Requests
.github/                 plantillas de issues y de Pull Request
```

### Decisiones de tiempo real

- El hilo de audio no asigna memoria, no bloquea y no hace E/S.
- El audio decodificado de cada sample es inmutable una vez publicado; la ventana de corte físico
  (**Trim**) se actualiza en el propio activo con un único atómico de 64 bits, así que el hilo de
  audio siempre lee un par inicio/fin consistente y las voces ya lanzadas no se ven afectadas. Al
  reemplazar/eliminar, el activo anterior se “jubila” y se libera 3 s después (periodo de gracia) para
  que el hilo de audio nunca toque memoria liberada. El orden de reproducción se intercambia con un
  *seqlock* de un escritor / un lector.
- Los parámetros por sample se capturan en el momento del disparo (los cambios aplican al siguiente
  disparo; el clic de audition los escucha al instante).
- Auditions: cola SPSC sin locks de la UI al hilo de audio.

## 5. Verificación realizada

- **Tests offline** (`ShotSamplerTests.exe`): 931 comprobaciones (alguna es condicional según el
  valor aleatorio del disparo; 929–931 en la práctica), 0 fallos. Cubren orden natural, **orden manual** (mover filas, modo
  manual con nuevos al final, reemplazo que conserva posición, borrado, round-trip del estado con el
  flag manual, vuelta a orden por nombre, reset con *Quitar todo*, estados v1–v7 sin los campos nuevos),
  **Trim físico estilo FL Studio** (`computeAutoTrimSamples`/`computeAutoTrim`: silencio inicial/final,
  margen de 2 ms, umbral relativo al pico, DC negativo, sample silencioso intacto, material completo
  sin recortar; en el motor: todos los samples cargados se cortan físicamente por defecto a 50 %
  (−60 dB), la onda y la reproducción usan solo el sample recortado, *Start/End* permanecen en 0/1 y
  no se mueven al girar **Trim**, los tiradores manuales sobre el sample recortado se conservan y se
  respetan al reproducir, `0 %` restaura el sample completo aunque tuviera silencio digital, el umbral
  sube con el knob (58 % aún no corta un ruido de fondo a −41,9 dB; 80 % sí lo corta y deja solo el
  tono + 2 ms; 100 % = −24 dB corta más la cola de un one-shot sin tocar el ataque), clamp 0–100 %,
  el corte nunca se vacía (ráfaga de 0,1 ms + márgenes = 197 muestras), *Reiniciar parámetros* vuelve
  a 50 % y Start/End 0/1, reemplazar archivo mantiene el knob y corta el archivo nuevo, round-trip
  del estado con Trim + tiradores manuales relativos al sample cortado; proyectos v4–v7 migran su
  región guardada —los viejos marcadores Start/End— a la ventana de corte físico con el mismo audio
  reproducible, los v6/v7 con Trim OFF conservan el sample completo y sus marcadores, y un estado v8
  carga su trimPct con los tiradores intactos y el interruptor nuevo desactivado),
  **Aplicar a todos** (con el enlace desactivado, cambiar Trim en un sample no toca a los demás;
  al activarlo, el valor del sample seleccionado se aplica a todos: un sample con ruido de fondo a
  −41,9 dB que a 50 % no se cortaba pasa a quedar cortado a 80 %, y los samples con silencio digital
  recalculan su corte; mover el knob en cualquier sample cambia todos a la vez; 100 % y 0 % se aplican
  a todos; los tiradores manuales de cada sample no se mueven; con el enlace activo, un sample nuevo
  hereda el Trim compartido —a 60 % conserva el ruido, a 80 % se corta ya al añadirse—; al desactivar
  el enlace, el knob vuelve a afectar solo al seleccionado y los demás conservan su valor; el flag
  `trimLinkAll` se guarda y se carga en el estado v9),
  **Inicio RND anti-click / Permitir clic** (con Inicio RND > 0 y Permitir clic OFF, fade-in de coseno
  de ~3 ms: 0 al inicio, 50 % a 1,5 ms, nivel pleno a 3 ms; con Permitir clic ON arranca a nivel pleno
  desde la muestra 0; con Inicio RND = 0 no hay fade-in),
  **Fade RND proporcional** (`fadeRandomMaxMs`: mínimo 500 ms, 100 % de la duración del sample,
  3000 ms para 3 s, 13800 ms para 13,8 s y tope 600 s; el motor limita cada disparo al máximo del
  sample que suena: un sample de 0,8 s con Fade RND guardado a 10000 ms no atenúa el inicio en la
  práctica),
  **Time bipolar** (mapeo −200…+200 ↔ 0,1–300 % con ida y vuelta, `-50 % = 50 %`, `-99 % = 1 %`,
  `-149,5 % = 0,316 %`, `-200 % = 0,1 %`, `+200 % = 300 %`, extremos con clamp; en Stretch: 300 %
  dura 3 s exactos con pitch 100 Hz y 0,1 % dura ~1 ms y corta el rabo del vocoder),
  **Aplicar a todos (Modo/Reverse/Gate)** (sin enlace solo cambia el seleccionado; al activarlo se
  aplican los tres valores a todos; mientras está activo cualquier cambio se propaga; los samples
  nuevos heredan; *Reiniciar parámetros* con el enlace activo reinicia los tres en todos; al
  desactivarlo se desacopla),
  **Estado v10** (round-trip de `allowStartClick`, `applyAllLink`, `fadeRandomMs` > 500 ms y `timePct`
  300 %; un estado v9 carga con los dos flags nuevos en OFF y conserva `trimLinkAll`),
  **WavPack** (extensión `.wv`, decodificación real de 8 archivos del pack de FL Studio —mono y
  estéreo, simple y multibloque—, bytes originales conservados, reproducción en el motor y
  round-trip del estado re-decodificando por mágico `wvpk`),
  límite de 30, secuencial, bolsa random (permutaciones, sin repeticiones consecutivas), azar con
  repetición, fade de choke con precisión de muestra (bloques de 37 muestras), corte seco, ventana de
  doble golpe (micro-fade de 3 ms), ventana desactivada, gate con release, muestras más cortas que la
  nota, tracking de pitch en Resample (−12…+12 st y cents), Stretch (pitch ±, time 50/100/150/200 % y
  300 %, además de 0,1 %, frecuencia y duración medidas; transparencia en S=1: −105,6 dB; pitch +3 st
  con time 120 %: −99,4 dB),
  Resample a 1 kHz +3 st: −95,6 dB, trim/reverse, ganancia/pan/velocity/master, audition, estado
  guardado/cargado con audio incrustado y archivos borrados, estados corruptos/truncados, reemplazo,
  eliminación, estrés del pool de voces, **Inicio RND** (rango 0–X ms, aleatorio por disparo, relativo
  al tirador de Start, con reverse, clamp al final de la región, 0 = sin offset), **Fade RND** (curva de
  coseno 25 %/50 %/75 %, duración aleatoria uniforme en [0, X] por disparo, siempre termina en el *End*,
  clamp cuando el rango supera la región, sin atenuar el ataque, con Time 120 % el fade dura 1,2× y acaba
  en el *End* estirado, Reverse, combinación con Inicio RND, 0 = sin fade, **Curva RND**: 0 % = coseno
  original, 50 % = exponente 2,5 y 100 % = exponente 4 con los valores esperados al 25 % y 50 % del
  fade, la duración aleatoria no cambia, sin efecto con Fade RND = 0 y round-trip en el estado),
  **Quitar todo**
  (vacía la lista, no corta la voz en curso, el motor sigue usable y el estado vacío se guarda/carga)
  y compatibilidad con estados v1–v9 (proyectos guardados con versiones anteriores: v1–v4 con Trim
  por defecto, v5–v7 con su flag, Fade RND/Curva RND y campos antiguos de trim leídos y migrados;
  v8 con trimPct y Start/End relativos al sample cortado; v9 con trimLinkAll y los flags v10 en OFF).
- **Banco de calidad** (`ShotSamplerQuality.exe`): tabla de artefactos antes/después incluida en
  *Calidad del modo Stretch*.
- **pluginval v1.0.4, strictness 5** sobre el VST3 final: **SUCCESS** (incluye validador oficial
  VST3, apertura en frío/caliente, editor, procesado, estado, automatización y buses).
- **Prueba visual e interacción** de la app Standalone con 9 samples WAV reales (capturas de pantalla):
  carga, orden, colores, selección por clic, audition, onda con recorte, knobs por sample, zonas
  «RND» y «FADE RND» sobre la onda, barra superior con los 8 knobs, flujo completo de *Quitar todo* (diálogo de confirmación → lista vacía),
  borrado individual con la **×** de cada fila (fila no seleccionada → se mantiene la selección;
  fila seleccionada → la selección pasa al vecino con su onda y knobs), carga de `.wv` reales del
  pack de FL Studio, arrastre real de una fila para reordenar (con línea de inserción, estado «Orden
  manual activado» y selección conservada) y ventana ampliada a 1520×1070 para comprobar el layout
  redimensionado. Con 4 WAV sintéticos con silencio (kick, snare con relleno, tono continuo y clic
  corto) se comprobó el recorte automático visible en la onda de los 4 samples (el tono continuo
  queda entero) y el **clic central** en los knobs (Fade pasó de 30 a 141 ms arrastrando y volvió a
  30 ms con el botón del scroll; Ganancia volvió a 0 dB). En la versión 1.1.0 se comprobó **Curva
  RND** (atenuada con Fade RND a 0; al subir Fade RND a 105 ms se habilita, admite 25 % y el clic
  central la devuelve a 0 %; al bajar Fade RND a 0 se atenúa de nuevo) y **Permitir repetir**
  (atenuado y sin respuesta con Random apagado; se habilita al encender Random y vuelve a atenuarse
  al apagarlo). En la versión 1.2.0 se comprobó en la app real el nuevo **Trim** único (0–100 %):
  con un WAV de 3 s con un cuerpo audible de 0,5 a 1,25 s y ruido de fondo a −42 dB, a 50 % la onda
  ocupa los 3,00 s completos; a 100 % el sample queda cortado físicamente a 0,75 s (la onda se
  recalcula sobre el cuerpo, llena la vista y la cabecera muestra 0,75 s) con los tiradores
  Start/End en los extremos; a 0 % vuelve el sample completo de 3,00 s (estado «sample completo (sin
  recorte)»); el clic central devuelve el knob a 50 %; con Start movido a mano a ~0,21 y Trim a
  100 % el tirador se queda exactamente donde estaba (no se mueve con el recorte) mientras la onda
  pasa a 0,75 s y «Recorte» muestra 0,59 s; también se comprobó la migración de un estado guardado
  de la versión anterior. En la versión 1.2.1 se comprobó el interruptor **Aplicar a todos** en la
  app real: con el sample 5 («Noise Floor Tail», 3,00 s a 50 %) seleccionado se activa el interruptor
  (naranja) y el estado muestra «Trim 50 % aplicado a los 5 samples»; al subir Trim a 100 % el
  estado indica «recorte físico en todos los samples» y, al seleccionar el sample 5, su onda ya está
  cortada a 0,75 s con Trim 100 % y los tiradores en los extremos; al apagar el interruptor, poner
  Trim a 0 % en el sample 1 (vuelve a 1,00 s con su silencio inicial) y seleccionar de nuevo el
  sample 5, este sigue a Trim 100 % y 0,75 s (el cambio ya no le afecta). En la versión 1.2.2 se
  comprobó en la app real la nueva interfaz: **Inicio RND + Permitir clic** dentro de una tarjeta
  naranja y **Trim + Aplicar a todos** dentro de su tarjeta con el color del sample, sin párrafos de
  explicación; con un sample de 3,00 s seleccionado el knob **Fade RND** llega a **3000 ms** y la
  zona rayada cubre todo el sample; **Time** llega a **+200 %** y **-200 %**; el **Aplicar a todos**
  de la derecha con Stretch + Reverse + Gate en un sample deja los 5 samples en Stretch/reverse/gate
  y el sample seleccionado refleja esos controles; y el layout a 980×640 se ve limpio y alineado.

## 6. Comprobación manual en FL Studio

Las pruebas anteriores son automáticas o en la app Standalone; dentro de FL Studio conviene comprobar:

1. Que aparece en el Channel Rack y que el Step Sequencer (C5) dispara el sample a pitch original.
2. Arrastrar samples directamente desde el navegador de FL Studio a la ventana del plugin.
3. Que el corte con fade entre samples y el doble golpe se comportan como esperas en el piano roll.
4. Guardar el proyecto `.flp`, cerrarlo y reabrirlo (los samples deben seguir ahí).

---

## 7. Licencia y créditos

- **ShotSampler** © jmvdsoler. Publicado bajo la **GNU Affero General Public License v3.0**
  (ver [`LICENSE`](LICENSE)). Es software libre y gratuito: puedes usar, estudiar, compartir y
  modificar el código respetando la licencia (si distribuyes una versión modificada, debes publicar
  también su código fuente bajo AGPL-3.0).
- **Código abierto y contribuciones:** el código fuente completo está en este repositorio. Cualquiera
  puede abrir *issues* y enviar *Pull Requests* desde su *fork* sin permisos especiales; las
  contribuciones se publican bajo la misma licencia **AGPL-3.0** (sin CLA). Consulta
  [`CONTRIBUTING.md`](CONTRIBUTING.md) para el flujo de trabajo, compilación y pautas.
- **Terceros:** los avisos y textos completos de las dependencias están en
  [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) y en `LICENSES/`:
  - **JUCE 8.0.15** © Raw Material Software Limited, licencia dual AGPL-3.0 / comercial; este
    proyecto usa JUCE bajo **AGPL-3.0** (texto en [`LICENSES/JUCE-LICENSE.md`](LICENSES/JUCE-LICENSE.md);
    código fuente exacto en https://github.com/juce-framework/JUCE/tree/8.0.15).
  - **libwavpack 5.9.0** © David Bryant, licencia **BSD-3-Clause** (texto en
    [`LICENSES/libwavpack-COPYING.txt`](LICENSES/libwavpack-COPYING.txt) y
    [`external/wavpack/COPYING`](external/wavpack/COPYING)).
  - Códecs y utilidades incluidos en JUCE (FLAC, Ogg Vorbis, VST3 SDK, zlib, libpng, libjpeg,
    HarfBuzz, SheenBidi) con sus licencias permisivas en `LICENSES/JUCE/`.
- **FL Studio** es una marca de Image-Line. Este proyecto es independiente y no está afiliado,
  patrocinado ni respaldado por Image-Line.
- **AMI: MIDI Instruments** y **Google Play** son marcas de sus respectivos titulares.

¿Te sirvió ShotSampler? Es gratuito: apoya el proyecto descargando
**[AMI: MIDI Instruments](https://play.google.com/store/apps/details?id=com.jairosoler.ami)** en
Google Play. ¡Gracias!
