# Bucles y listas

Crear una variable distinta por cada dato se vuelve incómodo en cuanto tienes una lista de compras o varios puntajes de un juego. Las listas guardan elementos en orden, y los bucles te dejan recorrerlos sin repetir la misma línea una y otra vez.

## Guardar varios elementos en una lista

En Pino, una lista ordenada se llama vector. Se escribe entre corchetes `[ ]`, y puedes separar sus elementos con comas o simplemente con espacios cuando resulte claro.

<!-- check: ok -->
```pino
var compras = ["pan", "leche", "manzanas"]
compras:push("té")
println(compras:len)
println(compras[0])
println(compras[3])
```

Los dos puntos (`:`) sirven para pedirle a la lista un dato o una acción. `compras:push("té")` (del inglés "push", empujar o añadir) agrega `"té"` al final, y `compras:len` (de "length", longitud) indica cuántos elementos hay.

Un detalle muy importante: las posiciones empiezan en `0`, no en `1`. El primer elemento es `compras[0]`, el segundo `compras[1]` y el cuarto `compras[3]`.

Si quieres empezar con una lista vacía, escribe los corchetes seguidos del tipo de elementos que va a guardar.

<!-- check: ok -->
```pino
var canciones = []string
canciones:push("Mañana clara")
canciones:push("Último tren")
println(canciones)
```

Recuerda no dejar una coma suelta después del último elemento. Si se te escapa una, Pino te la señala enseguida para que la borres.

<!-- check: PN2007 -->
```pino
val puntajes = [10, 20,]
```

## Repetir tareas con una sola palabra: `for`

En muchos libros y lenguajes verás dos palabras distintas para repetir código: `for` ("para" o "durante") y `while` ("mientras"). Pino simplifica las cosas usando una única palabra: `for`. No existe `while` porque `for` cubre todos los casos según lo que escribas después de ella.

Si quieres repetir algo una cantidad fija de veces, escribe un número tras `for`. Dentro de las llaves aparece automáticamente `it` ("ello" o "este"), que cuenta desde `0` hasta uno menos que ese número.

<!-- check: ok -->
```pino
for 3 {
  println("Vuelta $(it + 1)")
}
```

Si prefieres repetir mientras se cumpla una condición (exactamente lo que en otros lenguajes se llama un bucle `while`), pon una pregunta de sí o no después de `for`.

<!-- check: ok -->
```pino
var agua_ml = 600
for agua_ml > 0 {
  println("Sirviendo 200 ml")
  agua_ml -= 200
}
println("La tetera ya está vacía.")
```

Asegúrate de que algo dentro del bucle acerque la condición a `false`; de lo contrario, se repetiría para siempre.

## Recorrer cada elemento de una lista

Para visitar los elementos en orden, usa `for elemento in lista`. La palabra `in` significa "en" o "dentro de".

<!-- check: ok -->
```pino
val pendientes = ["Regar las plantas", "Comprar huevos", "Llamar a Ana"]
for tarea in pendientes {
  println("- $tarea")
}
```

Si también necesitas saber el número de posición, añade un nombre delante del elemento.

<!-- check: ok -->
```pino
val pistas = ["Inicio", "Horizonte", "Lluvia suave"]
for indice, cancion in pistas {
  println("$(indice + 1). $cancion")
}
```

Dentro del bucle, la variable que recibe cada elemento es solo de lectura, para que no se altere sin querer mientras recorres la lista.

## Salir antes o saltarse un turno

Dos palabras cortas te ayudan a afinar cualquier bucle. `break` ("romper" o "cortar") termina el bucle de inmediato. `continue` ("continuar") salta el resto de esa vuelta y pasa directo a la siguiente.

<!-- check: ok -->
```pino
val temperaturas = [19, 21, 0, 23]
for temp in temperaturas {
  if temp == 0 {
    continue
  }
  if temp > 22 {
    println("Encontré una lectura cálida: $temp")
    break
  }
  println("Lectura: $temp")
}
```

Aquí el `0` se ignora en silencio, luego se muestran `19` y `21`, y el bucle se detiene apenas encuentra `23`.

## Un pequeño contador de puntajes

Juntemos listas, `if` y `for` en un programa completo que suma los puntos de varias rondas y recuerda cuál fue la mejor.

<!-- check: ok -->
```pino
val rondas = [4, 9, 2, 7, 5]
var total = 0
var mejor = 0

for puntos in rondas {
  total += puntos
  if puntos > mejor {
    mejor = puntos
  }
}

println("Puntaje total: $total")
println("Mejor ronda: $mejor")
```

Este patrón de empezar con un acumulador como `total = 0` y actualizarlo paso a paso dentro de un `for` es una de las herramientas que más usarás en programación.

Siguiente: [Funciones](functions.md).
