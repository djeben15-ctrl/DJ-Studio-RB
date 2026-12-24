# RB Smart Mix — Mixxx 2.4.2 (prueba 1)

Esta rama conserva la biblioteca LITE, CSV y SET IA LOCAL de V2.2.
Añade un monitor MIDI local de solo lectura para los decks A y B de Mixxx en Mac Intel
(objetivo macOS 10.13). No sustituye Mixxx, no cambia la asignación de la DDJ-RB
y no usa ni transmite audio.

## Preparación en tu Mac

1. Cierra Mixxx y cualquier Smart Mix anterior. Abre **RB Smart Mix Universal** y
   elige el tercer modo, **Mixxx Live**. La aplicación crea un par de puertos MIDI
   virtuales llamados `RB Smart Mix Live`. No requiere Accesibilidad ni IAC.
2. Copia **los dos archivos** de la carpeta `Mixxx` del ZIP (el XML y el JS) al directorio
   de mapeos del usuario de Mixxx. En Mixxx 2.4.2 para macOS, el directorio suele ser
   `~/Library/Application Support/Mixxx/controllers/`. Puedes abrir la carpeta de
   mapeos desde Preferencias > Controladores (Open User Mapping Folder), si está disponible.
   Si no existe aún, crea solo la subcarpeta `controllers`.
3. Abre Mixxx **después** de activar Mixxx Live. En Preferencias > Controladores
   selecciona el dispositivo virtual **RB Smart Mix Live**, habilítalo y elige
   el preset **RB Smart Mix Live (solo lectura)**; pulsa Aplicar. Deja la DDJ-RB
   con su mapeo habitual. No selecciones este preset en la DDJ-RB física.
4. Carga archivos de tu propia biblioteca en A y B y pulsa PLAY/PAUSE.
   Smart Mix debe mostrar VACIO, PAUSA o PLAY y el BPM efectivo/clave Camelot de cada deck.
   AUTO indica el último deck que entró en PLAY si puede determinarse.
   Si ambos estaban sonando al conectar, AUTO muestra A+B sin inventar prioridad.
5. Si el dispositivo no aparece, cierra Mixxx, confirma que Smart Mix permanece abierto
   en Mixxx Live y vuelve a abrir Mixxx. Si se pierde la recepción, el indicador cambia
   a «Esperando datos MIDI» después de 1,5 s sin latidos válidos.

## Alcance de esta primera prueba

- Se lee `play_latched`, por lo que una vista previa de CUE no debería contarse como PLAY.
- Se leen `track_loaded`, `file_bpm`, `bpm`, `file_key` y `key`. La interfaz muestra
  BPM/clave efectivos, no inventa valores si faltan. PLAY no implica que el canal se oiga
  (el crossfader y el volumen pueden estar cerrados).
- La API de control de 2.4.2 no ofrece identidad textual del archivo. Las sugerencias
  de SET IA siguen usando una referencia **manual** (Abrir referencia o arrastrar)
  mientras buscamos un mecanismo fiable para detectar título, artista y ruta.
  No se registra esa referencia como reproducción confirmada ni se carga audio en Mixxx.
- El modo Automático (para DJ Studio RB) y Universal permanecen disponibles.
- No se deben probar funciones nuevas por primera vez en una sesión en vivo.

## Prueba de aceptación en el Mac Intel

| Acción | Resultado esperado |
|---|---|
| Ambos decks vacíos | A VACIO / B VACIO, AUTO -- |
| Cargar A sin reproducir | A PAUSA, BPM/Key si están disponibles |
| Pulsar CUE de referencia sin PLAY sostenido | A PAUSA |
| PLAY A; cargar B en pausa | A PLAY, B PAUSA, AUTO A |
| PLAY B con A sonando | A PLAY, B PLAY, AUTO B |
| PAUSE B sin parar A | AUTO A |
| Parar ambos | AUTO -- |
| Mover tempo / cambiar key | BPM/Key efectivo del deck se actualiza |
| Deshabilitar el mapeo o cerrar Mixxx | Esperando datos MIDI, sin valores anteriores |

La prueba automatizada cubre el protocolo y el mapeo con datos simulados.
La enumeración real de los puertos MIDI, la apertura de la app en High Sierra y el
comportamiento con la DDJ-RB deben validarse en el Mac del usuario.

## Fuentes técnicas

- https://manual.mixxx.org/2.4/en/chapters/appendix/mixxx_controls
- https://github.com/mixxxdj/mixxx/blob/2.4.2/res/controllers/engine-api.d.ts
- https://github.com/mixxxdj/mixxx/blob/2.4.2/res/controllers/midi-controller-api.d.ts
- https://github.com/mixxxdj/mixxx/blob/2.4.2/src/proto/keys.proto
- https://github.com/mixxxdj/mixxx/blob/2.4.2/src/controllers/midi/portmidienumerator.cpp
