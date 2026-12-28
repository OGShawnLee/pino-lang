# CLI

Declare commands and flags, then pass the argument list without the executable name to `app:parse` or `parse(app, argv)`.

```pino
from STD::CLI import CLIApp, CLICommand, CLIFlag

fn main {
  val build = CLICommand {
    name: "build", help: "Build a package",
    flags: [
      CLIFlag { name: "out", short: "o", required: true },
      CLIFlag { name: "jobs", short: "j", kind: "int", default_value: "4" },
      CLIFlag { name: "tag", kind: "list" }
    ]
  }
  val app = CLIApp {
    name: "pkg", version: "1.0", commands: [build],
    flags: [CLIFlag { name: "verbose", short: "v", kind: "bool" }]
  }
  val m = app:parse(args()) or { eprintln(err) exit(2) }
  if m:output != "" { println(m:output) return }
  if m:subcommand() == "build" {
    println(m:get_string("out"), m:get_int("jobs"), m:get_bool("verbose"))
    println(m:get_list("tag"):join(","), m:positionals():join(" "))
  }
}
```

Try `pkg -v build --out=dist -j 2 --tag api --tag release -- -file`. Global flags work before and after the command. The first positional selects a command when commands are declared. Use `--` to pass all remaining arguments literally.

Flag kinds are `string` (default), `int`, `bool` and `list`. Boolean flags accept `--verbose`, `--no-verbose` or `--verbose=false`. Use `--name=-text` for a value resembling a flag. Required flags must appear explicitly. Defaults apply only to absent flags. Scalar getters use the last value and return an empty string, zero or false when absent. List lookup preserves every occurrence in order.

Help (`-h`, `--help`) and version (`-V`, `--version`) return formatted text in `output` and bypass required flags. The caller controls printing and process exit.
