# Valores y tipos

Un programa se vuelve mucho más útil cuando puede recordar datos por un momento: el nombre de una canción, cuántas tazas de café quedan o si el horno ya está caliente. En este capítulo verás cómo ponerle nombre a esos datos y cómo Pino distingue los diferentes tipos de información.

## Darle nombre a un valor con `val`

Imagina que quieres guardar dos datos sobre tu bebida favorita. Para darles nombre en Pino se usa la palabra `val`, que viene del inglés "value" (valor).

<!-- check: ok -->
```pino
val bebida = "Café con leche"
val tamano = 12
println(bebida)
println(tamano)
```

Piensa en `val` como pegar una etiqueta sobre un frasco sellado. Una vez que escribes `val bebida = "Café con leche"`, ese nombre queda unido a ese texto y no se puede reemplazar por accidente más adelante.

Usar `val` como primera opción hace que tus programas sean más fáciles de confiar. Cuando releas un archivo días después, sabrás con seguridad que esos valores no cambiaron a escondidas en medio del camino.

## Cambiar un valor con `var`

Hay datos que sí necesitan cambiar con el tiempo, como el puntaje de un juego o las páginas que llevas leídas hoy. Para ellos se usa `var`, que viene de "variable" (algo que puede variar).

<!-- check: ok -->
```pino
var paginas_leidas = 10
println(paginas_leidas)
paginas_leidas = 15
println(paginas_leidas)
```

Fíjate en que solo escribes `var` la primera vez, cuando creas la etiqueta. Más abajo, `paginas_leidas = 15` reemplaza el número guardado por uno nuevo.

Si quieres sumar o restar a lo que ya tenías, existe un atajo muy cómodo. Escribir `pasos += 150` significa exactamente lo mismo que `pasos = pasos + 150`, y con `-=` restas de la misma manera.

<!-- check: ok -->
```pino
var pasos = 200
pasos += 150
pasos -= 50
println(pasos)  # 300
```

## Cuatro clases de datos para el día a día

Todo valor en Pino tiene una clase, que en programación llamamos tipo. Casi siempre Pino la adivina solo a partir del dato que escribiste, aunque ayuda mucho reconocer los cuatro tipos más comunes. Sus nombres vienen del inglés:

| Tipo | Qué guarda | Ejemplo |
| :--- | :--- | :--- |
| `string` | Texto entre comillas dobles (cadena de caracteres) | `"Lima"`, `"tarde lluviosa"` |
| `int` | Números enteros sin punto decimal (integer) | `0`, `42`, `-7` |
| `float` | Números con punto decimal (flotante) | `3.5`, `19.95`, `-0.5` |
| `bool` | Una respuesta de verdadero o falso (booleano) | `true`, `false` |

En Pino, `true` significa "verdadero" (o sí) y `false` significa "falso" (o no). Si alguna vez quieres dejar escrito el tipo para mayor claridad, colócalo justo después del nombre.

<!-- check: ok -->
```pino
val ciudad string = "Cusco"
val tazas int = 3
val precio float = 4.5
val abierto bool = true
println(ciudad, tazas, precio, abierto)
```

Como ves, `println` también acepta varios valores separados por comas y los muestra en una sola línea con un espacio entre ellos.

## Operaciones matemáticas cotidianas

Puedes sumar (`+`), restar (`-`) y multiplicar (`*`) como en una calculadora normal. La división tiene un detalle muy útil en Pino: una sola barra `/` siempre entrega un `float` (número con decimales) para que nunca pierdas parte del resultado sin darte cuenta.

<!-- check: ok -->
```pino
val rebanadas = 5
val personas = 2
println(rebanadas / personas)   # 2.5
println(rebanadas // personas)  # 2
println(rebanadas % personas)   # 1
```

Cuando de verdad busques una división entera que redondee hacia abajo, escribe doble barra `//`. El símbolo `%` entrega lo que sobra al dividir: cinco rebanadas entre dos personas son dos para cada una y una que sobra.

## Meter valores dentro de un texto

Con mucha frecuencia querrás armar una frase mezclando texto y variables. En lugar de ir pegando trozos con `+`, basta con escribir un signo `$` delante del nombre dentro de las comillas.

<!-- check: ok -->
```pino
val plato = "Arepas"
val porciones = 4
val minutos = 15
println("$plato para $porciones listas en $minutos minutos.")
```

A esto se le llama interpolación de texto. Si quieres incluir un cálculo pequeño dentro de la frase, enciérralo entre paréntesis justo después del signo de dólar, así: `$(manzanas + peras)`.

<!-- check: ok -->
```pino
val manzanas = 3
val peras = 4
println("Total de frutas: $(manzanas + peras)")
```

Si alguna vez necesitas escribir literalmente el símbolo `$` en la pantalla, ponle antes una barra invertida (`\$`), como en `"Precio: \$5"`.

## Qué pasa si mezclas tipos por error

Pino prefiere avisarte en lugar de adivinar en silencio cuando algo no encaja. Si intentas guardar un número con decimales en una etiqueta que espera un entero, el verificador detiene el programa con un mensaje claro antes de ejecutarlo.

<!-- check: PN3102 -->
```pino
val cantidad int = 2.5
```

Detectar estos descuidos a tiempo evita muchos dolores de cabeza después. Así puedes corregir el tipo o el número en el mismo instante.

Siguiente: [Decisiones](decisions.md).
