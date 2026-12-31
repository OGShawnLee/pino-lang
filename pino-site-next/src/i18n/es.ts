import type { Dictionary } from "./types";

export const es: Dictionary = {
  meta: {
    siteTitle: "Pino: pequeño, rápido y humano",
    description: "Pino es un lenguaje de programación claro, tipado y con baterías incluidas. Inspirado en Go y V, compila a ejecutables nativos rápidos incluso en una laptop modesta.",
    ogAlt: "Pino: un lenguaje de programación pequeño, rápido y humano"
  },
  nav: {
    home: "Pino, inicio",
    main: "Principal",
    learn: "Guía",
    stdlib: "Librería",
    install: "Instalar",
    performance: "Rendimiento",
    play: "Juegos",
    status: "Estado",
    about: "Acerca",
    language: "Idioma",
    menu: "Menú",
    closeMenu: "Cerrar menú",
    subtitles: {
      learn: "Diez capítulos desde cero",
      stdlib: "35 módulos estándar integrados",
      install: "Listo en un solo comando",
      performance: "Pruebas frente a Rust, Go y Python",
      play: "Tres aventuras de terminal",
      status: "Capacidades y rumbo a v0.6.0",
      about: "Historia, nombre y valores"
    },
    light: "Modo claro",
    dark: "Modo oscuro",
    theme: "Alternar modo oscuro",
    lightMode: "Cambiar al modo claro",
    darkMode: "Cambiar al modo oscuro"
  },
  footer: {
    label: "Pie de página",
    guide: "Guía",
    specification: "Especificación",
    license: "Licencia MIT"
  },
  common: {
    skip: "Saltar al contenido",
    version: "Adelanto v0.6.0",
    outputLabel: "Salida",
    copyLabel: "Copiar",
    copiedLabel: "Copiado",
    selectLabel: "Selecciona para copiar"
  },
  guide: {
    label: "Guía del lenguaje",
    title: "Aprende Pino",
    note: ["¿Primera vez con la terminal? ", "Instala Pino", " antes del primer capítulo, o explora la ", "librería estándar", " cuando domines lo básico."],
    chapter: (number, total) => `Guía · Capítulo ${number} de ${total}`,
    contents: "En esta página",
    previous: "Anterior",
    next: "Siguiente",
    all: "Todos los capítulos",
    alternate: "Read in English",
    source: "Fuente en GitHub"
  },
  stdlib: {
    label: "Librería estándar · v0.6.0",
    title: "Baterías incluidas",
    lead: "Treinta y cinco módulos integrados para servicios web, bases de datos, ciencia de datos, archivos y aplicaciones de escritorio. Importa solo lo que necesites: todo módulo que no uses agrega cero bytes a tu ejecutable.",
    imports: "Importaciones limpias, cero peso oculto",
    detail: "Todos los módulos estándar viven bajo el espacio de nombres STD::. Treinta y tres están escritos en Pino puro sin dependencias externas, mientras que SQLite y Desktop se enlazan de forma nativa solo cuando los importas.",
    search: "Buscar entre 35 módulos (sqlite, http, csv, tensor...)",
    all: "Todos",
    status: (total) => `Mostrando {count} de ${total} módulos`,
    clear: "Limpiar filtro",
    native: "Nativo opcional",
    source: "Código"
  },
  home: {
    hero: {
      title: "Pequeño, rápido y humano",
      poem: "un lenguaje que se disfruta escribir.",
      subtitle: "Pino es un lenguaje claro, tipado y con baterías incluidas. Inspirado en la simplicidad de Go y V, te permite escribir herramientas, APIs web, juegos y scripts de datos que compilan a ejecutables nativos rápidos incluso en una laptop modesta.",
      install: "Instalar Pino",
      guide: "Leer la guía"
    },
    showcase: {
      kicker: "El lenguaje",
      title: "Pensado para la claridad, libre de burocracia",
      intro: "Cada pieza de Pino se gana su lugar. En una época donde la IA escribe cada vez más código, la claridad para las personas importa más que nunca: Pino te da bloques honestos que siguen siendo fáciles de leer y revisar meses después.",
      examples: {
        delivery: {
          tag: "01 / Uniones y match",
          title: "Datos limpios sin el boilerplate de OOP",
          p1: "En muchos lenguajes, modelar unos cuantos estados distintos te obliga a escribir clases base, subclases y constructores repetitivos. Pino usa uniones: una sola declaración compacta describe cada forma válida que puede tener tu dato.",
          p2: "Combina union con match y el compilador verifica que hayas atendido cada rama. Junto con la interpolación directa de texto, el código se lee casi como español o inglés cotidiano."
        },
        timer: {
          tag: "02 / Errores como valores",
          title: "Sin null ni jerarquías de excepciones",
          p1: "Las excepciones esconden el flujo del programa y cargan un costo enorme en tiempo de ejecución cuando algo falla. Pino modela los valores ausentes y los errores como uniones comunes: Option y Result.",
          p2: "Los errores se vuelven valores normales que ves con claridad justo donde lees el código, sin desenrollar la pila ni adivinar qué función puede lanzar una excepción. Propaga fallos con ? o recupérate ahí mismo con un bloque or."
        },
        playlist: {
          tag: "03 / Semántica de valores",
          title: "Copias seguras y cambios que se ven a simple vista",
          p1: "Cuando copias una lista o una estructura en Pino, ambos valores siguen siendo independientes. Editar una lista nueva nunca modifica la original a tus espaldas, y no necesitas pelearte con punteros ni lifetimes para lograr esa seguridad.",
          p2: "Siempre que una función puede modificar un argumento, tanto la definición como la llamada llevan mut. Sabes exactamente qué cambia con solo leer la llamada."
        },
        lambdas: {
          tag: "04 / Funciones compactas e inferencia",
          title: "Menos escritura, lectura más clara",
          p1: "Pino infiere tipos donde puede para quitar el boilerplate del camino. Escribe un bloque completo con tipos explícitos cuando busques claridad, una lambda corta con parámetros inferidos o una expresión directa usando it.",
          p2: "Hoy la IA escribe gran parte del código, y por eso la legibilidad importa más que nunca. Pino mantiene cada transformación breve, directa y fácil de seguir para cualquier persona que revise el código."
        },
        rest_api: {
          tag: "05 / Servicios reales",
          title: "JSON tipado y HTTP listos de fábrica",
          p1: "Los servicios reales no deberían ahogarse en archivos de configuración, adaptadores y montañas de dependencias. En estas 25 líneas defines un modelo JSON, validas peticiones entrantes, registras una ruta y levantas un servidor HTTP con la librería estándar.",
          p2: "El compilador verifica cada tipo antes de arrancar y genera un ejecutable nativo independiente, sin entornos externos."
        }
      }
    },
    practice: {
      kicker: "Probado en la práctica",
      title: "Menos código, iteración más rápida",
      paragraphs: [
        "Pino hereda su amor por la simplicidad de Go y V y rechaza la burocracia innecesaria. No nos quedamos en la teoría: reescribimos el propio compilador de Pino en Pino.",
        "Frente a la implementación anterior en C#, la versión en Pino necesitó entre 3 y 4 veces menos líneas de código. Y lo mejor fue el cambio en el ritmo diario: con compilaciones y pruebas lentas en C#, cada avance tardaba alrededor de 40 minutos, y seguía tomando entre 25 y 30 minutos incluso tras optimizar a fondo el flujo.",
        "Con el compilador nativo y ligero de Pino, esos mismos ciclos bajaron a entre 7 y 13 minutos. Esa agilidad desbloqueó el crecimiento acelerado de v0.6.0 y de toda su librería estándar."
      ],
      highlights: [
        {
          title: "3 a 4 veces menos código",
          detail: "El compilador propio frente a la versión anterior en C#"
        },
        {
          title: "7 a 13 min",
          detail: "Ciclo típico de desarrollo, frente a 25 a 40 minutos antes"
        },
        {
          title: "Espíritu de Go y V",
          detail: "Sintaxis simple, reglas claras y cero burocracia"
        }
      ],
      link: "Conoce la historia de Pino"
    },
    library: {
      kicker: "Baterías incluidas",
      title: "Todo a la mano, cero peso si no lo usas",
      intro: "No deberías pasar una tarde buscando librerías solo para leer un CSV, levantar un servidor web o consultar SQLite. Pino incluye 35 módulos de librería estándar listos para el trabajo diario, y cualquier módulo que no importes agrega cero bytes a tu ejecutable.",
      pillars: {
        web: {
          title: "Web y APIs",
          detail: "Rutas HTTP, middleware, WebSockets, eventos en tiempo real y JSON tipado en compilación."
        },
        databases: {
          title: "Bases de datos",
          detail: "SQLite integrado, Postgres, MySQL, Redis y almacenamiento de objetos listos para importar."
        },
        science: {
          title: "Datos y ciencia",
          detail: "Matemáticas, estadística, DataFrames, tensores y gráficas SVG integrados."
        },
        files: {
          title: "Archivos y formatos",
          detail: "CSV, TOML, YAML, GZIP, URLs, plantillas y argumentos de terminal incluidos."
        },
        concurrency: {
          title: "Concurrencia",
          detail: "Tareas aisladas en segundo plano y canales tipados sin sorpresas de memoria compartida."
        },
        terminal: {
          title: "Escritorio y terminal",
          detail: "Interfaces interactivas en terminal y aplicaciones nativas ligeras con recursos embebidos."
        }
      },
      link: "Explorar los 35 módulos"
    },
    efficiency: {
      kicker: "Eficiencia",
      title: "Amable con tu computadora",
      paragraphs: [
        "Pino compila a ejecutables nativos independientes, sin pausas de recolector de basura ni entornos pesados que instalar. Los programas arrancan rápido, usan pocos megabytes de memoria y compiten a la par de Rust y Go en tareas cotidianas.",
        "Obtienes compilaciones rápidas y archivos pequeños incluso en una laptop modesta, sin pelearte con punteros, lifetimes ni IDEs de varios gigabytes."
      ],
      highlights: [
        {
          title: "Velocidad nativa",
          detail: "1.77x más rápido que Rust en promedio (gana 8 de 10 pruebas)"
        },
        {
          title: "280 a 409 KB",
          detail: "Tamaño habitual de un ejecutable independiente"
        },
        {
          title: "4 a 6 MB",
          detail: "Memoria habitual por proceso"
        }
      ],
      link: "Ver las pruebas de rendimiento",
      chart: {
        title: "Vista rápida: Pino frente a Rust y Go",
        caption: "Adelanto v0.6.0 · 30 dic 2026. Las barras más cortas son más rápidas. Tareas seleccionadas donde Pino supera a Rust y Go.",
        link: "Consulta las diez pruebas, incluidas aquellas donde Rust gana, en la página de Rendimiento.",
        workloads: {
          regex: "Expresiones regulares",
          "binary-trees": "Árboles binarios",
          "string-build": "Construcción de texto",
          mandelbrot: "Mandelbrot"
        }
      }
    },
    closing: {
      kicker: "Hecho para personas",
      title: "Una sola herramienta, lista cuando tú lo estés",
      intro: "Una sola descarga incluye el compilador, el formateador, las pruebas integradas y soporte para VS Code y Zed, además de soporte opcional por MCP si trabajas con asistentes de código. Sea tu primer lenguaje o el quinto, la guía de diez capítulos te acompaña con calma paso a paso.",
      guide: "Empezar la guía",
      install: "Instalar Pino",
      play: "Probar juegos de terminal"
    }
  }
};
