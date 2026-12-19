# RB Smart Mix Universal V1.4 FAST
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
- Solo año de estreno: exige registros que correspondan al lanzamiento. El año de la lista Billboard no equivale necesariamente al estreno; para buscar estrenos exactos importa un CSV.

Ejemplo de encabezado CSV:
artist,title,year,key,bpm,rank,genre,path,year_kind

Los datos deben ser reales; las canciones con key faltante no pueden satisfacer un filtro tonal. El catálogo no incluye archivos de audio. EN BIBLIOTECA significa que se encontró el archivo local; CATÁLOGO significa que no se localizó. La compatibilidad armónica y el BPM son orientaciones: comprueba la mezcla con auriculares.

## Requisitos y límites
El modelo musical y los archivos se analizan en segundo plano. No se instala STEMS ni se modifica tu mezclador, biblioteca de audio o MIDI. La conexión automática requiere la versión compatible con el puente RB; el modo manual sirve también sin DJ Studio RB. La compilación se configura para Intel 10.13; verifica la apertura y el arrastre de archivos en el Mac real.

## V1.2: recomendaciones desde la primera apertura
Se incluye un catálogo offline de 1177 registros de éxitos #1 de la lista Billboard Hot 100, de 1958 al 11/01/2025. El año de la lista no es necesariamente el de estreno. No contiene canciones ni letras, solamente metadatos. La casilla Internet permite actualizar y consultar datos adicionales; no es necesaria para usar el catálogo incluido.

Si no aparece ninguna sugerencia, prueba Cercanas o Solo Key. Solo Key elimina expresamente la condición del año, conserva la compatibilidad tonal y ordena por tonalidad exacta, ranking y cercanía de BPM. Si la tonalidad no se conoce, corrígela en Ajustes. Solo año de estreno excluye los registros de listas y los archivos locales no verificados.

Al elegir BIBLIOTECA se indexan las etiquetas de tus canciones sin analizar las ondas de todos los archivos. Las pistas locales con información suficiente se muestran como LOCAL (sin ranking): no se afirma que hayan sido éxitos. Si faltan claves, entra en Ajustes > Analizar Keys de biblioteca, idealmente con el mezclador detenido; la estimación usa un hilo de trabajo y guarda los resultados por archivo y fecha de modificación. No se inventa año cuando no existe información; usa Solo Key para sugerencias sin año. El análisis tonal de audio es estimativo. Comprueba la compatibilidad a oído. 

## V1.3: Rankings de Spotify y Shazam
1. Pulsa Rankings y abre la fuente/region deseada (Peru o Global). El navegador puede requerir iniciar sesion en Spotify.
2. Desde el sitio oficial, descarga la lista en CSV. No se descargan audios.
3. En Smart Mix, pulsa Rankings > Importar CSV > la fuente y region correctas. Se conserva la lista localmente en rankings.csv. Si el periodo ISO YYYY-MM-DD aparece en el nombre del archivo o en una columna de fecha del ranking, queda registrado; si no, no se inventa una fecha. Para evitar mezclar paises en un archivo, importa cada lista por separado.
4. El filtro de fuente permite Todas, Billboard, Spotify, Shazam y Biblioteca local. Seleccionar Ver Top muestra los puestos sin filtros musicales. Desactivalo para buscar por anio y Key.
5. Las listas CSV normalmente no contienen Key ni BPM. Smart Mix intenta completar estos datos con coincidencias exactas de artista y titulo en la biblioteca local y los catalogos existentes. Si no se conocen, el Top muestra Key ? y esas pistas no entran en las recomendaciones armonicas. Analiza Keys de biblioteca si quieres buscar mezclas con canciones locales sin etiquetas. Las canciones solo se cargan si el archivo de audio existe en tu biblioteca.
6. El ano de una lista no demuestra el ano de estreno. Solo anio de estreno filtra por datos de lanzamiento. Si el ranking tiene ano de lista, se muestra como lista, no como estreno. Se conservan historiales por fuente, mercado y fecha; importar el mismo periodo lo reemplaza. Si el CSV no indica fecha, nuevas importaciones de la misma fuente y mercado sin fecha reemplazan las anteriores.

Las plataformas tienen controles de acceso propios. No se integran APIs privadas, claves ni captchas; se importa el CSV de forma manual. Los rankings se pueden utilizar sin Internet una vez guardados. No se afirma que un archivo local sin ranking sea un exito de la lista.

Fuentes oficiales: https://charts.spotify.com/ ; https://www.shazam.com/charts/top-200/peru ; https://www.shazam.com/charts/top-200/world .

## V1.4 FAST: recomendaciones sin esperar el BPM
- Al cargar una pista, la búsqueda usa primero etiquetas, catálogo local y caché de referencias por archivo y fecha de modificación. Los análisis se guardan para posteriores sesiones.
- Si falta Key, analiza primero 12 ventanas de audio; si la confianza no basta, vuelve al análisis de 40 ventanas. Son estimaciones, verifica a oído.
- El BPM no bloquea las sugerencias: se calcula después en segundo plano sobre hasta 30 segundos de audio, y actualiza el orden. No cambia el BPM de los platos ni modifica el archivo.
- Si falta el año pero existe Key, aparecen sugerencias provisionales por tonalidad con un aviso explícito (no se afirma que sean del mismo año). Al recibir el año, se aplica de nuevo tu filtro original; Año + Key sigue exigiendo ambos datos cuando están disponibles.
- Las consultas de metadatos y descargas de catálogo se procesan por separado. El catálogo y los rankings importados se reutilizan sin recargar ni ordenar todos sus datos en cada búsqueda. La biblioteca muestra resultados parciales durante el indexado.
- Los resultados pueden tardar más si faltan etiquetas, el disco es lento o la Key no es clara. Recomendamos analizar la biblioteca antes de tocar en vivo.
