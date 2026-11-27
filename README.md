# Clone Drums

Plugin (VST3 en Windows y Mac, mas AU en Mac) que clona la base ritmica de cualquier track: detecta los golpes, extrae un one-shot por elemento
(kick, snare, clap, hat, open hat, perc) y genera un mapa MIDI arrastrable al arrangement.

Windows (x64) y macOS (Intel + Apple Silicon, binario universal).

## Compilar con GitHub (sin instalar nada)

1. Sube este proyecto a un repositorio de GitHub (rama `main`).
2. Entra en la pestana **Actions**: el flujo "Build Clone Drums" arranca solo con cada push.
   Tambien puedes lanzarlo a mano con **Run workflow**.
3. Cuando termine (unos 10-15 min la primera vez), abre la ejecucion y descarga de **Artifacts**:
   - `CloneDrums-Windows`: `CloneDrums-Windows-VST3.zip` y `CloneDrums-Windows-Standalone.zip`
   - `CloneDrums-macOS`: `CloneDrums-macOS-VST3.zip`, `CloneDrums-macOS-AU.zip` (para Logic Pro / GarageBand) y `CloneDrums-macOS-Standalone.zip`
4. Para publicar una version con enlaces de descarga: crea una etiqueta, por ejemplo
   `git tag v0.1.0 && git push origin v0.1.0`. Los zips aparecen en **Releases**.

## Instalar el VST3

- **Windows:** copia la carpeta `Clone Drums.vst3` a `C:\Program Files\Common Files\VST3`.
- **macOS:** copia `Clone Drums.vst3` a `~/Library/Audio/Plug-Ins/VST3`. Si macOS lo bloquea por venir de internet,
  ejecuta en Terminal: `xattr -cr "$HOME/Library/Audio/Plug-Ins/VST3/Clone Drums.vst3"`.

- **macOS, Audio Unit (Logic Pro, GarageBand):** copia `Clone Drums.component` a `~/Library/Audio/Plug-Ins/Components`.

Despues, en Ableton Live: Preferences > Plug-ins > activar VST3 y pulsar **Rescan**.
Aparece como instrumento. La version Standalone sirve para probarlo sin Ableton.

## Compilar en local

    cmake -B build -DCMAKE_BUILD_TYPE=Release        # macOS
    cmake -B build -G "Visual Studio 17 2022" -A x64 # Windows
    cmake --build build --config Release

En local el plugin se copia solo a la carpeta de plugins; en GitHub Actions esa copia se desactiva.

## Compatibilidad con DAW

- **VST3** (Windows y Mac): Ableton Live, FL Studio, Cubase/Nuendo, Bitwig, Reaper, Studio One, Reason, Waveform y cualquier DAW con VST3.
- **AU** (solo Mac): Logic Pro, GarageBand, MainStage.
- **Pro Tools** necesita formato AAX (requiere el SDK y la firma de Avid): no incluido.
- Si un DAW no acepta arrastrar archivos desde el plugin, usa los botones **Export MIDI**, **Export WAV** y **Export all**.

## Cambios v0.2.1 (anti-bleed)

- Los one-shots se construyen solo con golpes "solitarios": sin otro elemento a +-40 ms (con relajacion progresiva si no hay suficientes).
- Mascara espectral por percentiles entre hasta 16 apariciones alineadas: solo se conserva lo que esta presente en el 80 % de ellas.
- Filtros de fase lineal solo cuando hubo coincidencias: paso alto en Snare/Clap/Perc (170 Hz) y Hats (400 Hz), paso bajo en Kick (3,5 kHz).
- Velocidades MIDI proporcionales a la energia real de cada golpe; se descartan "clicks" de bombo colados en la banda media.

## Cambios v0.3.0 (interfaz)

- Cuadricula de pads 4x4 con bancos A, B, C y D (A = notas C1 a D#2). Los elementos solo aparecen tras el analisis.
- Perillas por elemento: CLEAN, GAIN, PAN, TUNE, ATTACK, FADE, HP y LP. Botones M y S (Mid / Side) por separado.
  Lo que oyes es lo que exportas (.wav arrastrado o guardado).
- Mapa MIDI compacto: clic = punto de inicio del Play, Edit = poner/quitar notas, Pattern anterior/siguiente (2 compases),
  flechas laterales, BPM con /2 y x2, Export MIDI y arrastrar al arrangement.
- Logo junto al nombre y nombre mas pequeno. OUT (volumen general) sustituye a SENSITIVITY arriba; la sensibilidad
  del analisis pasa al panel de la fuente.

## Cambios v0.4.0 (analisis avanzado, banco de 40 sonidos y Clear)

- **Indice de aislamiento (bleed score)** de cada golpe y de cada one-shot (AISLADO / PARCIAL / MEZCLADO); se descartan golpes debiles tapados por otros.
- **Limpieza por clase:** Kick (paso bajo solo en la cola), Snare/Clap (compuerta de agudos tras el transitorio),
  Hats (paso alto firme), Perc (fuera el subgrave) y entrada suave en cruce por cero.
- **Huella timbrica** de cada one-shot y **banco de 40 sonidos** (10 kicks, 8 snares, 6 claps, 8 hats, 4 congas, 4 bongos)
  generados por sintesis y ordenados por parecido, con selector dentro de la ventana del one-shot (anterior/siguiente, filtro, Original, Apply).
- **Boton Clear** junto a Browse y Re-clone: vuelve al estado original.
- Todos los umbrales y cuotas estan en `Source/Config.h`.
