# Vocal Tune — by Nazari Software

Editor de afinación por notas para voces, estilo Melodyne. Captura la voz desde el DAW, la separa en notas ("blobs") y te deja moverlas, centrarlas y aplanar el vibrato. El render es de alta calidad (TD-PSOLA sincronizado con los ciclos de la voz, conserva los formantes). Las notas que no tocas quedan idénticas al original.

## Uso en FL Studio

FL Studio no soporta ARA, así que Vocal Tune usa **modo captura** (como el "Transfer" de Melodyne):

1. Pon Vocal Tune en el **slot del mixer** donde está la voz (en el primer slot, antes de reverbs o delays).
2. Usa **modo Song** y deja el clip de audio en su lugar.
3. Pulsa **CAPTURE** y reproduce la parte de la voz que quieres editar. Puedes capturar por tramos: cada vez que pulses CAPTURE y reproduzcas otra parte, se agrega a lo ya capturado (y tus ediciones se conservan).
4. Pulsa **STOP CAPTURE**. Vocal Tune analiza el audio y muestra las notas.
5. Edita y escucha:
   - **PLAY** (o la barra espaciadora) reproduce la voz corregida dentro del plugin, **sin darle play a FL**. Haz clic en la regla de tiempo para elegir desde dónde suena.
   - Con **LISTEN** activado, al hacer clic en una nota la escuchas en loop mientras la mantienes, así oyes el cambio mientras la arrastras.
   - Al reproducir en FL, en la zona capturada suena la versión corregida.

> Para que PLAY funcione con FL detenido, el mixer debe seguir procesando: si usas *Smart disable* en ese canal, desactívalo.

> Si mueves el clip en la playlist, cambias el sample rate o editas el audio original, vuelve a capturar (CLEAR → CAPTURE).

## Controles

| Control | Qué hace |
|---|---|
| **CAPTURE / STOP CAPTURE** | Graba lo que reproduce el DAW / termina y analiza |
| **CLEAR** | Borra el audio capturado y todas las ediciones |
| **PLAY / STOP** | Reproduce dentro del plugin con FL detenido (barra espaciadora). Clic en la regla = punto de inicio |
| **LISTEN** | Al hacer clic en una nota se escucha en loop mientras la mantienes |
| **UNDO / REDO** | Deshacer / rehacer (también Ctrl+Z / Ctrl+Shift+Z) |
| **CORRECTIONS** | A/B: encendido = voz corregida, apagado = original |
| **KEY / Scale** | Tonalidad y escala para el ajuste, el doble clic y CORRECT |
| **SNAP** | Al arrastrar, la nota cae en notas de la escala (mantén Alt para moverla libre) |
| **CENTER %** | Cuánto se lleva el centro de cada nota a la nota de la escala más cercana |
| **DRIFT %** | Cuánto se aplana el vibrato dentro de cada nota (0 % por defecto: suena natural). No toca las entradas/salidas de la nota |
| **CORRECT ALL / SEL.** | Afina las notas **donde están ahora** (respeta las que moviste a mano): las seleccionadas, o todas si no hay selección (Esc quita la selección) |
| **RESET ALL / SEL.** | Devuelve las notas seleccionadas (o todas) al original |

### En el editor de notas
- **Clic** selecciona · **Shift/Ctrl+clic** agrega a la selección · **arrastrar en vacío** selecciona con un rectángulo
- **Arrastrar arriba/abajo** cambia la altura de las notas seleccionadas
- **Doble clic** en una nota la centra en la nota de la escala más cercana
- **↑ / ↓** sube/baja un semitono (con Shift: una octava) · **Supr** restablece · **Ctrl+A** selecciona todo · **Esc** quita la selección
- **Rueda**: desplaza en vertical · **Shift+rueda**: horizontal · **Ctrl+rueda**: zoom horizontal · **Alt+rueda**: zoom vertical
- La línea punteada muestra dónde estaba la nota originalmente. La curva blanca es la altura que va a sonar.

## Cómo funciona

- **Captura** (`Source/CaptureStore.h`): graba en mono, indexado por la posición de reproducción del host, en bloques reservados de antemano (el hilo de audio nunca pide memoria). Hasta 30 minutos de audio.
- **Análisis** (`Source/Engine/PitchAnalyzer.cpp`): YIN calculado con FFT (ventana de ~40 ms, salto de ~5 ms) con seguimiento de la nota en curso, para no cortar los finales que se apagan o tienen aire. Corrige errores de octava y segmenta en notas por cambios sostenidos de altura y por caídas de energía.
- **Render** (`Source/Engine/PsolaRenderer.cpp`): TD-PSOLA. Las marcas de ciclo se ubican por similitud de forma de onda, ciclo a ciclo. Cada grano se re-espacia según la nueva altura, con ventanas sin huecos al bajar el tono, así los formantes se mantienen. Las transiciones entre notas duran ~70 ms y siguen la forma original. Solo re-procesa las notas que cambian y mezcla con el original en los bordes.
- El audio capturado se guarda **dentro del proyecto de FL Studio** (FLAC 24 bits), junto con las ediciones.

## Limitaciones de esta versión
- Voces **monofónicas** (una sola nota a la vez); no edita acordes.
- No edita **tiempo/duración** de las notas ni formantes por separado; tampoco se pueden cortar o unir notas a mano.
- La latencia de otros plugins *antes* de Vocal Tune no afecta, pero no cambies la cadena después de capturar.

## Compilar

Igual que GainDuck: CMake 3.22+ y un compilador C++17 (Visual Studio 2022 en Windows).

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

El plugin queda en `build/VocalTune_artefacts/Release/VST3/Vocal Tune.vst3`. El workflow `.github/workflows/build.yml` lo compila para Windows, macOS y Linux en GitHub Actions.

Pruebas (Linux/macOS):
```bash
cmake --build build --target EngineTest && ./build/EngineTest       # motor: análisis + render
cmake --build build --target HostTest && ./build/HostTest_artefacts/Release/HostTest   # simula un DAW
g++ -O2 -std=c++17 Tests/QualityTest.cpp Source/Engine/*.cpp -o qt && ./qt               # calidad del cambio de altura
```

## Instalar
Copia la carpeta `Vocal Tune.vst3` a `C:\Program Files\Common Files\VST3\` y vuelve a escanear los plugins en FL Studio. Aparece como **Vocal Tune** de **Nazari Software**.

Vocal Tune usa JUCE (https://juce.com). Para distribuirlo comercialmente revisa la licencia de JUCE (AGPLv3 o licencia comercial) y la del SDK de VST3 de Steinberg. El título usa la fuente Dekatron (Typodermic) como imagen, según su licencia de escritorio.

© 2026 Nazari Software
