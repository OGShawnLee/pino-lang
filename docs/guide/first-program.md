# Your first program

Write a single line of Pino, run it from your terminal, and watch it speak back to you. You do not need any background in programming to follow this page.

## Make sure Pino is ready

Pino comes as one small command called `pino`. Open a terminal (PowerShell on Windows, or Terminal on macOS and Linux) and check that it responds.

```bash
pino version
```

If you see a line starting with `pino`, you are ready to begin. If your terminal says the command was not found, follow the install steps in the project README and open a new terminal window.

## Say hello

Create a new empty folder for practicing, such as `pino-practice`. Inside it, create a plain text file named `hello.pino` with this single line.

<!-- check: ok -->
```pino
println("Hello, Pino!")
```

`println` stands for "print line." It tells the computer to show the text inside the quotation marks on the screen, then move down to a new line.

Now go to that folder in your terminal and ask Pino to run your file.

```bash
pino run hello.pino
```

You should see `Hello, Pino!` appear right below your command. That is your first working program.

## Change the message

Programming starts to feel real the moment you change a line and watch something new happen. You can put several `println` lines one after another, and Pino runs them from top to bottom.

<!-- check: ok -->
```pino
println("Good morning!")
println("Coffee is brewing.")
println("Ready to learn.")
```

Save the file and run `pino run hello.pino` again. Every line prints in the exact order you wrote it.

Sometimes you want to leave a short note for yourself inside a file. Anything after `#` on a line is a comment. Pino ignores comments completely, so you can use them to explain your thinking or remind yourself what output to expect.

<!-- check: ok -->
```pino
# My morning note
println("Tea instead today.")  # Tea instead today.
```

## Build a standalone program

When you use `pino run`, Pino compiles and runs your file right away. When you want to hand someone a real executable file they can run directly, use `pino build`.

```bash
pino build hello.pino
```

This writes a compiled executable in your folder (`hello.exe` on Windows, or `hello` on macOS and Linux). You can run it straight from the terminal without going through `pino`.

## Putting code inside `main`

Short practice files work fine with loose lines from top to bottom. As soon as a program grows past a handful of lines, Pino asks you to place the starting step inside a block named `main`.

<!-- check: ok -->
```pino
fn main() {
  println("Welcome to my notebook.")
  println("Everything starts in main.")
}
```

You run this version the exact same way with `pino run hello.pino`. Pino finds `main` and begins there automatically. Do not worry about what `fn` means yet; we will take a calm look at functions a few chapters from now.

Next: [Values and types](values-and-types.md).
