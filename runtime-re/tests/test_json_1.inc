/* JSON parser sink helpers and RFC 8259 / D-196 parser tests (sections 1-8). */
/* Included under #ifdef PINO_TEST_JSON from test_runtime.c. */

typedef struct JsonTestSink {
  PinoJsonWriter writer;
  uint8_t stack[PINO_JSON_MAX_DEPTH]; /* 0 = array, 1 = object */
  uint32_t counts[PINO_JSON_MAX_DEPTH];
  int depth;
  bool after_key;
  int events;
  int abort_at_event; /* > 0 to return false on that 1-based event */
  double last_number;
  uint64_t last_number_bits;
  int number_count;
  char last_str[256];
  size_t last_str_len;
  int string_count;
  char keys[8][32];
  int key_count;
} JsonTestSink;

static void json_sink_init(JsonTestSink* s, int abort_at) {
  memset(s, 0, sizeof *s);
  pino_json_writer_init(&s->writer);
  s->abort_at_event = abort_at;
}

static void json_sink_free(JsonTestSink* s) { pino_json_writer_free(&s->writer); }

static bool json_sink_before_value(JsonTestSink* s) {
  if (s->depth > 0) {
    if (s->stack[s->depth - 1] == 0u) {
      if (s->counts[s->depth - 1] > 0u && !pino_json_write_comma(&s->writer)) {
        return false;
      }
      s->counts[s->depth - 1]++;
    } else if (s->after_key) {
      s->after_key = false;
    }
  }
  return true;
}

static bool json_sink_step(JsonTestSink* s) {
  s->events++;
  return s->abort_at_event <= 0 || s->events != s->abort_at_event;
}

static bool json_cb_null(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  return json_sink_before_value(s) && pino_json_write_null(&s->writer);
}

static bool json_cb_bool(void* ctx, bool value) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  return json_sink_before_value(s) && pino_json_write_bool(&s->writer, value);
}

static bool json_cb_number(void* ctx, double value) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  s->last_number = value;
  memcpy(&s->last_number_bits, &value, sizeof value);
  s->number_count++;
  return json_sink_before_value(s) && pino_json_write_number(&s->writer, value);
}

static bool json_cb_string(void* ctx, const char* utf8, size_t len) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  size_t copy_n = len < sizeof s->last_str ? len : sizeof s->last_str;
  if (copy_n > 0u) {
    memcpy(s->last_str, utf8, copy_n);
  }
  s->last_str_len = len;
  s->string_count++;
  return json_sink_before_value(s) && pino_json_write_string(&s->writer, utf8, len);
}

static bool json_cb_array_begin(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  if (!json_sink_before_value(s) || !pino_json_write_array_begin(&s->writer)) return false;
  s->stack[s->depth] = 0u;
  s->counts[s->depth] = 0u;
  s->depth++;
  return true;
}

static bool json_cb_array_end(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  s->depth--;
  return pino_json_write_array_end(&s->writer);
}

static bool json_cb_object_begin(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  if (!json_sink_before_value(s) || !pino_json_write_object_begin(&s->writer)) return false;
  s->stack[s->depth] = 1u;
  s->counts[s->depth] = 0u;
  s->depth++;
  return true;
}

static bool json_cb_object_key(void* ctx, const char* utf8, size_t len) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  if (s->key_count < 8 && len < sizeof s->keys[0]) {
    memcpy(s->keys[s->key_count], utf8, len);
    s->keys[s->key_count][len] = '\0';
    s->key_count++;
  }
  if (s->counts[s->depth - 1] > 0u && !pino_json_write_comma(&s->writer)) return false;
  s->counts[s->depth - 1]++;
  s->after_key = true;
  return pino_json_write_string(&s->writer, utf8, len) && pino_json_write_colon(&s->writer);
}

static bool json_cb_object_end(void* ctx) {
  JsonTestSink* s = (JsonTestSink*)ctx;
  if (!json_sink_step(s)) return false;
  s->depth--;
  return pino_json_write_object_end(&s->writer);
}

static const PinoJsonCallbacks k_json_sink_cbs = {
    json_cb_null,         json_cb_bool,       json_cb_number,
    json_cb_string,       json_cb_array_begin, json_cb_array_end,
    json_cb_object_begin, json_cb_object_key,  json_cb_object_end,
};

static bool json_roundtrip_eq(const char* input, size_t input_len, const char* expected) {
  JsonTestSink sink;
  json_sink_init(&sink, 0);
  bool ok = pino_json_parse_bytes(input, input_len, &k_json_sink_cbs, &sink);
  if (!ok) {
    json_sink_free(&sink);
    return false;
  }
  PinoString out = pino_json_writer_finish(&sink.writer);
  bool eq = str_is(out, expected);
  pino_str_release(out);
  return eq;
}

static uint64_t f64_bits(double v) {
  uint64_t b = 0u;
  memcpy(&b, &v, sizeof b);
  return b;
}

static double f64_from_bits(uint64_t b) {
  double v = 0.0;
  memcpy(&v, &b, sizeof v);
  return v;
}


static void test_json_parser(void) {
  /* 1. Constants and normalized messages (D-196). */
  CHECK(PINO_JSON_MAX_DEPTH == 64);
  CHECK(strcmp(PINO_JSON_INVALID_ERR, "Invalid JSON.") == 0);
  CHECK(strcmp(PINO_JSON_WRITE_PANIC, "This value cannot be written as JSON.") == 0);

  /* 2. Valid primitives, whitespace, containers, and length-bounded slices. */
  CHECK(json_roundtrip_eq("null", 4u, "null"));
  CHECK(json_roundtrip_eq("true", 4u, "true"));
  CHECK(json_roundtrip_eq("false", 5u, "false"));
  CHECK(json_roundtrip_eq(" \t\r\n 42 \r\n\t ", 12u, "42.0"));
  CHECK(json_roundtrip_eq("[]", 2u, "[]"));
  CHECK(json_roundtrip_eq("{}", 2u, "{}"));
  CHECK(json_roundtrip_eq("[ \t\r\n ]", 7u, "[]"));
  CHECK(json_roundtrip_eq("{ \r\n }", 6u, "{}"));
  CHECK(json_roundtrip_eq("[1,true,false,null,\"hi\",[],{}]", 30u, "[1.0,true,false,null,\"hi\",[],{}]"));
  CHECK(json_roundtrip_eq("{\"a\":[1,{\"b\":true}],\"c\":null}", 29u, "{\"a\":[1.0,{\"b\":true}],\"c\":null}"));

  /* Length-bounded input: do not read past data + len (no NUL needed). */
  CHECK(json_roundtrip_eq("12345garbage", 2u, "12.0"));
  CHECK(json_roundtrip_eq("\"abc\"TRAILING", 5u, "\"abc\""));
  CHECK(pino_json_parse_bytes("trueXYZ", 4u, NULL, NULL));

  /* Convenience wrapper pino_json_parse_str on both inline SSO and heap PinoString. */
  {
    JsonTestSink sink;
    json_sink_init(&sink, 0);
    PinoString short_json = pino_str_from_bytes("[1,2,3]", 7);
    CHECK(pino_str_is_inline(&short_json));
    CHECK(pino_json_parse_str(short_json, &k_json_sink_cbs, &sink));
    PinoString out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "[1.0,2.0,3.0]"));
    pino_str_release(out);
    pino_str_release(short_json);

    json_sink_init(&sink, 0);
    PinoString long_json = pino_str_from_bytes("{\"long_key_exceeding_sso\": [1, 2, 3, 4]}", 40);
    CHECK(!pino_str_is_inline(&long_json));
    CHECK(pino_json_parse_str(long_json, &k_json_sink_cbs, &sink));
    out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "{\"long_key_exceeding_sso\":[1.0,2.0,3.0,4.0]}"));
    pino_str_release(out);
    pino_str_release(long_json);
  }

  /* 3. Exact binary64 number parsing: -0.0, exponents, subnormals, 53-bit ints, rounding, long decimals. */
  {
    const struct {
      const char* text;
      uint64_t expected_bits;
    } num_cases[] = {
        {"0", 0x0000000000000000ULL},
        {"-0", 0x8000000000000000ULL},
        {"-0.0", 0x8000000000000000ULL},
        {"-0e999999", 0x8000000000000000ULL},
        {"0e999999", 0x0000000000000000ULL},
        {"1e-400", 0x0000000000000000ULL},
        {"-1e-400", 0x8000000000000000ULL},
        {"0.1", f64_bits(0.1)},
        {"0.2", f64_bits(0.2)},
        {"0.3", f64_bits(0.3)},
        {"-3.14159", f64_bits(-3.14159)},
        {"1e20", f64_bits(1e20)},
        {"1e23", 0x44B52D02C7E14AF6ULL},
        {"1E+05", f64_bits(1e5)},
        {"1.5e-07", f64_bits(1.5e-7)},
        {"9007199254740991", f64_bits(9007199254740991.0)}, /* 2^53 - 1 */
        {"9007199254740992", f64_bits(9007199254740992.0)}, /* 2^53 */
        {"9007199254740993", f64_bits(9007199254740992.0)}, /* tie to even -> 2^53 */
        {"9007199254740995", f64_bits(9007199254740996.0)}, /* tie to even -> 2^53 + 4 */
        {"1.7976931348623157e308", 0x7FEFFFFFFFFFFFFFULL},  /* DBL_MAX */
        {"-1.7976931348623157e308", 0xFFEFFFFFFFFFFFFFULL}, /* -DBL_MAX */
        {"2.2250738585072014e-308", 0x0010000000000000ULL}, /* DBL_MIN */
        {"2.2250738585072012e-308", 0x0010000000000000ULL}, /* above midpoint -> rounds up to DBL_MIN */
        {"2.2250738585072011e-308", 0x000FFFFFFFFFFFFFULL}, /* below midpoint -> max subnormal */
        {"2.2250738585072009e-308", 0x000FFFFFFFFFFFFFULL}, /* max subnormal */
        {"5e-324", 0x0000000000000001ULL},                  /* min positive subnormal */
        {"-5e-324", 0x8000000000000001ULL},                 /* min negative subnormal */
        {"2.4703282292062327e-324", 0x0000000000000000ULL}, /* below 2^-1075 -> 0.0 */
        {"2.4703282292062328e-324", 0x0000000000000001ULL}, /* above 2^-1075 -> 5e-324 */
        {"1.0000000000000000000000000000000000000000", f64_bits(1.0)},
    };
    for (size_t i = 0; i < sizeof(num_cases) / sizeof(num_cases[0]); i++) {
      JsonTestSink sink;
      json_sink_init(&sink, 0);
      bool ok = pino_json_parse_bytes(num_cases[i].text, strlen(num_cases[i].text), &k_json_sink_cbs, &sink);
      CHECK(ok);
      CHECK(sink.number_count == 1);
      CHECK(sink.last_number_bits == num_cases[i].expected_bits);
      json_sink_free(&sink);
    }

    /* Very long decimal (> 768 digits) with sticky bit and exponent compensation. */
    char long_num[900];
    long_num[0] = '0';
    long_num[1] = '.';
    memset(long_num + 2, '0', 800u);
    long_num[802] = '1';
    memcpy(long_num + 803, "e801", 4u);
    JsonTestSink sink;
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes(long_num, 807u, &k_json_sink_cbs, &sink));
    CHECK(sink.last_number_bits == f64_bits(1.0));
    json_sink_free(&sink);
  }

  /* 4. Strings: escapes, UTF-8 multibyte, surrogate pair combining, embedded NUL, scratch growth. */
  {
    JsonTestSink sink;
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes("\"a\\u0000b\"", 10u, &k_json_sink_cbs, &sink));
    CHECK(sink.last_str_len == 3u);
    CHECK(sink.last_str[0] == 'a' && sink.last_str[1] == '\0' && sink.last_str[2] == 'b');
    PinoString out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "\"a\\u0000b\""));
    pino_str_release(out);

    /* Surrogate pair \uD83D\uDE00 -> U+1F600 (😀: F0 9F 98 80). */
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes("\"\\uD83D\\uDE00\"", 14u, &k_json_sink_cbs, &sink));
    CHECK(sink.last_str_len == 4u && memcmp(sink.last_str, "\xF0\x9F\x98\x80", 4u) == 0);
    out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "\"\xF0\x9F\x98\x80\""));
    pino_str_release(out);

    /* Extreme surrogate pairs: U+10000 and U+10FFFF. */
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes("\"\\uD800\\uDC00\\uDBFF\\uDFFF\"", 26u, &k_json_sink_cbs, &sink));
    CHECK(sink.last_str_len == 8u && memcmp(sink.last_str, "\xF0\x90\x80\x80\xF4\x8F\xBF\xBF", 8u) == 0);
    json_sink_free(&sink);

    /* All standard escapes + BMP \uXXXX + raw UTF-8. */
    const char* esc_in = "\"\\\"\\\\\\/\\b\\f\\n\\r\\t\\u0041\\u00e9\\u20AC\\u2028\xF0\x9F\x8C\xB2\"";
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes(esc_in, strlen(esc_in), &k_json_sink_cbs, &sink));
    const char* expected_decoded = "\"\\/\b\f\n\r\tA\xC3\xA9\xE2\x82\xAC\xE2\x80\xA8\xF0\x9F\x8C\xB2";
    CHECK(sink.last_str_len == strlen(expected_decoded));
    CHECK(memcmp(sink.last_str, expected_decoded, sink.last_str_len) == 0);
    out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "\"\\\"\\\\/\\b\\f\\n\\r\\tA\xC3\xA9\xE2\x82\xAC\xE2\x80\xA8\xF0\x9F\x8C\xB2\""));
    pino_str_release(out);

    /* Long escaped string forcing scratch buffer reallocation (> 64 bytes). */
    char long_esc[200];
    size_t p = 0u;
    long_esc[p++] = '"';
    for (int i = 0; i < 45; i++) {
      long_esc[p++] = '\\';
      long_esc[p++] = 'n';
      long_esc[p++] = 'a';
    }
    long_esc[p++] = '"';
    json_sink_init(&sink, 0);
    CHECK(pino_json_parse_bytes(long_esc, p, &k_json_sink_cbs, &sink));
    CHECK(sink.last_str_len == 90u);
    json_sink_free(&sink);
  }

  /* 5. Duplicate object keys emitted in exact input order. */
  {
    JsonTestSink sink;
    json_sink_init(&sink, 0);
    const char* dup = "{\"a\":1,\"b\":2,\"a\":3}";
    CHECK(pino_json_parse_bytes(dup, strlen(dup), &k_json_sink_cbs, &sink));
    CHECK(sink.key_count == 3);
    CHECK(strcmp(sink.keys[0], "a") == 0 && strcmp(sink.keys[1], "b") == 0 && strcmp(sink.keys[2], "a") == 0);
    PinoString out = pino_json_writer_finish(&sink.writer);
    CHECK(str_is(out, "{\"a\":1.0,\"b\":2.0,\"a\":3.0}"));
    pino_str_release(out);
  }

  /* 6. Exact container nesting depth boundary: depth 64 succeeds, depth 65 rejected. */
  {
    char arr64[140];
    for (int i = 0; i < 64; i++) arr64[i] = '[';
    arr64[64] = '1';
    for (int i = 0; i < 64; i++) arr64[65 + i] = ']';
    CHECK(pino_json_parse_bytes(arr64, 129u, NULL, NULL));

    char arr65[140];
    for (int i = 0; i < 65; i++) arr65[i] = '[';
    for (int i = 0; i < 65; i++) arr65[65 + i] = ']';
    CHECK(!pino_json_parse_bytes(arr65, 130u, NULL, NULL));

    char arr64_obj[140];
    for (int i = 0; i < 64; i++) arr64_obj[i] = '[';
    arr64_obj[64] = '{';
    arr64_obj[65] = '}';
    for (int i = 0; i < 64; i++) arr64_obj[66 + i] = ']';
    CHECK(!pino_json_parse_bytes(arr64_obj, 130u, NULL, NULL));

    /* Depth 64 nested objects succeeds; depth 65 fails. */
    char obj_buf[512];
    size_t op = 0u;
    for (int i = 0; i < 64; i++) {
      memcpy(obj_buf + op, "{\"a\":", 5u);
      op += 5u;
    }
    obj_buf[op++] = '0';
    for (int i = 0; i < 64; i++) obj_buf[op++] = '}';
    CHECK(pino_json_parse_bytes(obj_buf, op, NULL, NULL));

    op = 0u;
    for (int i = 0; i < 65; i++) {
      memcpy(obj_buf + op, "{\"a\":", 5u);
      op += 5u;
    }
    obj_buf[op++] = '0';
    for (int i = 0; i < 65; i++) obj_buf[op++] = '}';
    CHECK(!pino_json_parse_bytes(obj_buf, op, NULL, NULL));
  }

  /* 7. Comprehensive invalid inputs (root and nested). */
  {
    CHECK(!pino_json_parse_bytes(NULL, 1u, NULL, NULL));
    CHECK(!pino_json_parse_bytes("", 0u, NULL, NULL));
    CHECK(!pino_json_parse_bytes("1\0", 2u, NULL, NULL));           /* trailing NUL */
    CHECK(!pino_json_parse_bytes("\"a\0b\"", 5u, NULL, NULL));      /* unescaped NUL in string */
    CHECK(!pino_json_parse_bytes("{\"a\0b\":1}", 9u, NULL, NULL));  /* unescaped NUL in key */

    const char* bad_inputs[] = {
        "   \t\r\n  ",
        "\xEF\xBB\xBF" "1",
        "\xEF\xBB\xBF{}",
        "\v1",
        "\f1",
        "\xC2\xA0" "1",
        "1 2",
        "true false",
        "{} []",
        "[] ,",
        "// comment\n1",
        "/* comment */ 1",
        "[1 /* c */]",
        "[1,]",
        "[1, ]",
        "[,]",
        "{\"a\":1,}",
        "{,}",
        "[",
        "]",
        "{",
        "}",
        "[1 2]",
        "{\"a\" 1}",
        "{\"a\":}",
        "{1:2}",
        "{a:1}",
        "{'a':1}",
        "'hello'",
        "[1,2}",
        "{1]",
        "tru",
        "truee",
        "fals",
        "nul",
        "True",
        "NULL",
        "undefined",
        "\"unterminated",
        "\"line\nbreak\"",
        "\"raw\ttab\"",
        "\"raw\rcr\"",
        "\"ctrl\x01x\"",
        "\"ctrl\x1Fx\"",
        "\"\\x\"",
        "\"\\a\"",
        "\"\\'\"",
        "\"\\0\"",
        "\"\\u\"",
        "\"\\u123\"",
        "\"\\u123g\"",
        "\"\\",
        "\"\\uD800\"",
        "\"\\uDBFF\"",
        "\"\\uDC00\"",
        "\"\\uDFFF\"",
        "\"\\uD83Da\"",
        "\"\\uD83D\\n\"",
        "\"\\uD83D\\u0041\"",
        "\"\\uD83D\\uD83D\"",
        "\"\\uDE00\\uD83D\"",
        "\"\\uD83D\\u123\"",
        "\"\x80\"",
        "\"\xBF\"",
        "\"\xC0\xAF\"",
        "\"\xC1\x80\"",
        "\"\xC3\"",
        "\"\xE0\x80\x80\"",
        "\"\xE0\x9F\xBF\"",
        "\"\xE2\x82\"",
        "\"\xED\xA0\x80\"",
        "\"\xED\xBF\xBF\"",
        "\"\xF0\x80\x80\x80\"",
        "\"\xF0\x8F\xBF\xBF\"",
        "\"\xF0\x9F\x98\"",
        "\"\xF4\x90\x80\x80\"",
        "\"\xF5\x80\x80\x80\"",
        "\"\xFF\"",
        "+1",
        "-",
        "01",
        "-01",
        "00",
        ".5",
        "-.5",
        "1.",
        "-0.",
        "1.e2",
        "1e",
        "1e+",
        "1E-",
        "1e+a",
        "0x10",
        "NaN",
        "Infinity",
        "-Infinity",
        "1e309",
        "-1e309",
        "1e9999",
        "1.7976931348623159e308",
        "-1.7976931348623159e308",
        "[\"escaped\\nscratch\\tbuffer\", 1e9999]",
        "{\"k\\n1\": [\"a\\tb\", invalid]}",
    };
    for (size_t i = 0; i < sizeof(bad_inputs) / sizeof(bad_inputs[0]); i++) {
      JsonTestSink sink;
      json_sink_init(&sink, 0);
      bool ok = pino_json_parse_bytes(bad_inputs[i], strlen(bad_inputs[i]), &k_json_sink_cbs, &sink);
      if (ok) {
        printf("UNEXPECTED JSON PARSE SUCCESS: %s\n", bad_inputs[i]);
      }
      CHECK(!ok);
      json_sink_free(&sink);
    }
  }

  /* 8. Callback-abort cleanup at every event position (12 events total, including after escaped scratch alloc). */
  {
    const char* sample = "{\"k\\n1\":[null,true,false,1.5,\"hello\\u0020world\",{}]}";
    for (int abort_at = 1; abort_at <= 12; abort_at++) {
      JsonTestSink sink;
      json_sink_init(&sink, abort_at);
      bool ok = pino_json_parse_bytes(sample, strlen(sample), &k_json_sink_cbs, &sink);
      CHECK(!ok);
      CHECK(sink.events == abort_at);
      json_sink_free(&sink);
    }
  }
}
