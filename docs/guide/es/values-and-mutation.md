# Valores y mutación

Una de las cosas más tranquilas de Pino es que cambiar una variable nunca altera otra en silencio. Puedes entregar una lista o una estructura a otra parte de tu programa sin temer que vuelva cambiada por sorpresa. Aquí verás cómo funciona esa copia segura, cómo `mut` hace explícitos los cambios y cómo Pino sigue siendo rápido sin recolector de basura ni verificador de préstamos.

## Asignar te da un valor independiente

Imagina que guardas la lista de compras del viernes, haces una copia para el fin de semana y agregas un producto más a esa segunda lista. En Pino, la lista original sigue intacta.

<!-- check: ok -->
```pino
var viernes = ["pan", "leche"]
var finde = viernes
finde:push("queso")

println(viernes)  # ["pan", "leche"]
println(finde)    # ["pan", "leche", "queso"]
```

Las estructuras, mapas y conjuntos obedecen esta misma regla. Nunca tienes que preguntarte si dos nombres apuntan en secreto a la misma caja en memoria ni buscar funciones especiales para clonar datos.

<!-- check: ok -->
```pino
struct Nota {
  mut texto string
}

var borrador = Nota { texto: "Hola" }
var copia = borrador
copia:texto = "¡Hola, mundo!"

println(borrador:texto)  # Hola
println(copia:texto)     # ¡Hola, mundo!
```

Como los valores no tienen una identidad secreta, Pino los compara siempre por su contenido usando `==`. Dos listas con los mismos elementos son sencillamente iguales.

## Elegir entre `val`, `val mut` y `var`

La palabra `mut` viene de "mutable" (que se puede modificar). En Pino existen tres formas de declarar una variable y una forma de permitir que una función cambie un dato externo.

| Forma | Reemplazar el nombre | Cambiar el contenido | Cuándo usarla |
| :--- | :--- | :--- | :--- |
| `val x = ...` | No | No | Todo lo que no cambia (la opción por defecto) |
| `val mut x = ...` | No | Sí | Una lista, mapa o estructura que llenas sin reemplazarla entera |
| `var x = ...` | Sí | Sí | Contadores, totales o cualquier valor que reasignas |
| parámetro `mut` | Sí, dentro de la llamada | Sí, quien llama ve el cambio | Una función diseñada para modificar tus datos |

Observa que `val` congela tanto el nombre como todo lo que hay dentro. Si intentas añadir un elemento a una lista declarada con `val`, Pino te detiene enseguida.

<!-- check: PN3220 -->
```pino
fn main() {
  val fija = [1, 2, 3]
  fija:push(4)
}
```

Usa `val mut` cuando vayas a ir llenando una colección sin reemplazarla por otra nueva. El orden correcto siempre es `val mut`, nunca `mut val`.

<!-- check: ok -->
```pino
fn main() {
  val mut lista = []string
  lista:push("té")
  lista:push("miel")
  println(lista)
}
```

## Dejar que una función modifique tus datos con `mut`

Por defecto, todos los parámetros que recibe una función son de solo lectura. Si deseas que la función cambie la variable que le pasas, escribe `mut` en dos sitios: en el parámetro de la función y en la llamada.

<!-- check: ok -->
```pino
fn dar_bono(mut puntajes []int) {
  puntajes:push(5)
}

fn main() {
  var partida = [10, 12]
  dar_bono(mut partida)
  println(partida)  # [10, 12, 5]
}
```

Escribir `mut` al llamar puede parecer un poco más largo al principio, pero facilita muchísimo la lectura. Con un vistazo sabes qué llamadas solo leen un dato y cuáles pueden cambiarlo.

Si olvidas poner `mut` al llamar, Pino te lo recuerda con un mensaje claro.

<!-- check: PN3223 -->
```pino
fn dar_bono(mut puntajes []int) {
  puntajes:push(5)
}

fn main() {
  var partida = [10, 12]
  dar_bono(partida)
}
```

Pino tampoco te deja pasar la misma variable dos veces como `mut` en una sola llamada, evitando errores sutiles donde dos parámetros se pisan entre sí.

<!-- check: PN3226 -->
```pino
fn intercambiar(mut a int, mut b int) {
  val temp = a
  a = b
  b = temp
}

fn main() {
  var x = 1
  intercambiar(mut x, mut x)
}
```

## Campos y métodos mutables en estructuras

Los campos de una `struct` también son de solo lectura por defecto. Para permitir que un campo cambie después, márcalo con `mut`. Un método que altera algún campo se declara con `mut fn`.

<!-- check: ok -->
```pino
struct Contador {
  mut valor int

  mut fn sumar_uno() {
    valor += 1
  }
}

fn main() {
  var c = Contador { valor: 0 }
  c:sumar_uno()
  c:sumar_uno()
  println(c:valor)  # 2
}
```

Al leer esa estructura ves en un segundo que `sumar_uno` cambia `valor`, mientras que cualquier método normal con `fn` solo puede consultarlo.

## Cómo logra Pino ser rápido y seguro

Quizá te preguntes si copiar listas por todas partes no desperdicia memoria y tiempo. La respuesta es no. Por debajo, Pino utiliza copia al escribir junto con un conteo automático de memoria.

Cuando escribes `val respaldo = viernes`, ambos nombres comparten en silencio la misma memoria mientras nadie modifique nada. Si más tarde cambias `finde`, Pino comprueba si alguien más sigue usando esa memoria: si `viernes` la necesita, hace una copia real justo en ese instante; si tú eres el único dueño, modifica la memoria directamente en el mismo sitio sin copiar nada.

Cuando el último nombre que guardaba un dato desaparece, Pino libera esa memoria de inmediato y de forma ordenada. No hay recolector de basura deteniendo tu programa ni verificador de préstamos pidiéndote anotaciones complicadas.

## Conectar elementos sin referencias enredadas

Como las estructuras se copian en lugar de compartirse por referencia, no se enlazan dos registros metiendo un puntero dentro de otro. En su lugar, guarda todos los elementos en una lista o en un `Pool[T]` ("alberca" o depósito de elementos) y refiérete a cada uno con su `Handle[T]` (un identificador verificado).

<!-- check: ok -->
```pino
struct Planta {
  pub nombre string
  pub mut regada bool
}

fn main() {
  var jardin = Pool[Planta]
  val albahaca = jardin:add(Planta { nombre: "Albahaca", regada: false })
  jardin[albahaca]:regada = true
  println(jardin[albahaca]:nombre, jardin[albahaca]:regada)
}
```

Si más adelante quitas una planta del `Pool`, su identificador antiguo deja de ser válido en vez de apuntar por error a una planta distinta que ocupe ese espacio.

Siguiente: [Proyectos y pruebas](projects-and-testing.md).
