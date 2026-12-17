# RB Smart Mix — aplicación independiente

RB Smart Mix se compila como una aplicación macOS propia y separada de DJ Studio RB. No es una ventana flotante ni un panel integrado dentro del mezclador.

## Aplicaciones
- **DJ Studio RB.app**: mezcladora, motor de audio, biblioteca, Pioneer DDJ-RB y reproducción.
- **RB Smart Mix.app**: recomendaciones por Año + Key, Armónica y Cercanas, catálogo Online/Offline y búsqueda en la biblioteca local.

Puedes abrir y cerrar cada aplicación por separado. RB Smart Mix también permite abrir una pista de referencia y elegir una carpeta de música sin iniciar DJ Studio RB.

## Comunicación entre aplicaciones
Cuando ambas aplicaciones están abiertas, se comunican únicamente mediante UDP en localhost:
- DJ Studio RB envía a RB Smart Mix el deck, la ruta de la pista y el BPM detectado.
- RB Smart Mix envía a DJ Studio RB la solicitud para cargar una recomendación en el Deck A o B.
- El tráfico se limita a 127.0.0.1; no se envían datos musicales por la red local ni por internet.

La recomendación y el análisis se ejecutan en RB Smart Mix, sin abrir ventanas dentro del mezclador. La conexión no modifica el motor de audio ni el mapeo de la Pioneer DDJ-RB.

## macOS compatible
Objetivo de compilación: Intel x86_64, macOS 10.13 High Sierra o posterior. La compilación automatizada no sustituye la prueba real en el Mac del usuario.

## Uso
1. Abre DJ Studio RB.
2. Abre RB Smart Mix por separado.
3. En RB Smart Mix, selecciona la carpeta de música en **BIBLIOTECA**.
4. Carga una canción en DJ Studio RB. RB Smart Mix recibe el deck activo y actualiza las recomendaciones.
5. Selecciona una sugerencia y pulsa Cargar A o Cargar B para enviarla al mezclador.

Si RB Smart Mix se abre sin DJ Studio RB, puedes usar **ABRIR REFERENCIA** para analizar una canción manualmente y explorar recomendaciones.
