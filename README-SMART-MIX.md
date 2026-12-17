# RB Live Assist — Smart Mix Beta 2

## Flujo durante la mezcla
- Cuando cargas la primera pista, Live Assist se abre como ventana flotante no modal. Puedes moverla y cambiar su tamaño; si hay espacio, aparece al lado de DJ Studio RB. Si no, aparece cerca del lado derecho sin reemplazar la mezcladora. El botón LIVE ASSIST vuelve a abrirla si la ocultaste.
- AUTO sigue el último deck cargado o cuyo PLAY se activa. También puedes fijar A o B.
- Elige **Año + Key** (mismo año y misma tonalidad exacta), **Armónica** (mismo año y tonalidad Camelot compatible) o **Cercanas** (hasta ±2 años, tonalidad compatible). Los resultados se ordenan con año exacto primero, clave exacta, ranking y distancia de BPM.
- Selecciona una sugerencia y pulsa Cargar A/B si el archivo existe en la carpeta previamente elegida desde BIBLIOTECA o se vinculó en un CSV. CATÁLOGO indica que no se ha vinculado un archivo local. No se descarga audio ni se hace streaming.
- Ocultar la ventana desactiva la reapertura automática hasta pulsar LIVE ASSIST. El control Activo detiene nuevas tareas de recomendación; los trabajos ya iniciados pueden terminar.

## Online / Offline
Por defecto comienza sin internet. Activa Internet una vez para descargar el catálogo compacto de hits #1 Billboard Hot 100 (EE. UU., 1958–enero 2025). Se conservan únicamente datos musicales (no letras), para buscar sin internet después.
Con Internet activo, cuando falta el año en ID3, el asistente puede consultar MusicBrainz por nombre de artista y título (nunca envía el audio ni la ruta local). Conserva respuestas de coincidencias exactas en un caché. Si el nombre o versión es ambiguo, revisa el año manualmente. Desactivar Internet impide iniciar consultas nuevas, descarta respuestas pendientes y conserva datos guardados.
Ajustes oculta/expone año y Key manuales, filtro Solo año de estreno e importación de CSV. Cambiar año y Key y pulsar Buscar fija correcciones para la pista de referencia actual.

## Catálogos y año

Importa un CSV UTF-8 de hasta 8 MiB con encabezado:
```csv
artist,title,year,key,bpm,rank,genre,path,year_kind
```
Campos requeridos: artista, título, año (1900–2100), clave (Camelot o nota mayor/menor cuando se conozca), ranking positivo. BPM, género y ruta del archivo son opcionales. Si existe una ruta relativa, se resuelve respecto del CSV importado. `year_kind` puede ser `release` (año real de lanzamiento, por defecto) o `chart` (año de posición en lista). No mezcles ambos datos como si fueran equivalentes. Los archivos del catálogo se guardan en la carpeta de datos de DJStudioRB/SmartMix. Puedes reemplazar el catálogo importando otro archivo. Las rutas de catálogos remotos siempre se descartan.
 
## Fuente del catálogo online
Chris Dalla Riva, Billboard Hot 100 Number Ones Database, curado por Jen Richmond para TidyTuesday (2025-08-26):
https://github.com/rfordatascience/tidytuesday/tree/main/data/2025/2025-08-26
Se consulta el CSV público directamente mediante HTTPS. Se extraen únicamente canción, artista, fecha del primer #1, género, Key y BPM. Su fecha **no acredita el año exacto de lanzamiento**. Los resultados de esta fuente se etiquetan "año #1". No es una colección de todos los éxitos ni una lista peruana. Para filtros estrictos por lanzamiento, importa un catálogo confiable con year_kind=release y activa SOLO AÑO ESTRENO. El análisis acústico es orientativo; confirma manualmente si hay ambigüedad, remixes, transposición o cambios de tonalidad.


## Rendimiento y límites
Se mantiene el motor de audio, ondas, MIDI y dependencias existentes. Análisis tonal y conexiones online se ejecutan fuera del callback de audio. El BPM mostrado es el original. La Key automática es una estimación; verifica remixes, mezclas y transposiciones. El año de los hits de Billboard es el año de su primera posición #1, no prueba su estreno. Para estricta coincidencia de estreno utiliza el filtro de ajustes y un CSV confiable.
El API de MusicBrainz es público: https://musicbrainz.org/doc/MusicBrainz_API/Search ; puede devolver resultados incompletos o no estar disponible. Compilación objetivo Intel macOS 10.13; hace falta prueba real en High Sierra.
