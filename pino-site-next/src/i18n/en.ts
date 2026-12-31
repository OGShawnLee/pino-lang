import type { Dictionary } from "./types";

export const en: Dictionary = {
  meta: {
    siteTitle: "Pino: small, fast, and human",
    description: "Pino is a clean, statically typed programming language with batteries included. Inspired by Go and V, it compiles to fast native executables even on a modest laptop.",
    ogAlt: "Pino: a small, fast, and human programming language"
  },
  nav: {
    home: "Pino, home",
    main: "Main",
    learn: "Learn",
    stdlib: "Library",
    install: "Install",
    performance: "Performance",
    play: "Games",
    status: "Status",
    about: "About",
    language: "Language",
    menu: "Menu",
    closeMenu: "Close menu",
    subtitles: {
      learn: "Ten-chapter guide from zero",
      stdlib: "35 built-in standard modules",
      install: "Up and running in one command",
      performance: "Benchmarks vs Rust, Go, and Python",
      play: "Three single-file terminal adventures",
      status: "Capabilities and road to v0.6.0",
      about: "Story, name, and values"
    },
    light: "Light mode",
    dark: "Dark mode",
    theme: "Toggle dark mode",
    lightMode: "Switch to light mode",
    darkMode: "Switch to dark mode"
  },
  footer: {
    label: "Footer",
    guide: "Guide",
    specification: "Specification",
    license: "MIT License"
  },
  common: {
    skip: "Skip to content",
    version: "v0.6.0 preview",
    outputLabel: "Output",
    copyLabel: "Copy",
    copiedLabel: "Copied",
    selectLabel: "Select to copy"
  },
  guide: {
    label: "Language guide",
    title: "Learn Pino",
    note: ["New to the CLI? ", "Install Pino", " before chapter one, or browse the ", "standard library", " once you finish the basics."],
    chapter: (number, total) => `Guide · Chapter ${number} of ${total}`,
    contents: "On this page",
    previous: "Previous",
    next: "Next",
    all: "All chapters",
    alternate: "Read in Spanish",
    source: "Source on GitHub"
  },
  stdlib: {
    label: "Standard library · v0.6.0",
    title: "Batteries included",
    lead: "Thirty-five built-in modules for web services, databases, data science, files, and desktop apps. Import only what you need: unused modules add zero bytes to your executable.",
    imports: "Consistent imports, zero hidden cost",
    detail: "Every standard module lives under the STD:: namespace. Thirty-three modules are written in pure Pino with no external dependencies, while SQLite and Desktop opt in natively only when you import them.",
    search: "Search 35 modules (sqlite, http, csv, tensor...)",
    all: "All",
    status: (total) => `Showing {count} of ${total} modules`,
    clear: "Clear filter",
    native: "Opt-in native",
    source: "Source"
  },
  home: {
    hero: {
      title: "Small, fast, and human",
      poem: "a language that feels good to write.",
      subtitle: "Pino is a clean, statically typed language with batteries included. Inspired by the simplicity of Go and V, it lets you write tools, web APIs, games, and data scripts that compile to fast native executables even on a modest laptop.",
      install: "Install Pino",
      guide: "Read the guide"
    },
    showcase: {
      kicker: "The language",
      title: "Designed for clarity, built without bureaucracy",
      intro: "Every construct in Pino earns its place. In a world where AI writes more code every day, clarity for human readers matters more than ever: Pino gives you honest building blocks that stay easy to audit months later.",
      examples: {
        delivery: {
          tag: "01 / Unions and match",
          title: "Data without object-oriented boilerplate",
          p1: "In many languages, modeling a few distinct states forces you to write base classes, subclasses, and boilerplate constructors. Pino uses unions instead: one compact declaration describes every valid shape your data can take.",
          p2: "Pair a union with match and the compiler checks that you handled every branch. Combined with direct string interpolation, your code reads almost like plain speech."
        },
        timer: {
          tag: "02 / Errors as values",
          title: "No null, no exception hierarchies",
          p1: "Exceptions hide control flow and carry heavy runtime overhead when something goes wrong. Pino models missing values and failures as ordinary unions: Option and Result.",
          p2: "Errors become plain values you can inspect right where you read the code, without unwinding stacks or guessing which function might throw. Pass failures up cleanly with ?, or recover on the spot with an or block."
        },
        playlist: {
          tag: "03 / Value semantics",
          title: "Safe copies and changes you can actually see",
          p1: "When you copy a list or struct in Pino, the two values stay independent. Editing a new playlist never mutates the original behind your back, and you never have to wrestle with pointers or lifetime annotations to get that safety.",
          p2: "Whenever a function is allowed to change an argument, both the function and its caller mark it with mut. You can tell what changes just by reading the call."
        },
        lambdas: {
          tag: "04 / Compact functions and inference",
          title: "Less typing, clearer reading",
          p1: "Pino infers types aggressively so boilerplate stays out of your way. Write a full block with explicit types when you want clarity, a short arrow lambda with inferred parameters, or a single expression using implicit it.",
          p2: "Today AI writes a growing share of our code, which makes readability more important than ever. Pino keeps transformations short, direct, and easy for a human reviewer to follow at a glance."
        },
        rest_api: {
          tag: "05 / Real services",
          title: "Typed JSON and HTTP out of the box",
          p1: "Real services should not drown in configuration files, adapters, and endless dependency trees. Here a single 25-line file defines a JSON model, validates incoming requests, registers a route, and starts an HTTP server using the standard library.",
          p2: "The compiler verifies every type before the server starts, then builds a standalone native binary with zero external runtime."
        }
      }
    },
    practice: {
      kicker: "Proven in practice",
      title: "Less code, faster iteration",
      paragraphs: [
        "Pino takes its love of simplicity from Go and V and pushes back against unnecessary ceremony. We did not just hope that would help: we rewrote Pino's own compiler in Pino.",
        "Compared to the earlier C# compiler, the Pino implementation needed roughly 3 to 4 times fewer lines of code. More importantly, it transformed how fast the project could move. Slow builds and test runs in C# meant each feature took around 40 minutes to ship, and still 25 to 30 minutes even after heavy workflow optimization.",
        "With Pino's own lightweight native compiler, those same cycles dropped to 7 to 13 minutes. That speed unlocked the rapid growth of v0.6.0 and its standard library."
      ],
      highlights: [
        {
          title: "3 to 4x less code",
          detail: "Self-hosted compiler compared to the earlier C# version"
        },
        {
          title: "7 to 13 min",
          detail: "Typical feature cycle, down from 25 to 40 minutes"
        },
        {
          title: "Go and V spirit",
          detail: "Simple syntax, clear rules, zero corporate clutter"
        }
      ],
      link: "Read the story behind Pino"
    },
    library: {
      kicker: "Batteries included",
      title: "Everything within reach, zero weight when unused",
      intro: "You should not spend an afternoon hunting for packages just to parse a CSV, start a web server, or query SQLite. Pino ships with 35 standard library modules for everyday work, and anything your program does not import adds zero bytes to your executable.",
      pillars: {
        web: {
          title: "Web and APIs",
          detail: "HTTP routing, middleware, WebSockets, server-sent events, and compile-time typed JSON."
        },
        databases: {
          title: "Databases",
          detail: "Embedded SQLite, Postgres, MySQL, Redis, and object storage ready to import."
        },
        science: {
          title: "Data and science",
          detail: "Math, statistics, DataFrames, tensors, and SVG charts built into the standard library."
        },
        files: {
          title: "Files and formats",
          detail: "CSV, TOML, YAML, GZIP, URLs, templates, and command-line parsing out of the box."
        },
        concurrency: {
          title: "Concurrency",
          detail: "Isolated background tasks and typed channels without shared-memory surprises."
        },
        terminal: {
          title: "Desktop and terminal",
          detail: "Interactive terminal interfaces and lightweight native desktop apps with embedded assets."
        }
      },
      link: "Explore all 35 modules"
    },
    efficiency: {
      kicker: "Efficiency",
      title: "Kind to your hardware",
      paragraphs: [
        "Pino compiles to standalone native executables with no garbage collector pauses and no heavy runtime to install. Programs start fast, stay within a few megabytes of memory, and run right alongside Rust and Go on everyday workloads.",
        "You get fast builds and compact binaries even on a modest laptop, without fighting pointers, lifetimes, or a multi-gigabyte IDE."
      ],
      highlights: [
        {
          title: "Native speed",
          detail: "1.77x faster than Rust on average (8 of 10 workloads won)"
        },
        {
          title: "280 to 409 KB",
          detail: "Typical standalone executable size"
        },
        {
          title: "4 to 6 MB",
          detail: "Typical memory use per process"
        }
      ],
      link: "Explore the benchmarks",
      chart: {
        title: "Speed preview: Pino vs Rust and Go",
        caption: "Unreleased v0.6.0 · Dec 30, 2026. Shorter bars are faster. Selected tasks where Pino beats Rust and Go.",
        link: "View all ten workloads, including where Rust leads, on the Performance page.",
        workloads: {
          regex: "Regex matching",
          "binary-trees": "Binary trees",
          "string-build": "String building",
          mandelbrot: "Mandelbrot"
        }
      }
    },
    closing: {
      kicker: "Made for people",
      title: "One tool, ready when you are",
      intro: "A single download gives you the compiler, formatter, test runner, and editor integration for VS Code and Zed, plus optional MCP support if you work with coding assistants. Whether this is your first language or your fifth, the ten-chapter guide walks you through every idea at a calm pace.",
      guide: "Start the guide",
      install: "Install Pino",
      play: "Play terminal games"
    }
  }
};
