using System.ComponentModel;
using System.Diagnostics;
using System.Text;

using Pino.Vm;

namespace Pino.Cli;

public static partial class CliApp {
  private sealed class DesktopProcess(string? workingDirectory) : IVmProcess {
    public VmFileError? Run(string command, string[] arguments, out VmProcessResult result) {
      result = default;
      if (command.Contains('\0') || arguments.Any(a => a.Contains('\0'))) {
        return new(VmFileErrorKind.Other, "Process arguments cannot contain NUL.");
      }
      if (command.Length == 0) {
        return new(VmFileErrorKind.NotFound, command);
      }

      if (OperatingSystem.IsWindows() && command.Contains('"')) {
        return new(VmFileErrorKind.Other, "Invalid argument");
      }
      var start = new ProcessStartInfo {
        FileName = command,
        WorkingDirectory = workingDirectory ?? Environment.CurrentDirectory,
        UseShellExecute = false,
        RedirectStandardInput = true,
        RedirectStandardOutput = true,
        RedirectStandardError = true,
        StandardOutputEncoding = Encoding.UTF8,
        StandardErrorEncoding = Encoding.UTF8,
        CreateNoWindow = true,
      };
      foreach (string arg in arguments) {
        start.ArgumentList.Add(arg);
      }

      try {
        using Process child = Process.Start(start)!;
        child.StandardInput.Close();
        Task<string> stdout = child.StandardOutput.ReadToEndAsync();
        Task<string> stderr = child.StandardError.ReadToEndAsync();
        child.WaitForExit();
        result = new(child.ExitCode, stdout.GetAwaiter().GetResult(), stderr.GetAwaiter().GetResult());
        return null;
      } catch (Win32Exception ex) {
        return ex.NativeErrorCode switch {
          2 or 3 => new(VmFileErrorKind.NotFound, command),
          5 when OperatingSystem.IsWindows() => new(VmFileErrorKind.PermissionDenied, command),
          1 or 13 when !OperatingSystem.IsWindows() => new(VmFileErrorKind.PermissionDenied, command),
          _ => new(VmFileErrorKind.Other, ex.Message),
        };
      } catch (Exception ex) when (ex is IOException or InvalidOperationException or ArgumentException) {
        return new(VmFileErrorKind.Other, ex.Message);
      }
    }
  }
}
