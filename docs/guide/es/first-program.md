# Tu primer programa

En este capítulo vas a escribir una sola línea de código en Pino, ejecutarla en tu computadora y ver cómo te responde en la pantalla. No necesitas experiencia previa programando ni saber inglés.

## Comprueba que Pino esté listo

Pino funciona mediante un pequeño comando llamado `pino`. Abre la terminal (PowerShell en Windows, o Terminal en macOS y Linux) y escribe esta línea para verificar que responda.

```bash
pino version
```

Si aparece un texto que empieza por `pino`, ya tienes todo listo para comenzar. Si la terminal dice que no reconoce el comando, revisa los pasos de instalación en el README del proyecto y vuelve a abrir la terminal.

## Tu primer saludo

Crea una carpeta vacía para practicar, por ejemplo `practica-pino`. Dentro de ella crea un archivo de texto llamado `hola.pino` con esta única línea.

<!-- check: ok -->
```pino
println("¡Hola, Pino!")
```

`println` es una abreviatura del inglés "print line", que significa "imprimir una línea". Le pide a la computadora que muestre en pantalla el texto entre comillas y luego salte a la línea siguiente.

Ahora ubícate en esa carpeta desde tu terminal y ejecuta el archivo.

```bash
pino run hola.pino
```

La palabra `run` significa "ejecutar". Si todo salió bien, verás `¡Hola, Pino!` justo debajo del comando. Acabas de escribir y correr tu primer programa real.

## Cambia el mensaje

Programar se vuelve mucho más claro cuando modificas una línea y observas el cambio al instante. Puedes poner varias instrucciones `println` seguidas y Pino las ejecutará una por una, de arriba hacia abajo.

<!-- check: ok -->
```pino
println("Buenos días.")
println("El café ya está listo.")
println("Vamos a aprender con calma.")
```

Guarda el archivo y vuelve a ejecutar `pino run hola.pino`. Cada mensaje aparecerá en el mismo orden en que lo escribiste.

A veces conviene dejar una nota personal dentro del código. Todo lo que escribas después de un `#` es un comentario: Pino lo ignora por completo, así que puedes usarlo para explicarte qué hace una línea o anotar el resultado que esperas ver.

<!-- check: ok -->
```pino
# Mi nota de la mañana
println("Hoy toca té verde.")  # Hoy toca té verde.
```

## Convierte tu archivo en un programa independiente

Al usar `pino run`, Pino compila y ejecuta tu archivo en el momento. Cuando quieras generar un programa real que puedas abrir o compartir directamente, usa `build` (que significa "construir" o "compilar").

```bash
pino build hola.pino
```

Este comando deja un archivo ejecutable en tu carpeta (`hola.exe` en Windows, o `hola` en macOS y Linux). Puedes ejecutarlo directamente desde la terminal sin necesidad de llamar a `pino`.

## Guardar el inicio dentro de `main`

En archivos cortitos basta con escribir líneas sueltas de arriba abajo. Cuando un programa crece un poco, Pino pide colocar las instrucciones de inicio dentro de un bloque llamado `main` (palabra en inglés que significa "principal").

<!-- check: ok -->
```pino
fn main() {
  println("Bienvenido a mi cuaderno.")
  println("Todo comienza en main.")
}
```

Esta versión se ejecuta exactamente igual con `pino run hola.pino`. Pino busca `main` y empieza allí de forma automática. La palabra `fn` es la forma corta de "function" (función), una receta con nombre; la veremos con calma unos capítulos más adelante.

Siguiente: [Valores y tipos](values-and-types.md).
