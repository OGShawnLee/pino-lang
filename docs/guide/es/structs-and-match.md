# Estructuras y match

Cuando tu programa necesita recordar varios datos que van juntos —como el título, las páginas y si ya terminaste un libro—, manejar variables sueltas se vuelve incómodo muy rápido. Pino te permite reunir esos datos con `struct`, representar opciones distintas con `union` y atender cada caso con seguridad usando `match`.

## Agrupar datos con `struct`

La palabra `struct` viene de "structure" (estructura) y sirve para definir la forma de un dato compuesto. En Pino, los nombres de tipos siempre empiezan con letra mayúscula, así se reconocen enseguida en cualquier archivo.

<!-- check: ok -->
```pino
struct Libro {
  titulo string
  paginas int
  terminado bool
}

val novela = Libro { titulo: "El puerto", paginas: 240, terminado: false }
println(novela:titulo)
println("$(novela:paginas) páginas")
```

Para leer un campo de un valor se usan dos puntos (`:`), como en `novela:titulo`. Al crear un `Libro`, Pino te pide rellenar todos sus campos para que nunca se te olvide uno por accidente. Si ya tienes una variable con el mismo nombre del campo, basta con escribir `titulo` en lugar de `titulo: titulo`.

## Darle acciones propias a una estructura

Una función escrita dentro de una `struct` se llama método. Dentro de un método puedes usar los campos directamente por su nombre, sin tener que escribir `this` o `self` delante cada vez.

<!-- check: ok -->
```pino
struct Receta {
  nombre string
  porciones int
  minutos int

  fn resumen() string {
    return "$nombre ($porciones porciones, $minutos min)"
  }
}

val sopa = Receta { nombre: "Sopa de tomate", porciones: 4, minutos: 25 }
println(sopa:resumen())
```

Así los pequeños ayudantes viven junto a los datos que describen. Si en algún método un parámetro coincide con el nombre de un campo, siempre puedes señalar el campo con `self:nombre` (`self` significa "uno mismo").

## Opciones fijas con `enum`

Cuando un dato solo puede tomar un valor de una lista cerrada, usa `enum` (de "enumeration", enumeración). Para elegir una de sus opciones se usan dos pares de dos puntos (`::`) después del nombre del tipo.

<!-- check: ok -->
```pino
enum Tamano { Pequeno Mediano Grande }

val pedido = Tamano::Mediano
println(pedido)
```

Fíjate en la regla visual que Pino mantiene en todas partes: `:` entra a un valor concreto (`sopa:nombre`), mientras que `::` entra a un tipo o módulo (`Tamano::Mediano`).

## Opciones que cargan datos distintos con `union`

A veces cada alternativa lleva una información diferente. En el seguimiento de un pedido, "preparando" no necesita datos extra, "en camino" lleva los minutos que faltan y "entregado" guarda el nombre de quien recibió el paquete. Una `union` (unión) modela esa idea con exactitud.

<!-- check: ok -->
```pino
union Entrega {
  Preparando
  EnCamino(int)
  Entregado(string)
}

val estado = Entrega::EnCamino(12)
println(estado)
```

Una `union` garantiza que `Entrega` siempre esté en un único estado válido. Nunca tendrás registros a medias donde los minutos aparecen rellenados en un pedido ya entregado.

## Revisar cada caso con `match`

Para ver qué opción contiene una `union`, un `enum` o incluso un número, se usa `match` (del inglés "coincidir" o "emparejar"). Cada caso posible empieza con la palabra `when` ("cuando").

<!-- check: ok -->
```pino
union Entrega {
  Preparando
  EnCamino(int)
  Entregado(string)
}

fn describir(e Entrega) string {
  return match e {
    when Entrega::Preparando -> "Preparando tu pedido."
    when Entrega::EnCamino(mins) -> "Llega en $mins minutos."
    when Entrega::Entregado(quien) -> "Entregado a $quien."
  }
}

println(describir(Entrega::EnCamino(12)))
```

Aquí no hace falta una rama `else` porque Pino comprueba que cubriste todas las opciones de `Entrega`. Si mañana agregas un cuarto estado, el compilador te avisará con amabilidad en cada `match` que necesite actualizarse.

Cuando revisas números o textos —donde hay infinitas posibilidades—, añade `else` al final para cubrir todo lo demás.

<!-- check: ok -->
```pino
fn etiqueta_puesto(puesto int) string {
  match puesto {
    when 1 { return "Primer lugar" }
    when 2, 3 { return "Entre los tres primeros" }
    else { return "Participante" }
  }
}

println(etiqueta_puesto(2))
```

En Pino, `else` es siempre la única forma de atrapar el resto de los casos en un `match`. Si escribes un nombre suelto tras `when`, Pino lo rechaza para que nunca confundas una variable nueva con una comparación.

<!-- check: PN3314 -->
```pino
fn mostrar(n int) {
  match n {
    when 1 { println("uno") }
    when otro { println("muchos") }
    else { println("otro") }
  }
}
```

Siguiente: [Valores ausentes y errores](missing-values-and-errors.md).
