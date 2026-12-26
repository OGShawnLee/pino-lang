using Pino.Cli;
using Pino.Vm;

namespace Pino.Compiler.Tests.Cli;

public sealed class OsAndFsBuiltinsTests {
  [Fact]
  public void ArgumentsAndEnvironmentAreIndependentOfCliOptions() {
    string key = "PINO_TEST_" + Guid.NewGuid().ToString("N");
    const string Value = "an environment value longer than inline storage";
    Environment.SetEnvironmentVariable(key, Value);
    try {
      CheckBoth("""
          println(args()[0], args()[1], args()[2], args()[3], args()[4]:len)
          println(env(args()[5]), env(args()[5] + "_MISSING"))
          """,
          $"two words --help --color -- 0\nOption::Some(\"{Value}\") Option::None\n",
          ["two words", "--help", "--color", "--", "", key]);
    } finally {
      Environment.SetEnvironmentVariable(key, null);
    }
  }

  [Fact]
  public void FileOperationsReturnPathsAndSortedEntryNames() {
    CheckBoth("""
        val root = cwd() or { yield "" }
        println(is_dir(root), root:ends_with(args()[0]) and file_exists(root + "/main.pino"))
        println(make_dir("missing/sub"))
        println(make_dir("files"))
        println(make_dir("files"))
        println(list_dir("files"))
        val path = "files/" + args()[1]
        println(append_file(path, "one"))
        println(append_file(path, " two"))
        println(read_file(path))
        println(make_dir("files/abc"))
        println(append_file("files/Z", ""))
        println(list_dir("files"))
        println(is_dir("files/abc"), is_dir(path))
        println(remove_file(path))
        println(file_exists(path))
        println(remove_file(path))
        println(list_dir("missing"))
        println(append_file("missing/file", "text"))
        """, """
        true true
        Result::Failure(IOError::NotFound("missing/sub"))
        Result::Success("files")
        Result::Failure(IOError::AlreadyExists("files"))
        Result::Success([])
        Result::Success("files/long-file-name-for-heap-storage.txt")
        Result::Success("files/long-file-name-for-heap-storage.txt")
        Result::Success("one two")
        Result::Success("files/abc")
        Result::Success("files/Z")
        Result::Success(["Z", "abc", "long-file-name-for-heap-storage.txt"])
        true false
        Result::Success("files/long-file-name-for-heap-storage.txt")
        false
        Result::Failure(IOError::NotFound("files/long-file-name-for-heap-storage.txt"))
        Result::Failure(IOError::NotFound("missing"))
        Result::Failure(IOError::NotFound("missing/file"))
        """ + "\n", ["long-file-name-for-heap-storage.txt"], includeRoot: true);
  }

  [Fact]
  public void ExitFlushesOutputAndStopsInsideAFunction() {
    CheckBoth("""
        fn stop() int {
          exit(42)
        }
        println("before", args())
        println(stop())
        """, "before []\n", [], exitCode: 42);
  }

  [Theory]
  [InlineData("--vm")]
  [InlineData("--c")]
  public void TestRunnerKeepsItsOwnArgumentsPrivate(string engine) {
    DirectoryInfo root = Directory.CreateTempSubdirectory("pino-os-test-");
    try {
      File.WriteAllText(Path.Combine(root.FullName, "host_test.pino"), """
          test "host" {
            assert(args():len == 0)
            assert(is_dir("."))
            assert(file_exists("host_test.pino"))
          }
          """);
      var environment = new CliEnvironment(Environment.GetEnvironmentVariable, true, false, WorkingDirectory: root.FullName);
      var output = new StringWriter();
      var error = new StringWriter();
      int status = CliApp.Run(["test", engine], TextReader.Null, output, error, environment);
      Assert.True(status == 0, $"{engine} exited with {status}.\n{error}\n{output}");
    } finally {
      root.Delete(recursive: true);
    }
  }

  [Fact]
  public void PlaygroundDoesNotExposeHostStateOrTerminateTheHost() {
    PlaygroundResult result = PlaygroundRunner.Run("""
        println(args(), env("PATH"), is_dir("."))
        println(cwd())
        println(list_dir("."))
        println(make_dir("denied"))
        println(append_file("denied", "data"))
        println(remove_file("denied"))
        exit(42)
        """);
    string denied = $"Result::Failure(IOError::PermissionDenied(\"{PlaygroundRunner.FileAccessDeniedMessage}\"))\n";
    Assert.Equal(42, result.ExitCode);
    Assert.Equal(string.Empty, result.StdErr);
    Assert.Equal("[] Option::None false\n" + string.Concat(Enumerable.Repeat(denied, 5)), result.StdOut);
  }

  private static void CheckBoth(string program, string expected, string[] args, int exitCode = 0, bool includeRoot = false) {
    foreach (string engine in new[] { "--vm", "--c" }) {
      DirectoryInfo root = Directory.CreateTempSubdirectory("pino-os-");
      try {
        File.WriteAllText(Path.Combine(root.FullName, "main.pino"), program);
        var environment = new CliEnvironment(Environment.GetEnvironmentVariable, true, false, WorkingDirectory: root.FullName);
        var output = new StringWriter();
        var error = new StringWriter();
        string[] programArgs = includeRoot ? [root.FullName, .. args] : args;
        int status = CliApp.Run(["run", engine, "--check-memory", "main.pino", "--", .. programArgs],
            TextReader.Null, output, error, environment);
        Assert.True(status == exitCode, $"{engine} exited with {status}.\n{error}\n{output}");
        Assert.Equal(string.Empty, error.ToString());
        Assert.Equal(expected, output.ToString().ReplaceLineEndings("\n"));
      } finally {
        root.Delete(recursive: true);
      }
    }
  }
}
