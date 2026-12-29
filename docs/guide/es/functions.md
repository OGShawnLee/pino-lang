# Funciones

Cuando una tarea se repite varias veces o un archivo empieza a hacerse largo, conviene ponerle nombre propio a ese conjunto de pasos. Una función agrupa unas pocas líneas bajo un nombre claro para leer el programa de un vistazo y reutilizar la misma lógica sin copiar y pegar.

## Escribir una función sencilla

Para crear una función se usa `fn` (abreviatura de "function", función), un nombre descriptivo, paréntesis para los datos que recibe y llaves `{ }` para los pasos que realiza.

<!-- check: ok -->
```pino
fn saludar(nombre string) {
  println("¡Hola, $nombre! Qué gusto verte.")
}

fn main() {
  saludar("Elena")
  saludar("Mateo")
}
```

En `fn saludar(nombre string)`, `nombre` es el dato de entrada y `string` avisa que debe ser texto. Cuando `main` llama a `saludar("Elena")`, Pino entra en la función, imprime el saludo con `"Elena"` y regresa enseguida a la siguiente línea de `main`.

## Devolver un resultado con `return`

Imprimir sirve para mostrarle algo a una persona, pero muchas veces quieres que la función calcule una respuesta y te la devuelva para seguir usándola. Para eso escribes el tipo de la respuesta después de los paréntesis y utilizas `return` (del inglés "devolver" o "regresar").

<!-- check: ok -->
```pino
fn total_con_propina(cuenta float, porcentaje float) float {
  val propina = cuenta * (porcentaje / 100)
  return cuenta + propina
}

fn main() {
  val pago_final = total_con_propina(40.0, 15.0)
  println("Total a pagar: $pago_final")
}
```

En `total_con_propina`, el `float` escrito antes de `{` promete que la función devolverá un número decimal. En cuanto se ejecuta `return`, la función termina y entrega ese resultado a `pago_final`.

En funciones cortas también puedes omitir el tipo de retorno y dejar que Pino lo deduzca a partir del `return`. Aun así, escribirlo suele ser buena costumbre porque quien lee tu función entiende al instante qué devuelve.

## Dividir un problema en ayudantes pequeños

Las funciones más cómodas de leer hacen una sola cosa bien. Imagina un pequeño programa que resume el clima a partir de una temperatura en grados Celsius.

<!-- check: ok -->
```pino
fn celsius_a_fahrenheit(celsius float) float {
  return (celsius * 9 / 5) + 32
}

fn sensacion(celsius float) string {
  if celsius >= 24 {
    return "cálido"
  }
  if celsius >= 14 {
    return "templado"
  }
  return "fresco"
}

fn main() {
  val hoy = 20.0
  println("Hoy está $(sensacion(hoy)): $hoy C ($(celsius_a_fahrenheit(hoy)) F)")
}
```

Observa lo natural que se lee `main`. Cada función responde una pregunta concreta, así que puedes cambiar o probar una sin enredarte con la otra.

## Dos reglas útiles de Pino

Dentro de un mismo archivo, cada función tiene su propio nombre único: no se permiten dos funciones llamadas igual con distintos tipos de entrada, ni parámetros con valores por defecto escondidos. Si un caso común se repite mucho, escribe una segunda función corta que llame a la primera.

<!-- check: ok -->
```pino
fn preparar_te(tipo string, cucharadas int) string {
  return "Té $tipo con $cucharadas de azúcar"
}

fn te_sin_azucar(tipo string) string {
  return preparar_te(tipo, 0)
}

println(te_sin_azucar("verde"))
println(preparar_te("negro", 2))
```

También es útil saber que las funciones con nombre siempre usan llaves `{ ... }`. Existe una forma corta con flecha (`fn (x) -> x * 2`), llamada lambda, pensada para funciones diminutas sin nombre que se pasan directo a otra operación, como filtrar una lista.

<!-- check: ok -->
```pino
val precios = [3, 12, 8, 25, 6]
val baratos = precios:filter(fn (precio) -> precio < 10)
println(baratos)  # [3, 8, 6]
```

Aquí `filter` significa "filtrar". También verás `it` como atajo para escribir `precios:filter(it < 10)`. Ambas formas hacen lo mismo; elige la que te resulte más clara al leer.

Siguiente: [Estructuras y match](structs-and-match.md).
