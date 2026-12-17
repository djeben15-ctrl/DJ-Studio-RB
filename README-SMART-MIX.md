# RB Smart Mix — beta 1

## Primer uso
1. Abre **SMART MIX** en la mezcladora. El módulo está activo, sin Internet por defecto.
2. Si no tienes catálogo, activa **INTERNET** una vez estando conectado. Se descargan éxitos que fueron número 1 en Billboard Hot 100 (Estados Unidos, 1958–enero de 2025), y se guarda un CSV reducido para usarlo sin conexión. No se descargan canciones ni se guardan letras. Pulsa **ACTUALIZAR HITS** para actualizar manualmente. Desactiva INTERNET antes de un evento para impedir nuevas consultas. Una descarga que ya haya empezado puede finalizar por timeout, pero su resultado se descarta si cambias a Offline.
3. Carga una pista en un deck. Smart Mix usa sus etiquetas, el catálogo y una estimación de Key en segundo plano si no hay etiqueta. Si falta el año o la Key, escríbelos y pulsa BUSCAR. El botón SMART MIX muestra el número de recomendaciones; ábrelo cuando desees. No se interrumpe la mezcladora ni se abre el panel automáticamente.
4. Selecciona DECK A/B y usa Key exacta (por defecto) o KEY COMPATIBLE para vecinos Camelot y relativo mayor/menor. Las coincidencias se ordenan por tonalidad exacta, posición en el ranking y distancia de BPM. El botón CARGAR A/B solo carga archivos presentes en tu carpeta de biblioteca o vinculados mediante CSV.

## Catálogo local
Importa un CSV UTF-8 de hasta 8 MiB con encabezado:
```csv
artist,title,year,key,bpm,rank,genre,path,year_kind
```
Campos requeridos: artista, título, año (1900–2100), clave (Camelot o nota mayor/menor cuando se conozca), ranking positivo. BPM, género y ruta del archivo son opcionales. Si existe una ruta relativa, se resuelve respecto del CSV importado. `year_kind` puede ser `release` (año real de lanzamiento, por defecto) o `chart` (año de posición en lista). No mezcles ambos datos como si fueran equivalentes. Los archivos del catálogo se guardan en la carpeta de datos de DJStudioRB/SmartMix. Puedes reemplazar el catálogo importando otro archivo. Las rutas de catálogos remotos siempre se descartan.
 
## Fuente del catálogo online
Chris Dalla Riva, Billboard Hot 100 Number Ones Database, curado por Jen Richmond para TidyTuesday (2025-08-26):
https://github.com/rfordatascience/tidytuesday/tree/main/data/2025/2025-08-26
Se consulta el CSV público directamente mediante HTTPS. Se extraen únicamente canción, artista, fecha del primer #1, género, Key y BPM. Su fecha **no acredita el año exacto de lanzamiento**. Los resultados de esta fuente se etiquetan "año #1". No es una colección de todos los éxitos ni una lista peruana. Para filtros estrictos por lanzamiento, importa un catálogo confiable con year_kind=release y activa SOLO AÑO ESTRENO. El análisis acústico es orientativo; confirma manualmente si hay ambigüedad, remixes, transposición o cambios de tonalidad.

## Rendimiento y límites de la beta
- La consulta online y la estimación de Key se ejecutan en workers independientes, no en el callback de audio. No se añaden dependencias externas.
- La búsqueda local revisa los catálogos cargados; no analiza todas las pistas de la biblioteca automáticamente.
- La referencia usa BPM original, no BPM ajustado mediante pitch.
- Para cargar una recomendación, debe existir el archivo local; el módulo no hace streaming ni descarga música.
- La beta apunta a macOS Intel 10.13 con la misma configuración de compilación existente; requiere prueba en High Sierra real.
