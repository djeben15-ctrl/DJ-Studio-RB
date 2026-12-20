# RB Smart Mix Universal V1.6 — FILTROS
Aplicación independiente para Mac Intel, objetivo macOS 10.13 High Sierra. No reemplaza ni instala DJ Studio RB. Cierra cualquier instancia anterior de RB Smart Mix antes de usar esta edición.

## Instalación
1. Descomprime el ZIP y abre **RB Smart Mix Universal.app**. Si macOS solicita confirmar la apertura, revisa el origen antes de autorizar.
2. Abre la versión de DJ Studio RB que ya utilizas.
3. En Smart Mix, pulsa BIBLIOTECA y selecciona la carpeta de audio (también admite discos externos montados). Puedes activar Fijar para mantener el asistente encima de otras ventanas.

## Modo Universal (versiones antiguas)
1. Selecciona Universal. Arrastra una canción desde Finder al asistente, o usa ABRIR REFERENCIA para escoger el archivo que estás mezclando.
2. Obtén las coincidencias. Arrastra la fila de una sugerencia marcada EN BIBLIOTECA hacia el plato libre en DJ Studio RB. Si tu versión admite archivos arrastrados desde otras aplicaciones, la cargará. Como alternativa, selecciona Ver en Finder y carga el archivo desde allí o con el botón CARGAR de tu mezclador.
3. Para analizar una sugerencia como referencia nueva, selecciónala y pulsa Usar como referencia. No carga el audio en la mezcladora ni cambia automáticamente la canción que está sonando.
4. Cuando cambie la canción de referencia, repite el paso 1. Si la lectura accesible no está disponible, las ediciones antiguas sin puente requieren esta referencia manual.

## Modo Automático (versiones con puente local)
Selecciona Automático, espera Conectado a DJ Studio RB, carga una pista en el plato y elige AUTO, A o B según el deck que quieras seguir. Selecciona una sugerencia local y pulsa Cargar A/B. La conexión es local (127.0.0.1), no necesita Internet. Si el mezclador no ofrece el puente, el asistente intenta leer los nombres de las pistas y los botones PLAYING usando Accesibilidad. Para activar esa lectura, pulsa Permiso y en Preferencias del Sistema > Seguridad y privacidad > Privacidad > Accesibilidad autoriza RB Smart Mix Universal; reinicia el asistente si macOS lo requiere. Selecciona BIBLIOTECA con las canciones que usas. La lectura usa exclusivamente los controles accesibles de DJ Studio RB, nunca el audio. Si la versión no expone esos controles o hay nombres de archivos duplicados, utiliza Universal. Cuando ambos platos estén sonando, elige A o B si prefieres una referencia concreta. Soltar una referencia manual cambia a Universal para que los mensajes automáticos no sobrescriban la referencia.

## Catálogo y filtros
- Activo: habilita las recomendaciones.
- Internet: desactivado inicialmente. Actívalo para descargar el catálogo de éxitos Billboard #1 y consultar datos disponibles. Si lo desactivas, usa el catálogo guardado. Solo se realiza consulta de metadatos; no descarga canciones.
- Año + Key: año y tonalidad exactos. Armónica: año y claves compatibles. Cercanas: +/- 2 años y claves compatibles.
- Ajustes: permite corregir año y tonalidad, importar CSV y actualizar hits.
- Año + Key y Armónica siempre usan el año de estreno informado, nunca un año de ranking. No hay sugerencias provisionales de otro año.

Ejemplo de encabezado CSV:
artist,title,year,key,bpm,rank,genre,path,year_kind

Los datos deben ser reales; las canciones con key faltante no pueden satisfacer un filtro tonal. El catálogo no incluye archivos de audio. EN BIBLIOTECA significa que se encontró el archivo local; CATÁLOGO significa que no se localizó. La compatibilidad armónica y el BPM son orientaciones: comprueba la mezcla con auriculares.

## Requisitos y límites
El modelo musical y los archivos se analizan en segundo plano. No se instala STEMS ni se modifica tu mezclador, biblioteca de audio o MIDI. La conexión automática requiere la versión compatible con el puente RB; el modo manual sirve también sin DJ Studio RB. La compilación se configura para Intel 10.13; verifica la apertura y el arrastre de archivos en el Mac real.

## V1.2: recomendaciones desde la primera apertura
Se incluye un catálogo offline de 1177 registros de éxitos #1 de la lista Billboard Hot 100, de 1958 al 11/01/2025. El año de la lista no es necesariamente el de estreno. No contiene canciones ni letras, solamente metadatos. La casilla Internet permite actualizar y consultar datos adicionales; no es necesaria para usar el catálogo incluido.

Si no aparece ninguna sugerencia, prueba Cercanas o Solo Key. Solo Key elimina expresamente la condición del año, conserva la compatibilidad tonal y ordena por tonalidad exacta, ranking y cercanía de BPM. Si la tonalidad no se conoce, corrígela en Ajustes. Los años de lista no se aceptan en los filtros de estreno; las etiquetas de archivos locales se identifican como datos declarados.

Al elegir BIBLIOTECA se indexan las etiquetas de tus canciones sin analizar las ondas de todos los archivos. Las pistas locales con información suficiente se muestran como LOCAL (sin ranking): no se afirma que hayan sido éxitos. Si faltan claves, entra en Ajustes > Analizar Keys de biblioteca, idealmente con el mezclador detenido; la estimación usa un hilo de trabajo y guarda los resultados por archivo y fecha de modificación. No se inventa año cuando no existe información; usa Solo Key para sugerencias sin año. El análisis tonal de audio es estimativo. Comprueba la compatibilidad a oído. 

## V1.3: Rankings de Spotify y Shazam
1. Pulsa Rankings y abre la fuente/region deseada (Peru o Global). El navegador puede requerir iniciar sesion en Spotify.
2. Desde el sitio oficial, descarga la lista en CSV. No se descargan audios.
3. En Smart Mix, pulsa Rankings > Importar CSV > la fuente y region correctas. Se conserva la lista localmente en rankings.csv. Si el periodo ISO YYYY-MM-DD aparece en el nombre del archivo o en una columna de fecha del ranking, queda registrado; si no, no se inventa una fecha. Para evitar mezclar paises en un archivo, importa cada lista por separado.
4. El filtro de fuente permite Todas, Billboard, Spotify, Shazam y Biblioteca local. Seleccionar Ver Top muestra los puestos sin filtros musicales. Desactivalo para buscar por anio y Key.
5. Las listas CSV normalmente no contienen Key ni BPM. Smart Mix intenta completar estos datos con coincidencias exactas de artista y titulo en la biblioteca local y los catalogos existentes. Si no se conocen, el Top muestra Key ? y esas pistas no entran en las recomendaciones armonicas. Analiza Keys de biblioteca si quieres buscar mezclas con canciones locales sin etiquetas. Las canciones solo se cargan si el archivo de audio existe en tu biblioteca.
6. El ano de una lista no demuestra el ano de estreno. Los filtros por año usan datos de lanzamiento; Ver Top y Solo Key no tienen restricción de año. Si el ranking tiene ano de lista, se muestra como lista, no como estreno. Se conservan historiales por fuente, mercado y fecha; importar el mismo periodo lo reemplaza. Si el CSV no indica fecha, nuevas importaciones de la misma fuente y mercado sin fecha reemplazan las anteriores.

Las plataformas tienen controles de acceso propios. No se integran APIs privadas, claves ni captchas; se importa el CSV de forma manual. Los rankings se pueden utilizar sin Internet una vez guardados. No se afirma que un archivo local sin ranking sea un exito de la lista.

Fuentes oficiales: https://charts.spotify.com/ ; https://www.shazam.com/charts/top-200/peru ; https://www.shazam.com/charts/top-200/world .

## V1.4 FAST: recomendaciones sin esperar el BPM
- Al cargar una pista, la búsqueda usa primero etiquetas, catálogo local y caché de referencias por archivo y fecha de modificación. Los análisis se guardan para posteriores sesiones.
- Si falta Key, analiza primero 12 ventanas de audio; si la confianza no basta, vuelve al análisis de 40 ventanas. Son estimaciones, verifica a oído.
- El BPM no bloquea las sugerencias: se calcula después en segundo plano sobre hasta 30 segundos de audio, y actualiza el orden. No cambia el BPM de los platos ni modifica el archivo.
- En V1.5 se elimina la búsqueda provisional por Key en los modos con año. Si quieres ignorar el año, selecciona explícitamente Solo Key.
- Las consultas de metadatos y descargas de catálogo se procesan por separado. El catálogo y los rankings importados se reutilizan sin recargar ni ordenar todos sus datos en cada búsqueda. La biblioteca muestra resultados parciales durante el indexado.
- Los resultados pueden tardar más si faltan etiquetas, el disco es lento o la Key no es clara. Recomendamos analizar la biblioteca antes de tocar en vivo.

## V1.5 YEAR FIX: año de estreno, no año de ranking
- **Año + Key:** muestra únicamente coincidencias por el mismo año de lanzamiento informado y la misma tonalidad exacta. **Armónica:** mismo año con tonalidades compatibles. **Cercanas:** amplía expresamente a +/- 2 años. **Solo Key:** ignora el año. Ver Top explora puestos, sin recomendar por año o Key.
- No se utiliza el año del #1 de Billboard ni la fecha de descarga/ranking de Spotify o Shazam como fecha de estreno. Una pista de 2019 que reaparece en una lista de 2023 no se clasifica como estreno de 2023. Si falta el año de referencia, activa Internet para buscarlo o completa el dato en Ajustes > Buscar; no aparecen coincidencias de otros años por defecto.
- Los resultados muestran primero el año y la clase de dato: estreno MB (primer lanzamiento de la grabación encontrado por coincidencia de MusicBrainz), estreno informado, año declarado (dataset) o año etiqueta (metadatos del archivo). Las etiquetas y las fechas declaradas pueden corresponder a reediciones; revisa y corrige manualmente si es necesario. Las fechas en conflicto de igual confianza se excluyen hasta que se resuelvan.
- Se incorpora una muestra histórica de 854 canciones muy reproducidas según el conjunto de datos de 2023, con año declarado, BPM y clave. No son rankings oficiales vigentes; el puesto se calcula por reproducciones dentro de esa muestra. No hay audio. Los años no se verificaron individualmente.
- Internet permite consultar MusicBrainz por artista/título exactos, guardar el primer lanzamiento encontrado y completar en segundo plano hasta 8 candidatos por referencia/filtro. Los resultados disponibles se muestran de inmediato y solo se añaden nuevas coincidencias si el año corresponde. Las consultas están espaciadas al menos 1.1 s; si no hay coincidencia exacta o no existe información, no se inventa el año.
- Para importar datos propios, usa year_kind=release para un año de estreno explícito o year_kind=reported para una fecha declarada. Un CSV sin una clase de año no puede demostrar que sea año de estreno. El año de lista debe usar year_kind=chart. No se garantiza que cada pista de 2024 o posterior tenga datos offline: incorpora catálogos o activa Internet.

## V1.6: filtros independientes y búsqueda manual
Los seis botones son mutuamente excluyentes. La selección inicial sigue siendo Año + Key. Los campos Año y Key y el botón Buscar están visibles siempre, incluso sin cargar una canción. El modo Ver Top se desactiva al seleccionar cualquiera de los filtros de recomendaciones.

| Filtro | Año de estreno informado | Tonalidad |
|---|---|---|
| Solo año | Exactamente el año escrito o detectado | Cualquier tonalidad, incluida Key desconocida |
| Solo Key | Cualquiera, incluso desconocido | Exactamente la Key indicada |
| Solo armonía | Cualquiera, incluso desconocido | Camelot compatible |
| Año + Key | Mismo año | Misma Key |
| Año + armonía | Mismo año | Camelot compatible |
| Cercanas (+/-2) | Año indicado, más o menos dos | Camelot compatible |

Para buscar 2018 sin importar la Key, pulsa Solo año, escribe 2018 y pulsa Buscar. Para buscar mezclas con la clave 8A sin importar el año, pulsa Solo armonía, escribe 8A y pulsa Buscar. Para usar los dos criterios a la vez selecciona Año + armonía o Año + Key. Solo Key ahora significa tonalidad exacta; Solo armonía conserva el antiguo modo Solo Key con Camelot compatible. Las fechas de listas siguen excluidas en los modos por año. Sin datos suficientes, activa Internet o agrega catálogos/etiquetas; no se fabrican coincidencias.

## V1.7 - RB SET INTELIGENTE

1. Abre RB Smart Mix Universal, carga la carpeta BIBLIOTECA y espera a que termine de indexar. Si faltan tonalidades o tempos, pulsa Ajustes > Analizar Key / BPM biblioteca **antes** de la sesion: el analisis de audio puede tardar.
2. Pulsa **SET INTELIGENTE**. Si hay una pista de referencia cargada, comienza con esa pista. Quita la referencia o pulsa Vaciar para empezar de cero.
3. Elige duracion objetivo (30/60/90/120 min) y minutos planeados por pista (2/2.5/3/4). Por ejemplo, 60 min a 2.5 min por pista = 24 pistas. Es un plan aproximado, no la duracion real del audio.
4. Elige modo **Key + BPM compatibles** (Camelot compatible y diferencia maxima de BPM elegida) o **Flexible (avisos)** para incluir pistas con mayor diferencia de tempo, Key incompatible o datos incompletos. Flexible indica los cambios y no altera el audio ni el BPM.
5. Opcionalmente escribe genero (segun etiquetas del catalogo) y rango de anios de estreno. Para un solo anio, escribe el mismo anio en ambos campos. Un ranking no demuestra el anio de estreno y no se usa como tal. Pulsa Buscar siguientes. Solo biblioteca muestra pistas con ruta local; desmarca para explorar tambien los catalogos guardados.
6. Pulsa Completar set para ordenar automaticamente las pistas restantes hasta el objetivo, segun los filtros. Si faltan candidatos, el plan queda incompleto sin rellenar con canciones incorrectas. Tambien puedes seleccionar una sugerencia y pulsar Anadir al set o hacer doble clic.
7. En Flexible, si quieres una siguiente pista con cambio de BPM/Key, selecciona esa pista destino y pulsa **Puente + destino**. Busca una tercera pista que permita dos transiciones compatibles y, si la encuentra, anade la pista puente y la destino. Si no existe una pista puente dentro de los filtros, avisa sin inventarla.
8. Edita el orden con Subir/Bajar, Quitar o Vaciar. Cada fila muestra compatibilidad estimada, cambios de estilo o datos faltantes y un consejo de transicion. Comprueba las transiciones de oido: no analiza frases ni genera efectos o mezclas de audio.
9. Exporta CSV para conservar el plan entero (incluye canciones del catalogo, anio, Key, BPM, genero, tiempos planeados y consejos). Exporta M3U8 para obtener una lista de archivos locales existentes, en orden. Las pistas sin archivo local no se incluyen en M3U8 y el estado indica el numero exportado. Importa el M3U8 en un reproductor compatible o abre las canciones desde tu biblioteca DJ. Exporta antes de cerrar la ventana; no se guarda automaticamente la sesion.
10. Este modo usa una copia del catalogo disponible al abrir la ventana, con datos locales/guardados. No requiere Internet para crear el plan, no transmite audio y no descarga canciones. Cierra y reabre Set Inteligente despues de actualizar rankings o terminar el analisis de biblioteca.

## V1.8 - SET INTELIGENTE EN VIVO

El boton **SET INTELIGENTE** cambia la lista existente a recomendaciones por genero del deck activo. No abre otra ventana. Pulsa otra vez para volver a filtros de anio, Key y armonia. La planificacion por duracion de V1.7 se sustituye por esta modalidad en vivo.

1. Pulsa **ANALIZAR CARPETA** y selecciona tu carpeta principal de musica. Se incluyen subcarpetas. Primero se indexan etiquetas de genero, artista, titulo, anio, BPM y Key; las coincidencias aparecen mientras continua el analisis de audio de BPM/Key faltantes.
2. El indice se guarda en el directorio de datos de RB Smart Mix (library-index.csv) y se recuerda la carpeta. Al abrir la aplicacion se valida la fecha de modificacion y tamano; las pistas sin cambios no requieren recalcular. Pulsa ANALIZAR CARPETA de nuevo para completar pendientes; no se escriben etiquetas en los originales.
3. Abre DJ Studio RB y reproduce una pista. En AUTO se usa la referencia activa comunicada por el DJ o detectada mediante la lectura de platos disponible. Si ambos platos estan activos, selecciona A o B manualmente cuando sea necesario.
4. Pulsa SET INTELIGENTE. Las coincidencias del mismo genero aparecen en la lista principal, primero las locales, ordenadas por armonia y BPM cuando se conocen. El filtro de fuente sigue funcionando. Arrastra una pista al plato o usa los botones de carga.
5. El genero proviene de etiqueta, coincidencia exacta del catalogo o una subcarpeta con nombre reconocido (Salsa, Reggaeton, Cumbia, etc.). Esta ultima es una inferencia de organizacion, no un clasificador de audio. Si falta o es incorrecto, escribe el genero en el campo y pulsa Buscar. Al cambiar la referencia, vuelve a la deteccion automatica. Deja el campo manual vacio para restaurarla.
6. Si no hay coincidencias, revisa el genero, la fuente y la carpeta. No se muestran pistas de otros generos como si fueran iguales. El programa no inventa BPM ni Key cuando el analisis no puede estimarlos.

Haz el analisis completo antes de una mezcla exigente en equipos de pocos recursos. En funcionamiento normal se reutiliza el indice y no hace falta Internet para los archivos locales.

## V1.9 - Correccion de recomendaciones en vivo

- **SET INTELIGENTE** activa la vista y refresca si se pulsa otra vez. Para regresar a los filtros anteriores, usa **Filtros**. La busqueda inicia con todas las fuentes.
- El campo acepta un genero (por ejemplo Reggaeton) o texto de artista (Daddy Yankee, daddy). Si se borra el campo y se pulsa Buscar o Set Inteligente, se restablece Auto. Si el texto no coincide con un genero pero si con artista o titulo, se muestra "Artista / texto", no se afirma que sea el mismo genero.
- Corrige nombres DJ como "100 - Daddy Yankee - IMPACTO (In Flow)" para no confundir 100 con el artista. Muestra candidatos por nombre de archivo desde el comienzo del escaneo, aunque aun no se hayan leido todas las etiquetas. Se leen asimismo etiquetas ID3v1 y nombres de carpetas como "01 - Reggaeton 2000-2010". Conserva los BPM y Keys ya analizados de archivos no modificados.
- Primero muestra el mismo genero comprobado por etiqueta, carpeta o catalogo; si el genero de referencia no se conoce, puede estimarlo por consenso de al menos tres pistas etiquetadas del mismo artista (80% o mas de las etiquetas coincidentes), y lo indica. No clasifica el genero de audio.
- Si no hay coincidencias, con **Ampliar si no hay coincidencias** activado busca familia musical, artista, misma carpeta, BPM/Key o biblioteca. Cada tipo de alternativa se identifica; no se presenta como genero exacto. Desmarca Ampliar para exigir coincidencia de genero (la busqueda de texto explicita sigue disponible).
- Para diagnosticar, revisa el progreso y numero de canciones con genero, la referencia A/B y la fuente. La lista debe aparecer aunque el analisis completo siga en progreso si hay archivos locales detectados. Si no hay archivos ni metadatos compatibles, analiza la carpeta, escribe un genero o artista, o cambia fuente a Todas.


## V2.0 - Biblioteca LITE (Mac Intel)

1. Pulsa **ANALIZAR CARPETA** y elige la carpeta principal. Incluye las subcarpetas.
2. Deja terminar el primer analisis antes de una sesion exigente. Se guardan titulo, artista, etiquetas, genero, anio disponible, BPM y Key Camelot. Solo se estima BPM/Key cuando faltan etiquetas; una tonalidad no concluyente queda vacia. El genero proviene de etiquetas, carpetas o catalogos, no de un clasificador de audio.
3. **Pausar** detiene el trabajo al final de la pista en curso (puede tomar unos segundos). Guarda el avance y permite usar el indice. **Continuar** retoma el trabajo. El analizador trabaja a prioridad baja y publica el progreso sin reconstruir la lista completa en cada pista.
4. La proxima vez, abre Smart Mix con la misma carpeta/disco conectado. Se verifica el indice guardado y solo se leen etiquetas nuevas o modificadas; no se inicia un nuevo analisis de audio automatico. Usa **Completar analisis** para procesar las pistas pendientes, nuevas o modificadas.
5. Pulsa **SET INTELIGENTE**, o **Filtros** para elegir anio, Key y armonia. Se consulta el indice en memoria sin decodificar las canciones candidatas. Puedes usarlo sin Internet. Al pasar el raton sobre el estado del analisis, se ven los totales de BPM, Key y genero disponibles.
6. El indice se guarda aproximadamente cada 30 segundos mientras hay cambios, al pausar y al finalizar. Si cierras la app antes de completar, pulsa Completar analisis al volver a abrirla; se recupera lo guardado. Un cierre brusco puede requerir repetir el ultimo tramo sin guardar. No se modifican los archivos de musica.

## V2.1 - Archivo CSV del analisis

- El indice interno sigue guardandose automaticamente como **library-index.csv**, aproximadamente cada 30 segundos durante el analisis con cambios, al pausar y al finalizar. Contiene ruta, artista, titulo, BPM, Key Camelot, genero, anio, revision del archivo y datos adicionales. Se reutiliza al volver a abrir Smart Mix.
- Pulsa el nuevo boton **CSV** al lado de Pausar/Completar analisis. **Ver CSV guardado en Finder** abre la ubicacion real del indice. **Guardar copia CSV...** permite elegir un destino (por defecto Documentos/RB-Smart-Mix-Biblioteca.csv). Es una copia del ultimo avance guardado, no una nueva lectura de audio. Al terminar la copia se muestra en Finder.
- Si aun no existe el archivo, inicia ANALIZAR CARPETA y espera al primer guardado. Si deseas una copia del avance mas reciente mientras analiza, pulsa Pausar, espera a que aparezca En pausa y luego exporta.
- Puedes abrir una copia en Numbers, Excel o LibreOffice. Los campos sin datos quedan vacios o con 0 en los campos numericos. No edites el indice interno mientras Smart Mix esta abierto. El CSV contiene rutas locales: guardalo de forma privada si lo compartes. No contiene el audio ni modifica las canciones.

## V2.2 - SET IA LOCAL (solo Set Inteligente)

- ANALIZAR CARPETA: elige la carpeta principal del disco externo. Conserva el archivo CSV de BPM/Key, genero y anio; completa el analisis de archivos pendientes. No se necesita descargar un modelo ni repetir el analisis de audio guardado.
- Reproduce una pista de referencia y pulsa SET INTELIGENTE. Solo se recomiendan rutas del indice de la biblioteca seleccionada que existen fisicamente. No se muestran canciones de un ranking que no poseas.
- Primero mismo genero con BPM dentro de +/-8% y Key Camelot igual o compatible. No se recomienda una pista con BPM conocido fuera del rango, Key conocida incompatible o genero conocido no relacionado. Si falta un dato musical puede haber coincidencias parciales del mismo genero, marcadas como tales, siempre que el otro dato coincida. Si falta el genero, se exige BPM y Key compatibles mas el mismo artista/carpeta; se avisa que el genero no esta comprobado. La casilla Genero relacionado permite familias musicales relacionadas con ambos datos musicales compatibles. Sin evidencia suficiente, no inventa sugerencias.
- Ordena por tempo, armonia, certeza del genero, cercania de anio cuando se conoce, ranking disponible y preferencias aprendidas. El modelo ligero cuenta transiciones artista-a-artista observadas en reproduccion confirmada mientras SET IA esta activo, guarda las preferencias en tu Mac y usa un bonus limitado: nunca anula las reglas de compatibilidad. No es un clasificador neuronal de audio.
- Evita repetir las ultimas 16 pistas observadas en la sesion; Nueva sesion permite recomendarlas nuevamente sin borrar las preferencias aprendidas. En cada fila se indica el motivo de compatibilidad; pasa el raton para verlo completo. El campo manual acepta genero o filtro por artista/titulo sin relajar BPM/Key. Los filtros de anio y armonia tradicionales se mantienen en Filtros.
- En equipos/versiones donde no se detecta la reproduccion real, las recomendaciones siguen funcionando, pero el aprendizaje de transiciones puede ser limitado. Los datos permanecen locales; sin Internet sigue funcionando. El genero procede de etiquetas, carpetas, catalogos o consenso de artista, no se inventa mediante audio.
