# Valores ausentes y errores

Los programas conviven con un mundo imperfecto: una lista puede estar vacía, alguien puede escribir `"abc"` en lugar de `"12"`, o un archivo puede no existir. En vez de sorprenderte con un `null` escondido o un cierre brusco, Pino muestra esas posibilidades a plena vista con `Option` y `Result`.

## Cuando algo puede faltar: `Option`

Imagina que tienes una fila de tareas pendientes y sacas la última usando `pop()` ("sacar el último elemento"). Si la lista tiene algo, te entrega la tarea. Si está vacía, no hay nada que devolver.

Pino representa "un valor o nada" con `Option[T]` (del inglés "opción"). Es una `union` integrada con dos casos: `Option::Some(valor)` (`some` significa "alguno" o "hay algo") y `Option::None` (`none` significa "ninguno" o "nada").

<!-- check: ok -->
```pino
var fila = ["Lavar los platos"]
val primero = fila:pop()
val segundo = fila:pop()

println(primero)  # Option::Some("Lavar los platos")
println(segundo)  # Option::None
```

Como `primero` y `segundo` son valores normales, puedes atender ambos casos con `match` o usar la forma corta `or { yield ... }` para elegir un respaldo inmediato. Aquí `or` significa "o si no" y `yield` significa "entrega este valor".

<!-- check: ok -->
```pino
var fila = ["Responder un correo"]
val siguiente = fila:pop() or { yield "Tomar un descanso" }
val despues = fila:pop() or { yield "Tomar un descanso" }

println(siguiente)  # Responder un correo
println(despues)    # Tomar un descanso
```

Si necesitas declarar una variable que empieza vacía y recibirá un valor más tarde, usa `var` y no `val`. Pino no permite dejar un `val` inmutable fijado a un `Option::None` literal.

<!-- check: PN3206 -->
```pino
val apodo Option[string] = Option::None
```

## Cuando un paso puede fallar: `Result`

A veces saber que "no hay nada" no alcanza: necesitas saber por qué falló algo. Cuando conviertes texto a número entero con `int(texto)`, Pino devuelve un `Result[int, string]` (del inglés "resultado").

Un `Result` tiene dos casos: `Result::Success(valor)` (`success` significa "éxito") cuando todo salió bien, y `Result::Failure(motivo)` (`failure` significa "fallo") cuando algo falló. Con `or` puedes recuperarte allí mismo usando `err`, que guarda automáticamente el motivo del error.

<!-- check: ok -->
```pino
val leido = int("42") or {
  println("No pude leer el número: $err")
  yield 0
}
val respaldo = int("hola") or {
  println("No pude leer el número: $err")
  yield 0
}
println(leido, respaldo)
```

Si una función tuya puede fallar, declárala devolviendo un `Result`. Aquí tienes una función pequeña que revisa los minutos de un temporizador de cocina.

<!-- check: ok -->
```pino
fn leer_minutos(texto string) Result[int, string] {
  val minutos = int(texto:trim()) or {
    return Result::Failure("escribe un número entero")
  }
  if minutos <= 0 {
    return Result::Failure("los minutos deben ser positivos")
  }
  return Result::Success(minutos)
}

println(leer_minutos("10"))
println(leer_minutos("-2"))
```

## Pasar el error hacia arriba sin esfuerzo con `?`

Cuando encadenas varios pasos que pueden fallar, repetir `or { return Result::Failure(err) }` en cada línea resulta cansado. El signo `?` después de una llamada significa: "si tuvo éxito, dame el valor; si falló, devuelve ese fallo de inmediato".

<!-- check: ok -->
```pino
fn sumar_textos(a string, b string) Result[int, string] {
  val primero = int(a)?
  val segundo = int(b)?
  return Result::Success(primero + segundo)
}

println(sumar_textos("7", "8"))
println(sumar_textos("7", "ups"))
```

Así el camino normal queda limpio y directo, mientras que todos los posibles fallos siguen siendo visibles en el tipo de retorno de la función.

## Funciones que terminan con éxito sin devolver dato

Algunas funciones solo necesitan confirmar que todo salió bien, sin regresar un número ni un texto. Su tipo de retorno es `Result[void, string]` (`void` significa "vacío", sin valor). En ese caso se escribe `Result::Success` sin paréntesis.

<!-- check: ok -->
```pino
fn validar_edad(edad int) Result[void, string] {
  if edad < 0 {
    return Result::Failure("la edad no puede ser negativa")
  }
  return Result::Success
}

println(validar_edad(20))
```

Si dejas paréntesis vacíos detrás de `Result::Success`, el verificador te avisa con claridad.

<!-- check: PN3313 -->
```pino
fn validar_edad(edad int) Result[void, string] {
  return Result::Success()
}
```

## Cuándo usar `panic`

De vez en cuando verás `panic("motivo")` ("pánico"). A diferencia de `Result`, `panic` detiene el programa completo al instante. Resérvalo para fallos internos que nunca deberían ocurrir dentro de tu propia lógica, y sigue usando `Result` para situaciones normales como un dato mal escrito por el usuario.

Siguiente: [Valores y mutación](values-and-mutation.md).
