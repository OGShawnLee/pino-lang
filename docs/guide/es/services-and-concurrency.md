# Servicios y concurrencia

Todo lo que aprendiste hasta ahora —valores, estructuras, `Option`, `Result`, módulos y pruebas— escala sin cambiar de mentalidad hacia servicios reales y tareas simultáneas. En este último capítulo verás cómo enviar y leer datos JSON por HTTP y cómo pasar mensajes seguros entre tareas en segundo plano.

## Trabajar con JSON usando `@@JSON`

JSON es un formato de texto muy común para intercambiar datos en internet. Pino convierte estructuras a JSON y de vuelta sin código repetitivo. La anotación `@@JSON` te deja adaptar los nombres de los campos cuando el servicio usa otro estilo de escritura, como `camelCase`.

<!-- check: ok -->
```pino
@@JSON(rename_all = "camelCase")
struct PedidoTe {
  pedido_id int
  nombre_te string
  frio bool
}

fn main() {
  val pedido = PedidoTe { pedido_id: 7, nombre_te: "Jazmín", frio: true }
  val texto = json_encode(pedido)
  println(texto)
  val vuelta = json_decode[PedidoTe](texto) or { return }
  println(vuelta:nombre_te)
}
```

Al leer JSON que llega de fuera, `json_decode` devuelve un `Result`, así un texto mal formado nunca hace caer tu servicio en silencio.

## Un pequeño servicio JSON con `STD::REST`

La biblioteca estándar de Pino incluye `STD::REST`, un servidor y enrutador HTTP escrito completamente en Pino. Defines las rutas, escribes funciones que devuelven `HTTPResponse`, congelas el enrutador con `freeze()` ("congelar") y empiezas a escuchar peticiones.

<!-- check: ok no-run -->
```pino
from STD::REST import Context, Router, Server

@@JSON(rename_all = "camelCase")
struct Nota {
  nota_id string
  texto string
}

fn crear_nota(c Context) HTTPResponse {
  val cuerpo = c:json[Nota]() or { return c:status(400):send_text("JSON inválido.") }
  if cuerpo:texto:trim() == "" {
    return c:status(422):send_text("El texto de la nota no puede estar vacío.")
  }
  return c:status(201):send_json(cuerpo)
}

fn rutas() Result[fn (HTTPRequest) -> HTTPResponse, IOError] {
  val mut r = Router::new()
  r:post("/api/notas", crear_nota)
  return r:freeze()
}

fn main() Result[void, IOError] {
  val app = Server::new(rutas)
  return app:listen(":8080")
}
```

Llamar a `app:listen(":8080")` (`listen` significa "escuchar") abre el servidor en `127.0.0.1:8080`, es decir, solo dentro de tu propia computadora por seguridad. Como las rutas se congelan antes de atender peticiones, nada modifica la tabla de rutas mientras el servicio está trabajando.

## Tareas en segundo plano con `spawn`

Cuando dos trabajos pueden avanzar al mismo tiempo, lanza una tarea en paralelo con `spawn` (del inglés "generar" o "lanzar"). Luego llama a `join()` ("esperar y unirse") para recoger su resultado.

<!-- check: ok -->
```pino
fn doble_lento(n int) int {
  return n * 2
}

fn main() {
  val primero = spawn fn { return doble_lento(21) }
  val segundo = spawn fn { return doble_lento(10) }
  println(primero:join() + segundo:join())  # 62
}
```

Como los valores de Pino son independientes, cada tarea trabaja sobre su propia copia segura de los datos. Dos tareas nunca se pisan en secreto la misma lista o estructura en memoria.

## Pasar mensajes con `channel`

Cuando una tarea necesita enviar varios resultados mientras sigue trabajando, crea un `Channel` ("canal") con capacidad fija mediante `channel[T](capacidad)`. Un lado envía datos con `send` ("enviar") y el otro los recibe con `recv` ("recibir").

<!-- check: ok -->
```pino
fn main() {
  val buzon = channel[string](2)
  val trabajador = spawn fn {
    buzon:send("Agua hervida")
    buzon:send("Té listo")
    buzon:close()
    return true
  }
  for {
    val msg = buzon:recv() or { break }
    println(msg)
  }
  val _ = trabajador:join()
}
```

Cuando la tarea termina y cierra el canal con `close()` ("cerrar"), `recv()` devuelve `Option::None` y el bucle `for` sale ordenadamente. Comunicarse por canales hace mucho más fácil entender qué pasa entre tareas que compartir candados complejos.

## Si vienes de Python, Go o Rust

Si ya conoces otro lenguaje, un par de comparaciones rápidas te harán sentir en casa.

Desde Python, el cambio principal es que `b = a` te entrega una lista independiente en lugar de compartir la misma, y `Option` junto con `Result` reemplazan a `None` y a las excepciones. Además obtienes velocidad nativa compilada y revisiones antes de ejecutar.

Desde Go, `for` cubre todas las formas de bucle, `mut` sustituye a pasar punteros como `f(&x)` y los mapas y conjuntos conservan siempre el orden de inserción. No existe `nil`, y asignar una lista o mapa nunca filtra cambios hacia la variable anterior.

Desde Rust, `val` y `var` se parecen a `let` y `let mut`, `Option` y `Result` con `?` funcionan de forma muy cercana y `match` exige cubrir todos los casos de una `union`. En vez de anotar tiempos de vida para un verificador de préstamos, pasas valores con naturalidad y dejas que Pino cuide copias y memoria por detrás.

Volver a la [guía de Pino](README.md).
