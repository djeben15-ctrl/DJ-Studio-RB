# RB Smart Mix — Mixxx 2.4.2 (V2.6: DJ Track Recognition)

Esta rama conserva la biblioteca LITE, CSV y SET IA LOCAL de V2.2.
Añade un monitor MIDI local de solo lectura para los decks A y B de Mixxx en Mac Intel
(objetivo macOS 10.13). No sustituye Mixxx, no cambia la asignación de la DDJ-RB
y el monitor MIDI no usa ni transmite audio. El reconocimiento V2.6 analiza archivos locales elegidos por el usuario sin transmitirlos.

## Preparación en tu Mac

1. Cierra Mixxx y cualquier Smart Mix anterior. Abre **RB Smart Mix Universal** y
   elige el tercer modo, **Mixxx Live**. La aplicación crea un par de puertos MIDI
   virtuales llamados `RB Smart Mix Live`. No requiere Accesibilidad ni IAC.
2. Copia **los dos archivos** de la carpeta `Mixxx` del ZIP (el XML y el JS) al directorio
   de mapeos del usuario de Mixxx. En Mixxx 2.4.2 para macOS, el directorio confirmado en el Mac de prueba es
   `~/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/controllers/`.
   En instalaciones sin contenedor, puede estar en `~/Library/Application Support/Mixxx/controllers/`.
   Si ya funciona el mapeo V2.3.1, no necesitas reemplazarlo: V2.5 conserva el mismo protocolo. Puedes abrir la carpeta de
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
   a «Esperando datos» cuando no hay latidos válidos.
   La V2.3.1 muestra CC o MIDI si recibe tramas MIDI; LOG si utiliza el respaldo.

## Diagnostico de conexion

- El mapeo envia el mismo estado por MIDI CC y SysEx. Ademas imprime un latido
  numerico local con marca RBMIXLIVE1 en el registro de Mixxx. Smart Mix consulta
  solo los ultimos 64 KiB del registro cada 500 ms si no recibe MIDI, y descarta
  los latidos de hace 3 segundos o mas. No usa titulos, rutas ni audio del registro.
- «Sin latido RB» indica que no hay telemetria reciente; «MIDI sin trama valida»
  distingue la recepcion de mensajes sin formato reconocido. Si persiste, enviar
  las lineas con RB SMART MIX LIVE o RBMIXLIVE1 del registro, no la biblioteca completa.

## Referencia automatica V2.4 (prueba)
    
- V2.4 lee exclusivamente el titulo de la ventana principal de Mixxx, no capturas
  de pantalla ni audio. El titulo nativo representa la pista principal segun
  PlayerInfo de Mixxx (volumen/crossfader), y puede tardar dos segundos en cambiar.
- Se contrasta el texto exacto con la base local mixxxdb.sqlite, abierta en modo
  solo lectura. No se modifican pistas, etiquetas ni base de datos de Mixxx.
  Si hay duplicados o no existe el archivo local, no se asigna una referencia.
  Si la base aun no tiene la pista, se intenta un nombre de archivo o nombre
  sin extension exactamente igual y unico en la carpeta ya analizada.
  En ese caso se muestra Ref. AUTO nombre (coincidencia por nombre).
- Con PLAY, el titulo se confirma con dos lecturas y se carga automaticamente
  como referencia MIX de la biblioteca, sin atribuirlo a un deck ni aprender
  transiciones no confirmadas. El titulo nativo puede depender del CUE y del
  crossfader; la telemetria MIDI A/B conserva BPM y Key efectivos por deck.
  La referencia de recomendaciones usa BPM/Key de la ficha local. Al entrar
  en Mixxx Live se abre SET INTELIGENTE local si el asistente esta activo;
  los filtros anteriores permanecen accesibles.
- Selecciona AUTO en el panel. Espera unos 3–4 segundos al cambiar de PLAY.
  Si dice "Sin titulo visible", pulsa Reintentar para solicitar Accesibilidad
  cuando haga falta; el lector alternativo solo consulta el titulo de Mixxx.
  La referencia manual sigue disponible y permanece hasta que cambia el titulo.
- La lectura de titulo y base ocurre fuera del hilo de la interfaz, sin usar
  Internet, y reaprovecha la coincidencia mientras no cambia el titulo.

## V2.5 — DJ LAB, Next Track, Genre Bridge y Smart Sequence

Abre SET INTELIGENTE. Se conservan los filtros y el mapeo MIDI anterior.

- **Siguiente:** hasta 60 sugerencias del disco seleccionado, sin repetir temas recientes.
  La barra y fila azul significan BPM dentro de +/-8% y Key Camelot compatible
  con la referencia actual (no garantizan una buena mezcla: escucha en CUE).
  Las coincidencias parciales no son azules.
- **Genero:** deja «actual» o selecciona un destino (Cumbia, Salsa, Merengue,
  Reggaeton, House, etc.). Se exploran conexiones compatibles de familia musical,
  transiciones de sets anotados y cambios directos al destino. Si no se alcanza,
  la interfaz lo indica; nunca fuerza una mezcla incompatible.
- **Secuencias 3/5/10:** cada paso requiere compatibilidad con el anterior y no
  repite pistas/identidades. El azul sigue comparando con la referencia actual,
  no con el paso anterior. Puede entregar menos pasos si faltan candidatos.
  Búsqueda local acotada (tres rutas, cinco opciones por paso), no óptimo global.
- **Energia:** mantener/subir/bajar según anotaciones 1–5 de ambos temas si
  existen; en otro caso se usa la evolución del BPM como aproximación,
  no una medición de energía acústica. Las restricciones de armonía/BPM prevalecen.
- **DJ LAB:** selecciona un perfil de referencia, importa tracklists verificados,
  exporta plantilla y bloc, o confirma una pista que realmente estás reproduciendo
  para añadirla a tu memoria personal. Mixxx no registra automáticamente una
  transición de identidad sin confirmación. «Nueva sesion» limpia recientes,
  no borra aprendizaje guardado.

### Importar referencias de DJ

El archivo adjunto `DJ-LAB-tracklist.tsv` contiene solamente la cabecera; edítalo
como texto separado por TAB (UTF-8). Una fila por tema confirmado. 
Las columnas son `set, orden, artista, titulo, version, genero, bpm, key, energia`
(separadas por tabuladores, no comas). `set`, `orden` (entero positivo),
`artista` y `titulo` son obligatorios; el resto puede quedar en blanco.
La energía es opcional (1–5). Usa un nombre distinto para cada set, orden real
de reproducción y saltos en la numeración si desconoces temas intermedios.
No se aprenden enlaces entre sets o a través de huecos. Reimportar no duplica
filas: una colisión de set/orden con datos diferentes se rechaza. Para corregir
una referencia, usa una copia revisada con nombre de set distinto o conserva una
copia del TSV local y edítalo con la aplicación cerrada. Máximo 5000 filas.
Solo se guarda metadata, nunca los videos ni su audio.

**Perfiles incluidos (fuente: cuatro videos aportados, análisis agregado de audio):**

| Fuente | Duracion | Ventanas de 30 s aprox. | Pulso estimado P25 / mediana / P75 |
|---|---:|---:|---|
| DJ Francis ft. DJ Zelgo — Megamix Variado Vol. 04 | 37:12 | 74 | 75 / 101.3 / 127.3 BPM |
| Discoteca Mix Variado Full Bailables 2025 | 47:59 | 96 | 96.4 / 103.6 / 128.1 BPM |
| Mix Cumbia Peruana 2026 | 58:08 | 116 | 101.7 / 113.8 / 127.0 BPM |
| Mix Cumbias Peruanas 2025 Vol. 2 | 1:03:56 | 128 | 102.0 / 116.8 / 129.8 BPM |

Seleccionar un perfil añade una preferencia suave por su pulso mediano, sin
relajar compatibilidad. Desde V2.5.1, los dos perfiles de Cumbia peruana
también favorecen suavemente el género Cumbia y coincidencias exactas de los
artistas mencionados en los títulos aportados (La Bella Luz, Corazón Serrano,
Son del Duke y Grupo 5 para el set 2026). Son metadatos declarados, no una
identificación automática de canciones. Para pedir explícitamente un cambio de
género, elige Cumbia en el selector de destino. El pulso puede ser mitad/doble
de los BPM reales.
No se han identificado títulos, versiones, género por ventana ni transiciones
de estos videos: para ello es necesario un tracklist verificado. El script
opcional `tools/analyze_dj_profiles.py` documenta el análisis independiente
(FFmpeg, numpy y scipy; no se instala en el Mac ni forma parte de la app).

### Bloc de música faltante

DJ LAB > Abrir bloc de música faltante genera y abre `musica-faltante.txt`;
también exporta CSV y TXT. Se guarda junto a la configuración local
(`~/Library/Application Support/RBSmartMix/`). Se deduplica por artista,
título y versión anotada y se priorizan los temas que aparecen en varios sets.
Al volver a analizar la carpeta se actualiza el estado automáticamente:
«En biblioteca» es coincidencia exacta de metadatos, «No encontrado» no es
prueba de que falte físicamente (pueden diferir las etiquetas), «Version por
verificar» si coincide el título base pero no la edición y «Pendiente de
escaneo» si el índice no está completo. No se descargan canciones.

### Prueba de aceptación adicional

1. Importar una lista confirmada, volver a importarla: ningún duplicado nuevo.
2. Analizar el disco: revisar TXT/CSV y estado de una canción que ya está.
3. Reproducir un tema con BPM y Key conocidos: comprobar el marcador azul.
4. Seleccionar un género destino y 3/5/10 temas: verificar las transiciones
   y arrastrar la primera pista a Mixxx manualmente.
5. Cambiar referencia y comprobar que la lista y el azul se recalculan.
6. Probar subir/bajar energía y el cambio de perfil. La compatibilidad se conserva.

## V2.6 — DJ Track Recognition (beta local)

DJ LAB conserva los cuatro perfiles y añade reconocimiento acustico en modo
local. **No utiliza Internet ni descarga canciones.** Se comparan huellas
derivadas del audio de archivos de tu biblioteca con segmentos de un video
seleccionado en el Mac. El audio no se guarda; solo huellas, rutas y el informe
local. El mapeo MIDI y los filtros anteriores no se modifican.

### Cómo probar

1. Abre Mixxx Live, activa SET INTELIGENTE y deja que termine ANALIZAR CARPETA.
2. DJ LAB > Indexar huellas de una carpeta. Selecciona una carpeta pequeña
   dentro de la biblioteca (por ejemplo, Cumbia). Es un proceso separado del
   análisis BPM/Key. No lo inicies durante una presentación en vivo.
3. Tras indexar, DJ LAB > Reconocer video MP4 / audio local. Selecciona un
   MP4, MOV, M4A, MP3 o WAV compatible con el decodificador nativo de macOS.
4. El informe muestra los tiempos aproximados en ventanas de 15 segundos,
   los candidatos encontrados y los tramos sin identificar/ambiguos. Escucha
   el video y verifica los candidatos. Pulsa solo las filas correctas y luego
   Guardar confirmadas. Se reemplazan las confirmaciones anteriores del mismo
   video (el cuadro de diálogo avisa), no las de otros sets.
5. SET INTELIGENTE aprende enlaces únicamente entre filas consecutivas que
   confirmaste. Los tramos no confirmados o desconocidos conservan huecos,
   de modo que nunca se aprende una transición a través de ellos. Puedes
   reabrir el último informe (incluido tras reiniciar) y ver su CSV.
6. Repite por carpetas para ampliar el índice; DJ LAB permite detenerlo.
   Cada archivo terminado queda guardado y volver a ejecutar no lo analiza
   si su tamaño/fecha de modificación no cambió.

### Alcance y límites

- Huellas espectrales de tres bandas, comparación de alineación temporal,
  detección de rivales y pruebas de velocidad aproximada ±3 %. No es un
  servicio de reconocimiento de todo Internet. Los remixes, superposiciones,
  versiones diferentes, cambios grandes de tono/tempo y fragmentos fuera
  de las secciones indexadas pueden no reconocerse.
- Por archivo se analizan hasta tres fragmentos de 30 s (inicio, zona central y
  final, si hay duración suficiente). Es una primera versión de cobertura
  parcial, no indexación de la pista completa. La recomendación debe
  confirmarse personalmente; el contador de votos no es un porcentaje de certeza.
- Se restringe a rutas aún presentes y a huellas con revisión vigente de la
  biblioteca seleccionada. Las señales comunes de muchos archivos se ignoran.
- Una biblioteca de decenas de miles de canciones puede tardar horas, consumir
  varios GB y generar candidatos ambiguos. Prueba primero con 20–100 canciones,
  amplía por carpetas y cancela desde DJ LAB si necesitas. Se detiene al detectar
  menos de 2 GB libres en el disco del índice.
- El bloc de música faltante sigue usando títulos de listas verificadas. Un
  tramo sin identificar **no** demuestra que la canción falte en la biblioteca;
  aparece en el informe CSV con el intervalo para identificación manual. Tras
  averiguar su nombre puedes añadirlo mediante el TSV confirmado.
- Se admiten videos con una pista de audio, de hasta 6 horas. Los tiempos son
  aproximados desde el inicio del audio decodificado; no son marcas de mezcla
  exactas. El análisis/cancelación conserva informes parciales cuando hay datos.
- Archivos locales en `~/Library/Application Support/RBSmartMix/`:
  `dj-acoustic-v1.sqlite` (huellas), `dj-reconocimiento.csv` y
  `dj-recognition-review-v1.txt` (último informe), además del aprendizaje previo.
  Copia de seguridad antes de eliminar cualquier índice.

No se han identificado aún los nombres de las canciones de los cuatro videos
aportados: para hacerlo el usuario debe ejecutar el reconocimiento contra su
disco local. El programa no copia, reproduce ni reconstruye esas grabaciones.

## Alcance de esta prueba

- Se lee `play_latched`, por lo que una vista previa de CUE no debería contarse como PLAY.
- Se leen `track_loaded`, `file_bpm`, `bpm`, `file_key` y `key`. La interfaz muestra
  BPM/clave efectivos, no inventa valores si faltan. PLAY no implica que el canal se oiga
  (el crossfader y el volumen pueden estar cerrados).
- La API MIDI de 2.4.2 no ofrece identidad textual del archivo; por eso V2.4 usa
  el titulo nativo y la base local en modo de solo lectura. No carga audio en Mixxx.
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
| Deshabilitar el mapeo o cerrar Mixxx | Esperando datos, sin valores anteriores |

La prueba automatizada cubre el protocolo y el mapeo con datos simulados.
La enumeración real de los puertos MIDI, la apertura de la app en High Sierra y el
comportamiento con la DDJ-RB deben validarse en el Mac del usuario.

## Fuentes técnicas

- https://manual.mixxx.org/2.4/en/chapters/appendix/mixxx_controls
- https://github.com/mixxxdj/mixxx/blob/2.4.2/res/controllers/engine-api.d.ts
- https://github.com/mixxxdj/mixxx/blob/2.4.2/res/controllers/midi-controller-api.d.ts
- https://github.com/mixxxdj/mixxx/blob/2.4.2/src/proto/keys.proto
- https://github.com/mixxxdj/mixxx/blob/2.4.2/src/controllers/midi/portmidienumerator.cpp
