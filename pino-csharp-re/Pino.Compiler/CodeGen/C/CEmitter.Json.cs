using Pino.Compiler.IR;

namespace Pino.Compiler.CodeGen.C;

public sealed partial class CEmitter {
  private IrTypeId? _jsonParseResult;
  private IrTypeId? _jsonStringifyInput;

  private void EmitJsonHelpers() {
    if (_jsonParseResult is { } result) {
      var success = ((IrUnionType) _types.GetType(result)).Variants[0];
      var json = (IrUnionType) _types.GetType(success.Fields[0].Type);
      EmitJsonParser(result, json);
    }
    if (_jsonStringifyInput is { } input) {
      EmitJsonWriter(CType(input));
    }
  }

  // A frame owns its in-progress container and any decoded key awaiting a value.
  // The collection helpers consume both arguments, including on replacement.
  private void EmitJsonParser(IrTypeId result, IrUnionType json) {
    string value = CType(json.Id);
    IrTypeId array = json.Variants[4].Fields[0].Type;
    IrTypeId obj = json.Variants[5].Fields[0].Type;
    _sb.Append($$"""
        typedef struct {
          {{value}} container;
          PinoString key;
        } PinoJsonFrame;

        typedef struct {
          {{value}} root;
          int depth;
          PinoJsonFrame frames[PINO_JSON_MAX_DEPTH];
        } PinoJsonBuilder;

        static bool pj_accept(PinoJsonBuilder* b, {{value}} v) {
          if (!b->depth) {
            b->root = v;
          } else {
            PinoJsonFrame* f = &b->frames[b->depth - 1];
            if (f->container.tag == 4) {
              {{VecPushFnName(array)}}(&f->container.u.v4.f0, v);
            } else {
              {{MapSetFnName(obj)}}(&f->container.u.v5.f0, f->key, v);
              f->key = PINO_STR_EMPTY;
            }
          }
          return true;
        }

        static bool pj_null(void* ctx) {
          {{value}} v = {0};
          return pj_accept(ctx, v);
        }
        static bool pj_bool(void* ctx, bool x) {
          {{value}} v = {0};
          v.tag = 1;
          v.u.v1.f0 = x;
          return pj_accept(ctx, v);
        }
        static bool pj_number(void* ctx, double x) {
          {{value}} v = {0};
          v.tag = 2;
          v.u.v2.f0 = x;
          return pj_accept(ctx, v);
        }
        static bool pj_string(void* ctx, const char* bytes, size_t len) {
          {{value}} v = {0};
          v.tag = 3;
          v.u.v3.f0 = pino_str_from_bytes(bytes, (int64_t)len);
          return pj_accept(ctx, v);
        }
        static bool pj_key(void* ctx, const char* bytes, size_t len) {
          PinoJsonBuilder* b = ctx;
          b->frames[b->depth - 1].key = pino_str_from_bytes(bytes, (int64_t)len);
          return true;
        }
        static bool pj_array(void* ctx) {
          PinoJsonBuilder* b = ctx;
          PinoJsonFrame* f = &b->frames[b->depth++];
          f->container.tag = 4;
          f->container.u.v4.f0 = &{{EmptySingletonCName(array)}};
          return true;
        }
        static bool pj_object(void* ctx) {
          PinoJsonBuilder* b = ctx;
          PinoJsonFrame* f = &b->frames[b->depth++];
          f->container.tag = 5;
          f->container.u.v5.f0 = &{{EmptySingletonCName(obj)}};
          return true;
        }
        static bool pj_end(void* ctx) {
          PinoJsonBuilder* b = ctx;
          --b->depth;
          return pj_accept(b, b->frames[b->depth].container);
        }

        static {{CType(result)}} pino_json_parse(PinoString text) {
          static const PinoJsonCallbacks callbacks = {
            pj_null, pj_bool, pj_number, pj_string, pj_array, pj_end, pj_object, pj_key, pj_end
          };
          PinoJsonBuilder b = {0};
          {{CType(result)}} result = {0};
          if (pino_json_parse_str(text, &callbacks, &b)) {
            result.u.v0.f0 = b.root;
          } else {
            while (b.depth) {
              PinoJsonFrame* f = &b.frames[--b.depth];
              pino_str_release(f->key);
              {{DropFnName(json.Id)}}(f->container);
            }
            {{DropFnName(json.Id)}}(b.root);
            result.tag = 1;
            result.u.v1.f0 = PINO_STR_LIT(PINO_JSON_INVALID_ERR);
          }
          return result;
        }

        """);
  }

  private void EmitJsonWriter(string value) {
    _sb.Append($$"""
        static bool pj_write(PinoJsonWriter* w, const {{value}}* v, int depth) {
          switch (v->tag) {
            case 0: return pino_json_write_null(w);
            case 1: return pino_json_write_bool(w, v->u.v1.f0);
            case 2: return pino_json_write_number(w, v->u.v2.f0);
            case 3: return pino_json_write_pino_str(w, v->u.v3.f0);
            case 4: {
              if (depth >= PINO_JSON_MAX_DEPTH || !pino_json_write_array_begin(w)) return false;
              for (int64_t i = 0; i < v->u.v4.f0->len; i++) {
                if (i && !pino_json_write_comma(w)) return false;
                if (!pj_write(w, &v->u.v4.f0->data[i], depth + 1)) return false;
              }
              return pino_json_write_array_end(w);
            }
            case 5: {
              bool comma = false;
              if (depth >= PINO_JSON_MAX_DEPTH || !pino_json_write_object_begin(w)) return false;
              for (int64_t i = 0; i < v->u.v5.f0->entry_len; i++) {
                if (v->u.v5.f0->entries[i].state != 1) continue;
                if (comma && !pino_json_write_comma(w)) return false;
                comma = true;
                if (!pino_json_write_pino_str(w, v->u.v5.f0->entries[i].key)
                    || !pino_json_write_colon(w)
                    || !pj_write(w, &v->u.v5.f0->entries[i].value, depth + 1)) return false;
              }
              return pino_json_write_object_end(w);
            }
            default: return false;
          }
        }

        static PinoString pino_json_stringify({{value}} v, PinoLoc loc) {
          PinoJsonWriter w;
          pino_json_writer_init(&w);
          if (!pj_write(&w, &v, 0)) {
            pino_json_writer_free(&w);
            pino_panic_cstr_at(PINO_JSON_WRITE_PANIC, loc);
          }
          return pino_json_writer_finish(&w);
        }

        """);
  }
}
