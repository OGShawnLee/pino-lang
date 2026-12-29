# Decisiones

Hasta ahora nuestros programas caminaban en línea recta desde la primera línea hasta la última. Los programas útiles necesitan mirar cómo está la situación y elegir qué hacer, igual que decides si llevar paraguas o quedarte en casa.

## Elegir con `if` y `else`

La palabra `if` significa "si" (de condición). Hace una pregunta de sí o no: si la respuesta es `true` (verdadero), Pino ejecuta lo que está dentro de las llaves `{ }`. De forma opcional puedes añadir `else`, que significa "si no", para indicar qué hacer cuando la respuesta es `false`.

<!-- check: ok -->
```pino
val lloviendo = true
if lloviendo {
  println("Lleva paraguas.")
} else {
  println("Basta con unas gafas de sol.")
}
```

Si tienes más de dos opciones, puedes encadenar otra pregunta con `else if` ("si no, si..."). Pino revisa cada condición de arriba abajo y ejecuta solo la primera que resulte verdadera.

<!-- check: ok -->
```pino
val temperatura = 18
if temperatura >= 25 {
  println("Día caluroso.")
} else if temperatura >= 15 {
  println("Día templado.")
} else {
  println("Día fresco.")
}
```

## Hacer preguntas con comparaciones

Para formular una condición se comparan dos valores. Recuerda una diferencia clave: un solo `=` guarda un valor en un nombre, mientras que dos signos `==` preguntan si dos valores son iguales.

| Comparación | Significado |
| :--- | :--- |
| `==` | Es igual a |
| `!=` | No es igual a |
| `<` | Es menor que |
| `<=` | Es menor o igual que |
| `>` | Es mayor que |
| `>=` | Es mayor o igual que |

Las comparaciones sirven tanto para números como para textos. Aquí tienes una prueba sencilla con el total de una compra y un cupón de descuento.

<!-- check: ok -->
```pino
val total = 48
val codigo = "FRESCO"
println(total > 30)          # true
println(codigo == "FRESCO")  # true
println(codigo != "VERANO")  # true
```

## Unir preguntas con `and`, `or` y `not`

Muchas veces necesitas combinar dos condiciones en una sola frase. En Pino estas palabras se escriben con tres términos muy cortos del inglés: `and` ("y"), `or` ("o") y `not` ("no").

<!-- check: ok -->
```pino
val tiene_boleto = true
val puerta_abierta = true
val invitado = false

if (tiene_boleto and puerta_abierta) or invitado {
  println("Adelante, puedes pasar.")
} else {
  println("Por favor espera afuera.")
}
```

Con `and`, ambas partes deben ser verdaderas. Con `or`, basta con que al menos una lo sea. Y `not` invierte la respuesta: convierte `false` en `true` y `true` en `false`.

<!-- check: ok -->
```pino
val ocupado = false
if not ocupado {
  println("Buen momento para salir a caminar.")
}
```

## Elegir un valor en una sola línea

Cuando solo quieres escoger entre dos valores y guardarlo en un nombre, puedes escribir `if` dentro de la misma asignación. En esa forma corta aparece la palabra `then` ("entonces"), y siempre debes incluir `else`.

<!-- check: ok -->
```pino
val productos = 1
val etiqueta = if productos == 1 then "producto" else "productos"
println("Tienes $productos $etiqueta.")
```

Así evitas repetir la misma asignación dos veces y tu frase queda limpia y natural de leer.

## Por qué Pino exige verdaderas preguntas de sí o no

En algunos lenguajes, el número `0` cuenta en silencio como falso y cualquier otro número como verdadero. Pino no permite ese atajo: la condición de un `if` tiene que ser siempre un `bool` real.

<!-- check: PN3112 -->
```pino
val disponibles = 0
if disponibles {
  println("Aún quedan unidades.")
}
```

En su lugar, escribe con claridad `if disponibles > 0` o `if disponibles != 0`. Son apenas un par de teclas más y dejan tu intención clarísima para cualquiera que lea el archivo.

Siguiente: [Bucles y listas](loops-and-lists.md).
