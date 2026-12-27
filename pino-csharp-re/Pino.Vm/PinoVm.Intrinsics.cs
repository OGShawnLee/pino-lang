using System.Globalization;
using System.Numerics;
using System.Text;

using Pino.Compiler.IR;
using Pino.Vm.Regex;

namespace Pino.Vm;

/// <summary>The <c>call.rt</c> runtime operations: I/O, parsing, strings, regex, files, time and random numbers.</summary>
public sealed partial class PinoVm {
  // Keep the host's default generator until the program explicitly seeds this VM.
  private SeededRandom? _seededRandom;

  // SplitMix64 initialization and xoshiro256** must match runtime-re/pino_io.c (D-194).
  private sealed class SeededRandom {
    private ulong _a;
    private ulong _b;
    private ulong _c;
    private ulong _d;

    public SeededRandom(long seed) {
      ulong state = unchecked((ulong) seed);
      _a = SplitMix64(ref state);
      _b = SplitMix64(ref state);
      _c = SplitMix64(ref state);
      _d = SplitMix64(ref state);
    }

    private static ulong SplitMix64(ref ulong state) {
      unchecked {
        ulong z = state += 0x9E3779B97F4A7C15UL;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9UL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBUL;
        return z ^ (z >> 31);
      }
    }

    private ulong Next() {
      ulong result = unchecked(BitOperations.RotateLeft(_b * 5, 7) * 9);
      ulong t = _b << 17;
      _c ^= _a;
      _d ^= _b;
      _b ^= _c;
      _a ^= _d;
      _c ^= t;
      _d = BitOperations.RotateLeft(_d, 45);
      return result;
    }

    public double NextDouble() => (Next() >> 11) * (1.0 / 9007199254740992.0);

    public long NextInt64(long limit) {
      ulong bound = (ulong) limit;
      ulong threshold = unchecked(0UL - bound) % bound;
      ulong sample;
      do {
        sample = Next();
      } while (sample < threshold);

      return (long) (sample % bound);
    }
  }

  private PinoValue ExecRuntime(CompiledFunc func, PinoValue[] regs, CallRuntime call) {
    PinoValue Arg(int index) => Val(func, regs, call.Arguments[index]);
    PinoVmString StrArg(int index) => UseObject((PinoVmString) Arg(index).Obj!, "string access");
    IrTypeId destType = call.Dest is { } dest ? DestType(func, dest) : IrTypeId.Invalid;

    switch (call.Op) {
      case IrRuntimeOp.Eprintln:
      case IrRuntimeOp.PrintlnN: {
          var sb = new StringBuilder();
          for (int i = 0; i < call.Arguments.Length; i++) {
            if (i > 0) {
              sb.Append(' ');
            }

            sb.Append(StrArg(i).ToString());
          }

          sb.Append('\n');
          if (call.Op == IrRuntimeOp.Eprintln) {
            _host.Out.Flush();
            _host.Err.Write(sb.ToString());
            _host.Err.Flush();
          } else {
            _host.Out.Write(sb.ToString());
          }
          return default;
        }

      case IrRuntimeOp.TempDir:
        return NewStringValue(_host.Fs.TempDirectory);

      case var op when op.IsHttp():
        return ExecHttp(func, regs, call, destType);

      case var op when op.IsTcp():
        return ExecTcp(func, regs, call, destType);

      case IrRuntimeOp.ExecProcess: {
          string command = StrArg(0).ToString();
          var vec = VecFrom(func, regs, call.Arguments[1]);
          var arguments = new string[vec.Count];
          for (int i = 0; i < arguments.Length; i++) {
            arguments[i] = UseObject((PinoVmString) vec.Items[i].Obj!, "process argument").ToString();
          }
          if (_host.Process.Run(command, arguments, out var result) is { } error) {
            return MakeIoError(destType, error, command);
          }
          PinoValue[] fields = [PinoValue.FromInt(result.ExitCode), NewStringValue(result.Stdout), NewStringValue(result.Stderr)];
          return MakeUnion(destType, "Success", PinoValue.FromObject(fields));
        }

      case IrRuntimeOp.Exit:
        _host.Out.Flush();
        _host.Err.Flush();
        throw new PinoVmExit((int) Arg(0).Raw);

      case IrRuntimeOp.Readline: {
          _host.Out.Write(StrArg(0).ToString());
          _host.Out.Flush();
          string? line = _host.In.ReadLine();
          return line is null
              ? MakeUnion(destType, "Failure", NewStringValue("There is no more input to read."))
              : MakeUnion(destType, "Success", NewStringValue(line));
        }

      case IrRuntimeOp.ParseInt: {
          string text = StrArg(0).ToString();
          return long.TryParse(text, NumberStyles.Integer, CultureInfo.InvariantCulture, out long parsed)
              ? MakeUnion(destType, "Success", PinoValue.FromInt(parsed))
              : MakeUnion(destType, "Failure", NewStringValue($"Cannot convert '{text}' to an int."));
        }

      case IrRuntimeOp.ParseFloat: {
          string text = StrArg(0).ToString();
          return double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out double parsed)
              ? MakeUnion(destType, "Success", PinoValue.FromFloat(parsed))
              : MakeUnion(destType, "Failure", NewStringValue($"Cannot convert '{text}' to a float."));
        }

      case IrRuntimeOp.StrFirstRune: {
          PinoVmString s = StrArg(0);
          return PinoValue.FromRune(s.ByteLength == 0 ? 0 : s.DecodeRuneAt(0, out _));
        }

      case IrRuntimeOp.ToStr:
        return NewStringValue(Format(Arg(0), call.Arguments.Length > 0 ? func.OperandType(call.Arguments[0]) : IrTypeId.Invalid, quoteStrings: false));

      case IrRuntimeOp.IfaceTypeName: {
          var box = UseObject((PinoVmIfaceBox) Arg(0).Obj!, "type name lookup");
          IrVTable vtable = _module.VTables[box.VTableId];
          return NewStringValue(vtable.TypeName ?? _types.GetType(vtable.ConcreteStructType).Name);
        }

      case IrRuntimeOp.RandSeed:
        _seededRandom = new SeededRandom(Arg(0).Raw);
        return default;

      case IrRuntimeOp.RandFloat:
        return PinoValue.FromFloat(_seededRandom?.NextDouble() ?? _host.Random.NextDouble());

      case IrRuntimeOp.RandInt: {
          long limit = Arg(0).Raw;
          return PinoValue.FromInt(limit <= 0 ? 0 : _seededRandom?.NextInt64(limit) ?? _host.Random.NextInt64(limit));
        }

      case IrRuntimeOp.Sqrt:
        return PinoValue.FromFloat(Math.Sqrt(Arg(0).AsFloat));
      case IrRuntimeOp.Floor:
        return PinoValue.FromFloat(Math.Floor(Arg(0).AsFloat));
      case IrRuntimeOp.Ceil:
        return PinoValue.FromFloat(Math.Ceiling(Arg(0).AsFloat));
      case IrRuntimeOp.Round:
        return PinoValue.FromFloat(Math.Round(Arg(0).AsFloat, MidpointRounding.AwayFromZero));
      case IrRuntimeOp.Pow:
        return PinoValue.FromFloat(Math.Pow(Arg(0).AsFloat, Arg(1).AsFloat));
      case IrRuntimeOp.Sin:
        return PinoValue.FromFloat(Math.Sin(Arg(0).AsFloat));
      case IrRuntimeOp.Cos:
        return PinoValue.FromFloat(Math.Cos(Arg(0).AsFloat));
      case IrRuntimeOp.Log:
        return PinoValue.FromFloat(Math.Log(Arg(0).AsFloat));
      case IrRuntimeOp.AbsInt: {
          long x = Arg(0).Raw;
          return PinoValue.FromInt(x < 0 ? unchecked(-x) : x);
        }
      case IrRuntimeOp.AbsFloat:
        return PinoValue.FromFloat(Math.Abs(Arg(0).AsFloat));
      case IrRuntimeOp.MinInt:
        return PinoValue.FromInt(Math.Min(Arg(0).Raw, Arg(1).Raw));
      case IrRuntimeOp.MinFloat: {
          double x = Arg(0).AsFloat;
          double y = Arg(1).AsFloat;
          // Match the C comparison for signed-zero ties and unordered operands.
          return PinoValue.FromFloat(x == y || double.IsNaN(x) ? y : Math.Min(x, y));
        }
      case IrRuntimeOp.MaxInt:
        return PinoValue.FromInt(Math.Max(Arg(0).Raw, Arg(1).Raw));
      case IrRuntimeOp.MaxFloat: {
          double x = Arg(0).AsFloat;
          double y = Arg(1).AsFloat;
          // Match the C comparison for signed-zero ties and unordered operands.
          return PinoValue.FromFloat(x == y || double.IsNaN(x) ? y : Math.Max(x, y));
        }

      case IrRuntimeOp.Time:
        return PinoValue.FromFloat(_host.ClockMs());

      case IrRuntimeOp.Sleep:
        _host.Sleep((int) Math.Clamp(Arg(0).Raw, 0, int.MaxValue));
        return default;

      case IrRuntimeOp.Clear:
        _host.Clear();
        return default;

      case IrRuntimeOp.RegexCompile: {
          PinoVmString patternStr = StrArg(0);
          PinoRegex regex;
          try {
            regex = PinoRegex.Compile(patternStr.Span);
          } catch (PinoRegexParseException ex) {
            throw new PinoVmPanic(ex.Message);
          }

          PinoVmString ownedPattern = Alloc(new PinoVmString(patternStr.Span.ToArray(), 0, patternStr.ByteLength, isAscii: patternStr.IsAscii), _types.String);
          var rx = new PinoVmRegex(ownedPattern, regex);
          Alloc(rx, destType);
          return PinoValue.FromObject(rx);
        }

      case IrRuntimeOp.Args:
        return StringVector(_host.Arguments, destType);

      case IrRuntimeOp.Env: {
          string key = StrArg(0).ToString();
          string? value = key.Contains('\0') ? null : _host.GetEnvironmentVariable(key);
          return value is null ? MakeNone(destType) : MakeSome(destType, NewStringValue(value));
        }

      case IrRuntimeOp.Cwd:
        return PathResult(destType, _host.Fs.GetWorkingDirectory(out string cwd), cwd);

      case IrRuntimeOp.ListDir: {
          string path = StrArg(0).ToString();
          if (_host.Fs.ListDirectory(path, out string[] entries) is { } error) {
            return MakeIoError(destType, error, path);
          }

          IrTypeId vectorType = VariantFieldType(destType, "Success", 0);
          return MakeUnion(destType, "Success", StringVector(entries, vectorType, sort: true));
        }

      case IrRuntimeOp.MakeDir:
      case IrRuntimeOp.RemoveFile:
      case IrRuntimeOp.AppendFile: {
          string path = StrArg(0).ToString();
          VmFileError? error = call.Op switch {
            IrRuntimeOp.MakeDir => _host.Fs.MakeDirectory(path),
            IrRuntimeOp.RemoveFile => _host.Fs.RemoveFile(path),
            _ => _host.Fs.AppendFile(path, StrArg(1).ToString()),
          };
          return PathResult(destType, error, path);
        }

      case IrRuntimeOp.IsDir:
        return PinoValue.FromBool(_host.Fs.IsDirectory(StrArg(0).ToString()));

      case IrRuntimeOp.JsonParse:
        return ParseJson(StrArg(0), destType);

      case IrRuntimeOp.JsonStringify:
        return StringifyJson(Arg(0));

      case IrRuntimeOp.ReadFile:
        return ExecReadFile(StrArg(0).ToString(), destType);

      case IrRuntimeOp.WriteFile:
        return ExecWriteFile(StrArg(0).ToString(), StrArg(1).ToString(), destType);

      case IrRuntimeOp.FileExists:
        return PinoValue.FromBool(_host.Fs.Exists(StrArg(0).ToString()));

      case IrRuntimeOp.StrLower:
        return NewStringValue(StrArg(0).ToString().ToLowerInvariant());

      case IrRuntimeOp.StrUpper:
        return NewStringValue(StrArg(0).ToString().ToUpperInvariant());

      case IrRuntimeOp.StrTrim:
        return TrimSlice(StrArg(0), trimStart: true, trimEnd: true);

      case IrRuntimeOp.StrTrimStart:
        return TrimSlice(StrArg(0), trimStart: true, trimEnd: false);

      case IrRuntimeOp.StrTrimEnd:
        return TrimSlice(StrArg(0), trimStart: false, trimEnd: true);

      case IrRuntimeOp.StrClone:
      case IrRuntimeOp.StrToCString: {
          PinoVmString s = StrArg(0);
          return PinoValue.FromObject(Alloc(new PinoVmString(s.Span.ToArray(), 0, s.ByteLength, isAscii: s.IsAscii), _types.String));
        }

      case IrRuntimeOp.StrContains:
        return PinoValue.FromBool(StrArg(0).Span.IndexOf(StrArg(1).Span) >= 0);

      case IrRuntimeOp.StrStartsWith:
        return PinoValue.FromBool(StrArg(0).Span.StartsWith(StrArg(1).Span));

      case IrRuntimeOp.StrEndsWith:
        return PinoValue.FromBool(StrArg(0).Span.EndsWith(StrArg(1).Span));

      case IrRuntimeOp.StrIndexOf: {
          PinoVmString s = StrArg(0);
          int at = s.Span.IndexOf(StrArg(1).Span);
          return PinoValue.FromInt(at < 0 ? -1 : RunesBefore(s, at));
        }

      case IrRuntimeOp.StrLastIndexOf: {
          PinoVmString s = StrArg(0);
          PinoVmString sub = StrArg(1);
          if (sub.ByteLength == 0) {
            return PinoValue.FromInt(s.RuneCount);
          }

          int at = s.Span.LastIndexOf(sub.Span);
          return PinoValue.FromInt(at < 0 ? -1 : RunesBefore(s, at));
        }

      case IrRuntimeOp.StrSplit:
        return SplitString(StrArg(0), StrArg(1), destType);

      case IrRuntimeOp.StrReplace: {
          string source = StrArg(0).ToString();
          string oldText = StrArg(1).ToString();
          string newText = StrArg(2).ToString();
          return NewStringValue(oldText.Length == 0 ? source : source.Replace(oldText, newText, StringComparison.Ordinal));
        }

      case IrRuntimeOp.StrSubstring: {
          PinoVmString s = StrArg(0);
          long start = Arg(1).Raw;
          long length = Arg(2).Raw;
          int runes = s.RuneCount;
          if (start < 0 || length < 0 || start + length > runes) {
            throw new PinoVmPanic(string.Create(
                CultureInfo.InvariantCulture,
                $"Substring starting at {start} with length {length} is out of range for a string of length {runes}."));
          }

          if (s.IsAscii) {
            return PinoValue.FromObject(Alloc(s.Slice((int) start, (int) length), _types.String));
          }

          int byteStart = s.ByteOffsetOfRune((int) start);
          int byteEnd = start + length == runes ? s.ByteLength : s.ByteOffsetOfRune((int) (start + length));
          return PinoValue.FromObject(Alloc(s.Slice(byteStart, byteEnd - byteStart), _types.String));
        }

      case IrRuntimeOp.RegexPattern: {
          var rx = UseObject((PinoVmRegex) Arg(0).Obj!, "regex access");
          _rc.Inc(rx.Pattern);
          return PinoValue.FromObject(rx.Pattern);
        }

      case IrRuntimeOp.RegexHasMatch:
        return PinoValue.FromBool(RegexArg(Arg(0)).Regex.HasMatch(StrArg(1).Span));

      case IrRuntimeOp.RegexMatchPrefix: {
          PinoVmString text = StrArg(1);
          return RegexArg(Arg(0)).Regex.MatchPrefix(text.Span, out int end)
              ? PinoValue.FromObject(Alloc(text.Slice(0, end), _types.String))
              : NewStringValue(string.Empty);
        }

      case IrRuntimeOp.RegexFind: {
          PinoVmString text = StrArg(1);
          return RegexArg(Arg(0)).Regex.Find(text.Span, out int start, out int end)
              ? PinoValue.FromObject(Alloc(text.Slice(start, end - start), _types.String))
              : NewStringValue(string.Empty);
        }

      case IrRuntimeOp.RegexFindAll: {
          PinoVmString text = StrArg(1);
          List<(int Start, int End)> matches = RegexArg(Arg(0)).Regex.FindAll(text.Span);
          var vec = new PinoVmVec(matches.Count);
          foreach ((int start, int end) in matches) {
            vec.Add(PinoValue.FromObject(Alloc(text.Slice(start, end - start), _types.String)));
          }

          Alloc(vec, destType);
          return PinoValue.FromObject(vec);
        }

      case IrRuntimeOp.RegexCount:
        return PinoValue.FromInt(RegexArg(Arg(0)).Regex.Count(StrArg(1).Span));

      case IrRuntimeOp.RegexReplace: {
          PinoVmString text = StrArg(1);
          PinoVmString repl = StrArg(2);
          byte[] replaced = RegexArg(Arg(0)).Regex.Replace(text.Span, repl.Span);
          return PinoValue.FromObject(Alloc(new PinoVmString(replaced, 0, replaced.Length), _types.String));
        }

      default:
        throw new PinoVmInternalException($"The VM has no implementation for the runtime operation '{call.Op}'.");
    }
  }

  private PinoValue NewStringValue(string text) => PinoValue.FromObject(NewString(text));

  private PinoVmRegex RegexArg(PinoValue value) => UseObject((PinoVmRegex) value.Obj!, "regex access");

  private static int RunesBefore(PinoVmString s, int bytePos) {
    if (s.IsAscii) {
      return bytePos;
    }

    int count = 0;
    for (int i = 0; i < bytePos; i++) {
      if ((s.Bytes[s.Offset + i] & 0xC0) != 0x80) {
        count++;
      }
    }

    return count;
  }

  private PinoValue TrimSlice(PinoVmString s, bool trimStart, bool trimEnd) {
    int start = 0;
    int end = s.ByteLength;
    if (trimStart) {
      while (start < end) {
        int cp = s.DecodeRuneAt(start, out int width);
        if (!Rune.IsWhiteSpace(new Rune(Rune.IsValid(cp) ? cp : 0xFFFD))) {
          break;
        }

        start += width;
      }
    }

    if (trimEnd) {
      while (end > start) {
        int back = end - 1;
        while (back > start && (s.Bytes[s.Offset + back] & 0xC0) == 0x80) {
          back--;
        }

        int cp = s.DecodeRuneAt(back, out _);
        if (!Rune.IsWhiteSpace(new Rune(Rune.IsValid(cp) ? cp : 0xFFFD))) {
          break;
        }

        end = back;
      }
    }

    return PinoValue.FromObject(Alloc(s.Slice(start, end - start), _types.String));
  }

  private PinoValue SplitString(PinoVmString s, PinoVmString separator, IrTypeId vectorType) {
    var vec = new PinoVmVec(4);
    if (separator.ByteLength == 0) {
      vec.Add(PinoValue.FromObject(Alloc(s.Slice(0, s.ByteLength), _types.String)));
    } else {
      int pos = 0;
      while (true) {
        int at = s.Span[pos..].IndexOf(separator.Span);
        if (at < 0) {
          vec.Add(PinoValue.FromObject(Alloc(s.Slice(pos, s.ByteLength - pos), _types.String)));
          break;
        }

        vec.Add(PinoValue.FromObject(Alloc(s.Slice(pos, at), _types.String)));
        pos += at + separator.ByteLength;
      }
    }

    Alloc(vec, vectorType);
    return PinoValue.FromObject(vec);
  }

  private IrTypeId VariantFieldType(IrTypeId unionType, string variantName, int fieldIndex) {
    var union = (IrUnionType) _types.GetType(unionType);
    foreach (IrUnionVariant variant in union.Variants) {
      if (string.Equals(variant.Name, variantName, StringComparison.Ordinal)) {
        return variant.Fields[fieldIndex].Type;
      }
    }

    throw new PinoVmInternalException($"Union '{union.Name}' has no variant '{variantName}'.");
  }

  private PinoValue StringVector(IReadOnlyList<string> values, IrTypeId type, bool sort = false) {
    var vec = new PinoVmVec(values.Count);
    foreach (string value in values) {
      vec.Add(NewStringValue(value));
    }

    if (sort) {
      // Compare the same UTF-8 bytes as pino_str_cmp, including supplementary characters.
      Array.Sort(vec.Items, 0, values.Count, Comparer<PinoValue>.Create(static (a, b) =>
          ((PinoVmString) a.Obj!).Span.SequenceCompareTo(((PinoVmString) b.Obj!).Span)));
    }

    return PinoValue.FromObject(Alloc(vec, type));
  }

  private PinoValue PathResult(IrTypeId type, VmFileError? error, string path) =>
      error is { } failure ? MakeIoError(type, failure, path) : MakeUnion(type, "Success", NewStringValue(path));

  private PinoValue MakeIoError(IrTypeId resultType, VmFileError error, string path) {
    IrTypeId ioErrorType = VariantFieldType(resultType, "Failure", 0);
    (string variant, string payload) = error.Kind switch {
      VmFileErrorKind.NotFound => ("NotFound", path),
      VmFileErrorKind.PermissionDenied => ("PermissionDenied", string.IsNullOrEmpty(error.Message) ? path : error.Message),
      VmFileErrorKind.AlreadyExists => ("AlreadyExists", path),
      _ => ("Gremlin", error.Message),
    };
    PinoValue ioError = MakeUnion(ioErrorType, variant, NewStringValue(payload));
    return MakeUnion(resultType, "Failure", ioError);
  }

  private PinoValue ExecReadFile(string path, IrTypeId resultType) =>
      _host.Fs.TryReadAllText(path, out string content, out VmFileError error)
          ? MakeUnion(resultType, "Success", NewStringValue(content))
          : MakeIoError(resultType, error, path);

  private PinoValue ExecWriteFile(string path, string content, IrTypeId resultType) =>
      _host.Fs.TryWriteAllText(path, content, out VmFileError error)
          ? MakeUnion(resultType, "Success", NewStringValue(path))
          : MakeIoError(resultType, error, path);
}
