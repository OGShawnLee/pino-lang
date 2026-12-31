import type { ActiveLocale } from "../i18n/locales";

type Translation = Record<ActiveLocale, string>;
interface Category {
  id: "web" | "databases" | "science" | "files" | "ops" | "terminal";
  title: Translation;
  filter?: Partial<Translation>;
  intro: Translation;
  modules: (Translation & { name: string; native?: boolean })[];
}

export const categories: Category[] = [
  {
    id: "web",
    title: { en: "Web and APIs", es: "Web y APIs" },
    intro: {
      en: "Build HTTP servers, real-time streams, templates, and AI clients without installing an external web framework.",
      es: "Construye servidores HTTP, flujos en tiempo real, plantillas y clientes de IA sin instalar frameworks externos."
    },
    modules: [
      {
        name: "REST",
        en: "HTTP router and server with middleware for CORS, compression, guards, and request observability.",
        es: "Enrutador y servidor HTTP con middleware de CORS, compresión, validaciones y observabilidad."
      },
      {
        name: "WS",
        en: "WebSocket handshakes, framing, and live two-way connections written in pure Pino.",
        es: "Protocolo WebSocket completo para conexiones bidireccionales en tiempo real escrito en Pino puro."
      },
      {
        name: "SSE",
        en: "Server-Sent Events encoding and streaming for pushing live updates over HTTP.",
        es: "Codificación y envío de Server-Sent Events para transmitir actualizaciones en vivo por HTTP."
      },
      {
        name: "URL",
        en: "Safe URL parsing, normalization, and query parameter handling.",
        es: "Análisis seguro de URLs, normalización y manejo de parámetros de consulta."
      },
      {
        name: "Webhook",
        en: "Outgoing delivery helpers and incoming signature verification for webhooks.",
        es: "Utilidades para enviar webhooks y verificar firmas de eventos entrantes."
      },
      {
        name: "Template",
        en: "Lightweight text and HTML template parsing and rendering.",
        es: "Análisis y renderizado ligero de plantillas de texto y HTML."
      },
      {
        name: "AI",
        en: "Typed clients, streaming responses, and tool calling for Anthropic and OpenAI APIs.",
        es: "Clientes tipados, respuestas en streaming y uso de herramientas para las APIs de Anthropic y OpenAI."
      }
    ]
  },
  {
    id: "databases",
    title: { en: "Databases and storage", es: "Bases de datos y almacenamiento" },
    filter: { en: "Databases" },
    intro: {
      en: "Talk directly to embedded or networked databases with pooling, transactions, and TLS built in.",
      es: "Conéctate directo a bases de datos embebidas o en red con pools de conexiones, transacciones y TLS incluidos."
    },
    modules: [
      {
        name: "SQLite",
        native: true,
        en: "Embedded SQLite database with WAL mode, prepared statements, transactions, and zero overhead when unused.",
        es: "Base de datos SQLite embebida con modo WAL, consultas preparadas, transacciones y cero peso si no se importa."
      },
      {
        name: "Postgres",
        en: "Pure-Pino PostgreSQL wire client with connection pooling, transactions, SCRAM auth, and TLS.",
        es: "Cliente de PostgreSQL en Pino puro con pool de conexiones, transacciones, autenticación SCRAM y TLS."
      },
      {
        name: "MySQL",
        en: "Pure-Pino MySQL client with connection pooling, transactions, and StartTLS support.",
        es: "Cliente de MySQL en Pino puro con pool de conexiones, transacciones y soporte StartTLS."
      },
      {
        name: "Redis",
        en: "Redis client with RESP protocol support, connection pooling, and TLS.",
        es: "Cliente de Redis con protocolo RESP, pool de conexiones y soporte TLS."
      },
      {
        name: "S3",
        en: "Object storage client with SigV4 request signing for S3-compatible buckets.",
        es: "Cliente de almacenamiento de objetos con firma SigV4 para servicios compatibles con S3."
      }
    ]
  },
  {
    id: "science",
    title: { en: "Data and science", es: "Datos y ciencia" },
    intro: {
      en: "Analyze tables, compute statistics, train small models, and export crisp SVG charts in native speed.",
      es: "Analiza tablas, calcula estadística, entrena modelos pequeños y genera gráficas SVG limpias a velocidad nativa."
    },
    modules: [
      {
        name: "Math",
        en: "Vectors, matrices, linear algebra, and numerical computation helpers.",
        es: "Vectores, matrices, álgebra lineal y utilidades de cálculo numérico."
      },
      {
        name: "Stats",
        en: "Descriptive statistics, correlation, regression models, and hypothesis tests.",
        es: "Estadística descriptiva, correlación, modelos de regresión y pruebas de hipótesis."
      },
      {
        name: "DataFrame",
        en: "Tabular data loading, filtering, grouping, and column transformations.",
        es: "Carga de datos tabulares, filtrado, agrupación y transformaciones por columnas."
      },
      {
        name: "Tensor",
        en: "Multi-dimensional numeric arrays and neural network building blocks.",
        es: "Arreglos numéricos multidimensionales y bloques base para redes neuronales."
      },
      {
        name: "Plot",
        en: "Clean SVG charts and statistical plots without external graphics libraries.",
        es: "Gráficas SVG y visualizaciones estadísticas limpias sin librerías gráficas externas."
      }
    ]
  },
  {
    id: "files",
    title: { en: "Files, text, and formats", es: "Archivos, texto y formatos" },
    filter: { en: "Files and formats" },
    intro: {
      en: "Read configuration files, compress data, diff text, search documents, and validate inputs with zero extra packages.",
      es: "Lee archivos de configuración, comprime datos, compara textos, busca documentos y valida entradas sin instalar paquetes."
    },
    modules: [
      {
        name: "CSV",
        en: "Fast reading and writing of comma-separated tabular files.",
        es: "Lectura y escritura rápida de archivos tabulares separados por comas."
      },
      {
        name: "TOML",
        en: "Parsing and formatting TOML configuration files.",
        es: "Lectura y formateo de archivos de configuración en formato TOML."
      },
      {
        name: "YAML",
        en: "Parsing and stringifying structured YAML documents.",
        es: "Análisis y serialización de documentos estructurados en YAML."
      },
      {
        name: "GZIP",
        en: "Pure-Pino GZIP and DEFLATE compression, decompression, and checksums.",
        es: "Compresión y descompresión GZIP y DEFLATE con sumas de verificación en Pino puro."
      },
      {
        name: "Search",
        en: "Full-text BM25, vector similarity, and hybrid search indexing.",
        es: "Búsqueda de texto completo BM25, similitud vectorial e indexación híbrida."
      },
      {
        name: "Diff",
        en: "Line-by-line Myers diffing and unified patch output.",
        es: "Comparación línea por línea con algoritmo de Myers y salida en formato unificado."
      },
      {
        name: "Validate",
        en: "Composable validation rules for forms, configs, and API payloads.",
        es: "Reglas de validación componibles para formularios, configuraciones y datos de APIs."
      }
    ]
  },
  {
    id: "ops",
    title: { en: "Security and operations", es: "Seguridad y operación" },
    intro: {
      en: "Everything a reliable backend or CLI needs in production: cryptography, tokens, queues, logging, and time.",
      es: "Todo lo que un servicio o herramienta confiable necesita en producción: criptografía, tokens, colas, registros y fechas."
    },
    modules: [
      {
        name: "Crypto",
        en: "SHA-512 hashing, HKDF and PBKDF2 key derivation, and ChaCha20-Poly1305 authenticated encryption.",
        es: "Hashing SHA-512, derivación de llaves HKDF y PBKDF2, y cifrado autenticado ChaCha20-Poly1305."
      },
      {
        name: "JWT",
        en: "JSON Web Token creation, signing, and verification.",
        es: "Creación, firma y verificación de tokens JWT."
      },
      {
        name: "Cache",
        en: "In-memory caching, rate limiting, and idempotency keys for resilient services.",
        es: "Caché en memoria, limitación de tasa y llaves de idempotencia para servicios confiables."
      },
      {
        name: "Jobs",
        en: "Background job queues and cron scheduling for recurring tasks.",
        es: "Colas de trabajos en segundo plano y programación estilo cron para tareas periódicas."
      },
      {
        name: "Log",
        en: "Structured application logging with clear levels and readable output.",
        es: "Registro estructurado de eventos con niveles claros y salida legible."
      },
      {
        name: "Metrics",
        en: "Counters, gauges, registries, and metrics export for monitoring services.",
        es: "Contadores, medidores, registros y exportación de métricas para monitoreo."
      },
      {
        name: "Env",
        en: "Clean reading and parsing of environment variables and config defaults.",
        es: "Lectura y análisis limpio de variables de entorno y valores por defecto."
      },
      {
        name: "Time",
        en: "Calendar dates, durations, and RFC 3339 timestamp formatting and parsing.",
        es: "Fechas de calendario, duraciones y manejo de marcas de tiempo RFC 3339."
      }
    ]
  },
  {
    id: "terminal",
    title: { en: "Desktop and terminal", es: "Escritorio y terminal" },
    intro: {
      en: "Build polished command-line tools, rich terminal screens, or lightweight native desktop windows.",
      es: "Crea herramientas de terminal pulidas, pantallas interactivas en consola o ventanas nativas ligeras de escritorio."
    },
    modules: [
      {
        name: "CLI",
        en: "Declarative command-line flags, options, subcommands, and help text.",
        es: "Análisis declarativo de banderas, opciones, subcomandos y ayuda en terminal."
      },
      {
        name: "TUI",
        en: "Terminal layouts, ANSI styles, interactive widgets, and Markdown rendering.",
        es: "Maquetación en terminal, estilos ANSI, widgets interactivos y renderizado de Markdown."
      },
      {
        name: "Desktop",
        native: true,
        en: "Lightweight native desktop apps with embedded web assets and typed IPC (live on Windows WebView2, zero bytes when unused).",
        es: "Aplicaciones nativas ligeras de escritorio con recursos web embebidos e IPC tipado (disponible en Windows WebView2, cero bytes si no se importa)."
      }
    ]
  }
];
