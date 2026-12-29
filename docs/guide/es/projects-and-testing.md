# Proyectos y pruebas

Cuando un programa crece más allá de una sola pantalla, dividirlo en archivos ordenados y comprobar que todo funciona con pruebas automáticas hace que trabajar sea mucho más tranquilo. En este capítulo verás módulos, pruebas integradas, formateo y espacios de trabajo.

## Separar el código en módulos

Un módulo es un archivo dentro de una carpeta llamada `modules/` que empieza con la palabra `module` ("módulo") seguida de su nombre. Solo los elementos marcados con `pub` (de "public", público) se pueden ver desde fuera; lo demás permanece privado.

Guarda este módulo en `modules/Saludos.pino`.

<!-- check: ok group=saludos file=modules/Saludos.pino -->
```pino
module Saludos

fn limpiar(nombre string) string {
  return nombre:trim()
}

pub fn hola(nombre string) string {
  val limpio = limpiar(nombre)
  if limpio == "" {
    return "¡Hola, amigo!"
  }
  return "¡Hola, $limpio!"
}
```

Ahora guarda tu programa en `main.pino`, junto a la carpeta `modules/`. La palabra `import` significa "importar" (traer desde otro archivo).

<!-- check: ok group=saludos file=main.pino -->
```pino
import Saludos

fn main() {
  println(Saludos::hola("  Maya  "))
}
```

Si prefieres llamar a `hola(...)` sin repetir el nombre del módulo, escribe `from Saludos import hola` (`from` significa "desde"). Y cuando un módulo se vuelve grande, Pino también permite dividirlo en varios archivos `.pino` dentro de una carpeta como `modules/Saludos/`.

## Escribir pruebas dentro del mismo Pino

No necesitas instalar ninguna herramienta externa para probar tu código. Pino trae bloques `test` ("prueba") y la instrucción `assert` ("afirmar" o "asegurar que sea cierto"). Guarda tus pruebas en un archivo terminado en `_test.pino` o dentro de una carpeta `test/`.

<!-- check: ok test -->
```pino
fn minutos_a_segundos(minutos int) int {
  return minutos * 60
}

test "convierte minutos a segundos" {
  assert(minutos_a_segundos(2) == 120)
  assert(minutos_a_segundos(0) == 0)
}
```

Ejecuta todas las pruebas desde la terminal con `pino test`. Si además quieres que cualquier fuga de memoria cuente como fallo, agrega `--strict` ("estricto").

```bash
pino test --strict
```

Cada bloque `test` arranca con un estado limpio e independiente, así una prueba nunca altera a la siguiente. Al ejecutar `pino run` o `pino build`, Pino ignora los bloques `test` automáticamente.

También puedes añadir un mensaje opcional en `assert` para explicar qué esperabas si la prueba llega a fallar.

<!-- check: ok test -->
```pino
test "verifica que el título no esté vacío" {
  val titulo = "Notas"
  assert(titulo != "", "el título no debería estar en blanco")
}
```

## Mantener el estilo limpio con `pino fmt`

Discutir sobre espacios y saltos de línea quita energía. Pino incluye un formateador integrado (`fmt` viene de "format", dar formato) que acomoda tus archivos en un estilo claro y consistente.

```bash
pino fmt
```

Si solo quieres revisar si los archivos ya están bien formateados sin modificarlos, añade `--check` ("revisar").

```bash
pino fmt --check
```

## Organizar varios proyectos con `pino.toml`

Cuando quieres compartir una biblioteca entre varios programas, coloca un archivo `pino.toml` en la raíz de tu repositorio para crear un espacio de trabajo (`workspace`).

```toml
[workspace]
members = ["libs/shared", "apps/*"]
```

Dentro de una carpeta miembro como `libs/shared`, puedes añadir de forma opcional otro `pino.toml` indicando el nombre del paquete (`package`) y dónde viven sus módulos.

```toml
[package]
name = "Shared"
modules = "src"
```

Desde cualquier otro programa del espacio de trabajo puedes importar sus módulos por nombre de paquete, por ejemplo `import Shared::Money`. Y con un solo comando revisas, pruebas o formateas todos los proyectos a la vez.

```bash
pino check --workspace
pino test --workspace
pino fmt --workspace --check
```

Siguiente: [Servicios y concurrencia](services-and-concurrency.md).
