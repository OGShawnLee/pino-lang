using System.Buffers;
using System.Text;
using System.Text.Json;
using System.Text.Unicode;

using Pino.Compiler.IR;

namespace Pino.Vm;

public sealed partial class PinoVm {
  private const int JsonMaxDepth = 64;
  private const string JsonWritePanic = "This value cannot be written as JSON.";

  private PinoValue ParseJson(PinoVmString text, IrTypeId resultType) {
    PinoValue Invalid() => MakeUnion(resultType, "Failure", NewStringValue("Invalid JSON."));
    if (!Utf8.IsValid(text.Span) || text.Span.StartsWith(Encoding.UTF8.Preamble)) {
      return Invalid();
    }

    JsonDocument document;
    try {
      document = JsonDocument.Parse(text.Bytes.AsMemory(text.Offset, text.ByteLength),
          new JsonDocumentOptions { MaxDepth = JsonMaxDepth });
    } catch (JsonException) {
      return Invalid();
    }

    using (document) {
      // The DOM defers decoding strings and numbers. Validate every value (even
      // overwritten keys) before allocating any shadow-RC objects.
      try {
        if (!ValidateJson(document.RootElement)) {
          return Invalid();
        }
      } catch (InvalidOperationException) {
        // GetString and Name reject unpaired UTF-16 surrogates.
        return Invalid();
      }

      IrTypeId json = VariantFieldType(resultType, "Success", 0);
      return MakeUnion(resultType, "Success", MaterializeJson(document.RootElement, json));
    }
  }

  private static bool ValidateJson(JsonElement element) {
    switch (element.ValueKind) {
      case JsonValueKind.Number:
        return element.TryGetDouble(out double number) && double.IsFinite(number);
      case JsonValueKind.String:
        _ = element.GetString();
        break;
      case JsonValueKind.Array:
        foreach (var child in element.EnumerateArray()) {
          if (!ValidateJson(child)) return false;
        }
        break;
      case JsonValueKind.Object:
        foreach (var property in element.EnumerateObject()) {
          _ = property.Name;
          if (!ValidateJson(property.Value)) return false;
        }
        break;
    }
    return true;
  }

  private PinoValue MaterializeJson(JsonElement element, IrTypeId json) {
    switch (element.ValueKind) {
      case JsonValueKind.Null:
        return MakeUnion(json, "Null");
      case JsonValueKind.True:
      case JsonValueKind.False:
        return MakeUnion(json, "Bool", PinoValue.FromBool(element.GetBoolean()));
      case JsonValueKind.Number:
        return MakeUnion(json, "Number", PinoValue.FromFloat(element.GetDouble()));
      case JsonValueKind.String:
        return MakeUnion(json, "String", NewStringValue(element.GetString()!));
      case JsonValueKind.Array: {
          var vector = Alloc(new PinoVmVec(element.GetArrayLength()), VariantFieldType(json, "Array", 0));
          foreach (var child in element.EnumerateArray()) {
            vector.Add(MaterializeJson(child, json));
          }
          return MakeUnion(json, "Array", PinoValue.FromObject(vector));
        }
      case JsonValueKind.Object: {
          var type = (IrMapType) _types.GetType(VariantFieldType(json, "Object", 0));
          var map = Alloc(new PinoVmMap(), type.Id);
          foreach (var property in element.EnumerateObject()) {
            MapPut(map, type, NewStringValue(property.Name), MaterializeJson(property.Value, json));
          }
          return MakeUnion(json, "Object", PinoValue.FromObject(map));
        }
      default:
        throw new PinoVmInternalException("Unexpected JSON token.");
    }
  }

  private PinoValue StringifyJson(PinoValue value) {
    var output = new ArrayBufferWriter<byte>();
    WriteJson(output, value, 0);
    var text = new PinoVmString(output.WrittenSpan.ToArray(), 0, output.WrittenCount);
    return PinoValue.FromObject(Alloc(text, _types.String));
  }

  private void WriteJson(ArrayBufferWriter<byte> output, PinoValue value, int depth) {
    if (value.Raw == 0) {
      output.Write("null"u8);
      return;
    }
    PinoValue field = ((PinoValue[]) value.Obj!)[0];
    switch (value.Raw) {
      case 1:
        output.Write(field.AsBool ? "true"u8 : "false"u8);
        break;
      case 2:
        if (!double.IsFinite(field.AsFloat)) throw new PinoVmPanic(JsonWritePanic);
        output.Write(Encoding.UTF8.GetBytes(FormatFloat(field.AsFloat)));
        break;
      case 3:
        WriteJsonString(output, field);
        break;
      case 4: {
          if (depth >= JsonMaxDepth) throw new PinoVmPanic(JsonWritePanic);
          var vector = UseObject((PinoVmVec) field.Obj!, "JSON array");
          output.Write("["u8);
          for (int i = 0; i < vector.Count; i++) {
            if (i != 0) output.Write(","u8);
            WriteJson(output, vector.Items[i], depth + 1);
          }
          output.Write("]"u8);
          break;
        }
      case 5: {
          if (depth >= JsonMaxDepth) throw new PinoVmPanic(JsonWritePanic);
          var map = UseObject((PinoVmMap) field.Obj!, "JSON object");
          output.Write("{"u8);
          bool comma = false;
          for (int i = 0; i < map.SlotLength; i++) {
            if (!map.SlotIsLive(i)) continue;
            if (comma) output.Write(","u8);
            comma = true;
            ref var entry = ref map.EntryAt(i);
            WriteJsonString(output, entry.Key);
            output.Write(":"u8);
            WriteJson(output, entry.Value, depth + 1);
          }
          output.Write("}"u8);
          break;
        }
      default:
        throw new PinoVmInternalException("Unexpected JSON variant.");
    }
  }

  private void WriteJsonString(ArrayBufferWriter<byte> output, PinoValue value) {
    ReadOnlySpan<byte> bytes = UseObject((PinoVmString) value.Obj!, "JSON string").Span;
    output.Write("\""u8);
    int start = 0;
    for (int i = 0; i < bytes.Length; i++) {
      byte b = bytes[i];
      if (b >= 32 && b != '"' && b != '\\') continue;
      output.Write(bytes[start..i]);
      start = i + 1;
      switch (b) {
        case (byte) '"': output.Write("\\\""u8); break;
        case (byte) '\\': output.Write("\\\\"u8); break;
        case (byte) '\b': output.Write("\\b"u8); break;
        case (byte) '\f': output.Write("\\f"u8); break;
        case (byte) '\n': output.Write("\\n"u8); break;
        case (byte) '\r': output.Write("\\r"u8); break;
        case (byte) '\t': output.Write("\\t"u8); break;
        default:
          ReadOnlySpan<byte> hex = "0123456789abcdef"u8;
          output.Write("\\u00"u8);
          Span<byte> digits = output.GetSpan(2);
          digits[0] = hex[b >> 4];
          digits[1] = hex[b & 15];
          output.Advance(2);
          break;
      }
    }
    output.Write(bytes[start..]);
    output.Write("\""u8);
  }
}
